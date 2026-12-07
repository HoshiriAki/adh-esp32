#include "r1_link.h"
#include "runtime_random.h"
#include "esp_timer.h"
#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

struct r1_link {
    r1_wss_t *ws;
    r1_wire_identity_t identity;
    char session[33];
    char frame[R1_WIRE_MAX + 1];
    int64_t peer_at, local_at;
    bool ready;
};

int64_t r1_link_utc_ms(void)
{
    struct timeval tv;
    if (gettimeofday(&tv, NULL) != 0 || tv.tv_sec < 1735689600) return 0;
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static void hex(const uint8_t *raw, size_t len, char *out)
{
    static const char chars[]="0123456789abcdef";
    for (size_t i=0;i<len;i++) { out[i*2]=chars[raw[i]>>4]; out[i*2+1]=chars[raw[i]&15]; }
    out[len*2]=0;
}

bool r1_link_random_id(char out[33])
{
    uint8_t raw[16];
    if (runtime_random_fill(raw,sizeof raw)!=ESP_OK) return false;
    hex(raw,sizeof raw,out);
    return true;
}

void r1_link_close(r1_link_t **p)
{
    if (!p || !*p) return;
    r1_link_t *s=*p;
    *p=NULL;
    r1_wss_close(s->ws);
    mbedtls_platform_zeroize(s,sizeof *s);
    free(s);
}

uint32_t r1_link_generation(const r1_link_t *s) { return s ? s->identity.generation : 0; }

static esp_err_t send_envelope(r1_link_t *s,const char *type,const char *corr,const cJSON *p,char id[33])
{
    char made[33];
    if (!r1_link_random_id(made)) return ESP_FAIL;
    int64_t now=r1_link_utc_ms();
    size_t n=r1_wire_encode(s->frame,sizeof s->frame,&s->identity,type,made,corr,now,now+30000,p);
    if (!n) return ESP_ERR_INVALID_SIZE;
    esp_err_t err=r1_wss_send(s->ws,s->frame,n);
    s->frame[0]='\0';
    if (err==ESP_OK) {
        s->local_at=esp_timer_get_time();
        if (id) memcpy(id,made,sizeof made);
    }
    return err;
}

static bool wait_reply(r1_link_t *s,const char *kind,const char *correlation,r1_wire_t *out)
{
    int64_t until=esp_timer_get_time()+8000000;
    while (esp_timer_get_time()<until) {
        int n=r1_wss_receive(s->ws,s->frame,sizeof s->frame);
        if (n<0) return false;
        if (!n) continue;
        if (!r1_wire_decode(s->frame,(size_t)n,r1_link_utc_ms(),out)) return false;
        if (strcmp(out->type,kind) || strcmp(out->correlation,correlation) ||
            strcmp(out->identity.device,s->identity.device) || strcmp(out->identity.boot,s->identity.boot) ||
            out->identity.generation!=s->identity.generation ||
            (*s->session && strcmp(out->identity.session,s->session))) {
            r1_wire_drop(out); return false;
        }
        s->peer_at=esp_timer_get_time();
        return true;
    }
    return false;
}

esp_err_t r1_link_open(network_transport_t route,uint32_t generation,const r1_credentials_t *cred,
                       const char *pending,r1_link_t **out)
{
    if (out) *out=NULL;
    if (!out || !generation || !cred || !cred->origin || !cred->access_key || strlen(cred->access_key)<32 ||
        strlen(cred->access_key)>192 || !r1_wire_token(cred->device,64) || !r1_wire_hex(cred->boot,32) ||
        !r1_wire_token(cred->site,32) || !r1_wire_token(cred->model,32) || !r1_wire_token(cred->hardware,32) ||
        !pending || (*pending && !r1_wire_uuid(pending)) || !r1_link_utc_ms()) return ESP_ERR_INVALID_ARG;
    r1_link_t *s=calloc(1,sizeof *s);
    if (!s) return ESP_ERR_NO_MEM;
    s->identity=(r1_wire_identity_t){cred->device,cred->boot,generation,s->session};
    esp_err_t e=r1_wss_connect(route,cred->origin,&s->ws);
    if (e!=ESP_OK) { r1_link_close(&s); return e; }
    char client[33], exchange[33], corr[33], transcript[300], proof[65];
    uint8_t mac[32]={0};
    r1_wire_t reply={0};
    cJSON *p=cJSON_CreateObject();
    if (!p || !r1_link_random_id(client) || !cJSON_AddStringToObject(p,"siteId",cred->site) ||
        !cJSON_AddStringToObject(p,"model",cred->model) || !cJSON_AddStringToObject(p,"hwRev",cred->hardware) ||
        !cJSON_AddStringToObject(p,"clientNonce",client) || send_envelope(s,"HELLO","",p,exchange)!=ESP_OK ||
        !wait_reply(s,"CHALLENGE",exchange,&reply)) goto fail;
    memcpy(s->session,reply.identity.session,sizeof s->session);
    memcpy(corr,reply.id,sizeof corr);
    size_t len=r1_wire_transcript(transcript,sizeof transcript,&s->identity,cred->site,client,
                                  r1_wire_string(reply.payload,"serverNonce"));
    const mbedtls_md_info_t *sha=mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!len || !sha || cJSON_GetArraySize(reply.payload)!=1 ||
        mbedtls_md_hmac(sha,(const unsigned char *)cred->access_key,strlen(cred->access_key),
                       (const unsigned char *)transcript,len,mac)!=0) goto fail;
    hex(mac,sizeof mac,proof);
    r1_wire_drop(&reply); cJSON_Delete(p); p=cJSON_CreateObject();
    if (!p || !cJSON_AddStringToObject(p,"mac",proof)) goto fail;
    char *saved=cJSON_GetObjectItemCaseSensitive(p,"mac")->valuestring;
    e=send_envelope(s,"AUTH_PROOF",corr,p,exchange);
    mbedtls_platform_zeroize(saved,strlen(saved));
    mbedtls_platform_zeroize(s->frame,sizeof s->frame);
    if (e!=ESP_OK || !wait_reply(s,"SESSION_ESTABLISHED",exchange,&reply) || reply.payload->child) goto fail;
    r1_wire_drop(&reply); cJSON_Delete(p); p=cJSON_CreateObject();
    if (!p || !cJSON_AddStringToObject(p,"pendingCommandId",pending) || send_envelope(s,"SYNC","",p,exchange)!=ESP_OK ||
        !wait_reply(s,"SYNC_RESULT",exchange,&reply) || reply.payload->child) goto fail;
    r1_wire_drop(&reply); cJSON_Delete(p);
    mbedtls_platform_zeroize(mac,sizeof mac); mbedtls_platform_zeroize(proof,sizeof proof);
    *out=s;
    return ESP_OK;
fail:
    r1_wire_drop(&reply); cJSON_Delete(p);
    mbedtls_platform_zeroize(mac,sizeof mac); mbedtls_platform_zeroize(proof,sizeof proof);
    r1_link_close(&s);
    return ESP_ERR_INVALID_RESPONSE;
}

esp_err_t r1_link_activate(r1_link_t *s)
{
    if (!s || s->ready) return ESP_ERR_INVALID_STATE;
    cJSON *p=cJSON_CreateObject();
    if (!p) return ESP_ERR_NO_MEM;
    esp_err_t e=send_envelope(s,"READY","",p,NULL);
    cJSON_Delete(p);
    if (e==ESP_OK) s->ready=true;
    return e;
}

esp_err_t r1_link_send(r1_link_t *s,const char *type,const char *correlation,const cJSON *p,char id[33])
{ return s && s->ready ? send_envelope(s,type,correlation,p,id) : ESP_ERR_INVALID_STATE; }

int r1_link_receive(r1_link_t *s,r1_wire_t *out)
{
    if (!s || !s->ready || !out) return -1;
    *out=(r1_wire_t){0};
    int n=r1_wss_receive(s->ws,s->frame,sizeof s->frame);
    int64_t now=esp_timer_get_time();
    if (n<0 || now-s->peer_at>45000000) return -1;
    if (n) {
        if (!r1_wire_decode(s->frame,(size_t)n,r1_link_utc_ms(),out) || !r1_wire_same(&out->identity,&s->identity)) {
            r1_wire_drop(out); return -1;
        }
        s->peer_at=now;
    }
    if (now-s->local_at>15000000) {
        cJSON *empty=cJSON_CreateObject();
        esp_err_t e=empty ? send_envelope(s,"HEARTBEAT","",empty,NULL) : ESP_ERR_NO_MEM;
        cJSON_Delete(empty);
        if (e!=ESP_OK) { r1_wire_drop(out); return -1; }
    }
    return n ? 1 : 0;
}
