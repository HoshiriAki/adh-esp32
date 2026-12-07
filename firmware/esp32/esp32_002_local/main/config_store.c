#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include "config_store.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <inttypes.h>
#include <errno.h>
#include "nvs.h"
#ifndef CONFIG_STORE_HOST_TEST
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_console.h"
static SemaphoreHandle_t mutex;
#define LOCK() xSemaphoreTake(mutex, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(mutex)
#else
#ifndef LOCK /* Host harness may instrument lock boundaries. */
#define LOCK() ((void)0)
#define UNLOCK() ((void)0)
#endif
#endif

enum { STR=1, U8, U16, U32, I32, VALUE_MAX=193 };
typedef struct { const char *ns, *key; uint8_t type; uint16_t limit; } field_t;
/* Wire field IDs are stable indexes. Append only; changing the layout requires
 * a new schema and explicit migration, never a silent reinterpretation. */
static const field_t fields[] = {
    {"wifi_cfg","ssid",STR,32}, {"wifi_cfg","password",STR,63},
    {"local_cfg","token",STR,64}, {"local_cfg","private_lab",U8,1},
    {"local_cfg","usb_vid",U16,0}, {"local_cfg","usb_pid",U16,0},
    {"local_cfg","usb_if",U8,255}, {"local_cfg","usb_probe",U8,1},
    {"erp_cfg","base_url",STR,CONFIG_SETUP_ORIGIN_MAX}, {"erp_cfg","site_id",STR,32},
    {"erp_cfg","token",STR,CONFIG_SETUP_TOKEN_MAX}, {"device_cfg","device_id",STR,64},
    {"device_cfg","model",STR,32}, {"device_cfg","hw_rev",STR,32},
    {"device_cfg","protocol",U8,1}, {"cell_cfg","enabled",U8,1},
    {"cell_cfg","rx",I32,0}, {"cell_cfg","tx",I32,0},
    {"cell_cfg","baud",U32,0}, {"cell_cfg","apn",STR,100}
};
#define COUNT (sizeof fields / sizeof fields[0])
enum { CELL_ENABLED = 15 };
#if CONFIG_CAB_R1_WSS
#define CELL_ENABLED_DEFAULT 1u
#else
#define CELL_ENABLED_DEFAULT 0u
#endif
typedef struct { uint16_t size; uint8_t present, reserved; uint8_t data[VALUE_MAX]; } value_t;
typedef struct { uint32_t magic, schema, revision; value_t values[COUNT]; uint32_t crc; } snapshot_t;
static snapshot_t current;
static bool ready, uncertain;
/* RAM-only exclusion against console CAS; trusted provisioning owner manages
 * lifetime, not commit_locked (including success and uncertain outcomes). */
static bool setup_lease;

static uint32_t crc32(const void *data, size_t len)
{
    const uint8_t *p=data; uint32_t crc=0xffffffffu;
    while (len--) { crc ^= *p++; for (int b=0;b<8;b++) crc=(crc>>1) ^ (0xedb88320u & (0u-(crc&1u))); }
    return ~crc;
}
static uint32_t number(const value_t *v)
{
    uint32_t n=0; for (unsigned i=0;i<v->size && i<4;i++) n |= (uint32_t)v->data[i] << (8*i); return n;
}
static void set_number(value_t *v, uint32_t n, unsigned size)
{
    memset(v,0,sizeof *v); v->present=1; v->size=size;
    for (unsigned i=0;i<size;i++) v->data[i]=(uint8_t)(n>>(8*i));
}
static int lookup(const char *ns, const char *key)
{
    if (!ns || !key) return -1;
    for (unsigned i=0;i<COUNT;i++) if (!strcmp(ns,fields[i].ns) && !strcmp(key,fields[i].key)) return (int)i;
    return -1;
}
static bool chars(const uint8_t *s, size_t len, const char *extra)
{
    for (size_t i=0;i<len;i++) if (!((s[i]>='a'&&s[i]<='z')||(s[i]>='A'&&s[i]<='Z')||
        (s[i]>='0'&&s[i]<='9')||strchr(extra,s[i]))) return false;
    return true;
}
/* Origin only: no credentials, port, path, query, fragment, IP literal or
 * ambiguous DNS labels. No resolver/network I/O is performed here. */
static bool dns_origin(const char *url)
{
    size_t len=strlen(url);
    if(len<9 || len>CONFIG_SETUP_ORIGIN_MAX || strncmp(url,"https://",8))return false;
    const char *host=url+8, *label=host;bool nonnumeric=false;
    for(const char *p=host;;p++) {
        unsigned char c=(unsigned char)*p;
        if(c=='.' || !c) {
            size_t n=(size_t)(p-label);
            if(!n || n>63 || label[0]=='-' || p[-1]=='-')return false;
            if(!c)break;
            label=p+1;
        } else {
            if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'))return false;
            if(c<'0'||c>'9')nonnumeric=true;
        }
    }
    return nonnumeric;
}
static bool valid(const snapshot_t *s)
{
    for (unsigned i=0;i<COUNT;i++) {
        const value_t *v=&s->values[i]; const field_t *f=&fields[i];
        if (!v->present) continue;
        if (v->present!=1 || v->reserved) return false;
        if (f->type==STR) {
            if (!v->size || v->size>f->limit+1 || v->data[v->size-1] ||
                memchr(v->data,0,v->size-1)) return false;
            for (unsigned j=0;j+1<v->size;j++) if (v->data[j]<32 || v->data[j]==127) return false;
        } else {
            unsigned n=f->type==U8?1:f->type==U16?2:4;
            if (v->size!=n || (f->type==U8 && number(v)>f->limit)) return false;
        }
    }
    const value_t *v=s->values;
    if (v[0].present && v[0].size<2) return false;
    if (v[1].present && v[1].size<9) return false;
    if (v[2].present && v[2].size!=65) return false;
    /* The maintenance token must be lowercase hex, not arbitrary alphanumeric. */
    if (v[2].present) for (unsigned j=0;j<64;j++) if (!((v[2].data[j]>='0'&&v[2].data[j]<='9') ||
        (v[2].data[j]>='a'&&v[2].data[j]<='f'))) return false;
    if ((v[4].present && !number(&v[4])) || (v[5].present && !number(&v[5]))) return false;
    if (v[8].present && !dns_origin((const char *)v[8].data)) return false;
    if (v[9].present && (v[9].size<2 || !chars(v[9].data,v[9].size-1,"-"))) return false;
    /* SDK accepts 1..192; device provisioning deliberately requires minimum 32
     * bytes of high-entropy key material. Punctuation is valid; never truncate. */
    if (v[10].present) {
        if(v[10].size<33)return false;
        for(unsigned j=0;j+1<v[10].size;j++)if(v[10].data[j]<0x21 || v[10].data[j]>0x7e)return false;
    }
    if (v[10].present && v[2].present && !strcmp((const char *)v[10].data,(const char *)v[2].data)) return false;
    for (unsigned i=11;i<=13;i++) if (v[i].present && (v[i].size<2 || !chars(v[i].data,v[i].size-1,"_.-"))) return false;
    for (unsigned i=16;i<=17;i++) if (v[i].present && ((int32_t)number(&v[i])<0 || number(&v[i])>48)) return false;
    if (v[18].present && (number(&v[18])<1200 || number(&v[18])>4000000)) return false;
    if (v[19].present && !chars(v[19].data,v[19].size-1,".-_")) return false;
    return true;
}
static esp_err_t persist(snapshot_t *s)
{
    s->crc=crc32(s,offsetof(snapshot_t,crc));
    nvs_handle_t h; esp_err_t err=nvs_open_from_partition("gateway_cfg","cfg_store",NVS_READWRITE,&h);
    if (err!=ESP_OK) return err;
    err=nvs_set_blob(h,"state",s,sizeof *s);
    if (err==ESP_OK) err=nvs_commit(h);
    nvs_close(h); return err;
}
static esp_err_t legacy_read(unsigned i, value_t *v)
{
    nvs_handle_t h; const field_t *f=&fields[i];
    esp_err_t e=nvs_open_from_partition("gateway_cfg",f->ns,NVS_READONLY,&h);
    if (e!=ESP_OK) return e;
    if (f->type==STR) { size_t n=sizeof v->data; e=nvs_get_str(h,f->key,(char *)v->data,&n); if (e==ESP_OK) {v->size=n;v->present=1;} }
    else {
        uint8_t a=0; uint16_t b=0; uint32_t c=0; int32_t d=0;
        if (f->type==U8) {e=nvs_get_u8(h,f->key,&a); if(e==ESP_OK)set_number(v,a,1);}
        if (f->type==U16) {e=nvs_get_u16(h,f->key,&b); if(e==ESP_OK)set_number(v,b,2);}
        if (f->type==U32) {e=nvs_get_u32(h,f->key,&c); if(e==ESP_OK)set_number(v,c,4);}
        if (f->type==I32) {e=nvs_get_i32(h,f->key,&d); if(e==ESP_OK)set_number(v,(uint32_t)d,4);}
    }
    nvs_close(h); return e;
}
esp_err_t config_store_init(void)
{
    if (ready || uncertain) return ESP_ERR_INVALID_STATE;
#ifndef CONFIG_STORE_HOST_TEST
    if (!mutex) mutex=xSemaphoreCreateMutex();
    if (!mutex) return ESP_ERR_NO_MEM;
#endif
    setup_lease=false; /* Boot/process state only; invalid re-init above cannot release it. */
    memset(&current,0,sizeof current);
    nvs_handle_t h; esp_err_t e=nvs_open_from_partition("gateway_cfg","cfg_store",NVS_READONLY,&h);
    if (e==ESP_OK) { size_t n=sizeof current; e=nvs_get_blob(h,"state",&current,&n); nvs_close(h);
        if(e==ESP_OK) {
            if(n!=sizeof current || current.magic!=0x32474643u || current.schema!=CONFIG_STORE_SCHEMA ||
                !current.revision || current.crc!=crc32(&current,offsetof(snapshot_t,crc)) || !valid(&current)) return ESP_ERR_INVALID_STATE;
#if CONFIG_CAB_R1_WSS
            /* R1 product policy: only absence proves no configured value. v2
             * persisted zero for both implicit defaults and explicit disables;
             * there is no provenance bit and old namespaces can be stale. */
            if(!current.values[CELL_ENABLED].present) {
                if(current.revision==UINT32_MAX)return ESP_ERR_INVALID_STATE;
                set_number(&current.values[CELL_ENABLED],CELL_ENABLED_DEFAULT,1);
                ++current.revision;
                e=persist(&current);
                if(e!=ESP_OK){uncertain=true;return e;}
                /* Reboot reads back the atomic blob before deciding whether a
                 * migration is needed; a durable write with a lost ACK is not repeated. */
            }
#endif
            ready=true; return ESP_OK;
        }
    }
    if(e!=ESP_ERR_NVS_NOT_FOUND) return e;
    /* A legacy schema marker is advisory, but future versions are never downgraded. */
    uint32_t schema=0; e=nvs_open_from_partition("gateway_cfg","config_meta",NVS_READONLY,&h);
    if(e==ESP_OK) {e=nvs_get_u32(h,"schema",&schema);nvs_close(h);}
    if(e!=ESP_OK && e!=ESP_ERR_NVS_NOT_FOUND) return e;
    if(schema>CONFIG_STORE_SCHEMA) return ESP_ERR_NOT_SUPPORTED;
    memset(&current,0,sizeof current); current.magic=0x32474643u;current.schema=CONFIG_STORE_SCHEMA;current.revision=1;
    for(unsigned i=0;i<COUNT;i++) {e=legacy_read(i,&current.values[i]);if(e!=ESP_OK && e!=ESP_ERR_NVS_NOT_FOUND)return e;}
    /* Missing flags NEVER inherit compile-time lab/legacy settings. */
    if(!current.values[3].present)set_number(&current.values[3],0,1);
    if(!current.values[14].present)set_number(&current.values[14],1,1);
    if(!current.values[CELL_ENABLED].present)set_number(&current.values[CELL_ENABLED],CELL_ENABLED_DEFAULT,1);
    if(!valid(&current))return ESP_ERR_INVALID_ARG;
    e=persist(&current); if(e==ESP_OK)ready=true;else uncertain=true; return e;
}
esp_err_t config_store_get_str(const char *ns,const char *key,char *out,size_t *size)
{
    if(!ready)return ESP_ERR_INVALID_STATE;
    int id=lookup(ns,key);if(id<0 || !size || fields[id].type!=STR)return ESP_ERR_INVALID_ARG;
    LOCK();if(uncertain){UNLOCK();return ESP_ERR_INVALID_STATE;}const value_t *v=&current.values[id];esp_err_t e=ESP_OK;
    if(!v->present)e=ESP_ERR_NVS_NOT_FOUND;
    else if(!out)*size=v->size;
    else if(*size<v->size){*size=v->size;e=ESP_ERR_NVS_INVALID_LENGTH;}
    else{memcpy(out,v->data,v->size);*size=v->size;}
    UNLOCK();return e;
}
static esp_err_t get_number(const char *ns,const char *key,uint8_t type,uint32_t *out)
{
    if(!ready)return ESP_ERR_INVALID_STATE;
    int id=lookup(ns,key);if(id<0 || !out || fields[id].type!=type)return ESP_ERR_INVALID_ARG;
    LOCK();if(uncertain){UNLOCK();return ESP_ERR_INVALID_STATE;}esp_err_t e=ESP_ERR_NVS_NOT_FOUND;
    if(current.values[id].present){*out=number(&current.values[id]);e=ESP_OK;}UNLOCK();return e;
}
#define GETTER(name,type,tag) esp_err_t config_store_get_##name(const char *ns,const char *key,type *out) { \
    if(!out){return ESP_ERR_INVALID_ARG;} uint32_t n;esp_err_t e=get_number(ns,key,tag,&n);if(e==ESP_OK)*out=(type)n;return e; }
GETTER(u8,uint8_t,U8)
GETTER(u16,uint16_t,U16)
GETTER(u32,uint32_t,U32)
GETTER(i32,int32_t,I32)
bool config_store_private_lab_enabled(void){uint8_t v=0,cell=1;return config_store_get_u8("local_cfg","private_lab",&v)==ESP_OK && v==1 && config_store_get_u8("cell_cfg","enabled",&cell)==ESP_OK && cell==0;}
uint32_t config_store_revision(void){if(!ready)return 0;LOCK();uint32_t n=uncertain?0:current.revision;UNLOCK();return n;}
/* Caller holds the sole store lock. Shared durability/CAS/uncertainty path for
 * maintenance patches and the narrower trusted setup transaction. */
static esp_err_t commit_locked(uint32_t revision,snapshot_t *next,uint32_t *new_revision)
{
    if(uncertain || revision!=current.revision || revision==UINT32_MAX)return ESP_ERR_INVALID_STATE;
    if(!valid(next))return ESP_ERR_INVALID_ARG;
    next->revision=revision+1;
    esp_err_t e=persist(next);
    if(e==ESP_OK){current=*next;*new_revision=current.revision;}else uncertain=true;
    return e;
}
static bool identity_ready(const snapshot_t *s)
{
    /* Only called on the validated current snapshot. */
    for(unsigned i=11;i<=13;i++) if(!s->values[i].present)return false;
    return s->values[14].present && number(&s->values[14])==1;
}
esp_err_t config_store_setup_snapshot(config_setup_snapshot_t *out)
{
    if(!out)return ESP_ERR_INVALID_ARG;
    if(!ready)return ESP_ERR_INVALID_STATE;
    LOCK();
    if(uncertain){UNLOCK();return ESP_ERR_INVALID_STATE;}
    /* Every field, including presence and revision, comes from this one current
     * under one lock. Output is untouched on error, not an invented ABSENT. */
    memset(out,0,sizeof *out);
    out->revision=current.revision;
    bool ssid=current.values[0].present,password=current.values[1].present;
    out->wifi_state=ssid&&password?CONFIG_WIFI_CONFIGURED:ssid||password?CONFIG_WIFI_PARTIAL:CONFIG_WIFI_ABSENT;
    const unsigned ids[]={0,1,8,9,10,11,12,13};
    char *dest[]={out->values.ssid,out->values.password,out->values.origin,out->values.site,
                  out->values.access_key,out->device_id,out->model,out->hw_rev};
    for(unsigned i=0;i<sizeof ids/sizeof ids[0];i++) {
        const value_t *v=&current.values[ids[i]];
        if(v->present)memcpy(dest[i],v->data,v->size);
    }
    out->identity_ready=identity_ready(&current);
    if(current.values[14].present)out->protocol=(uint8_t)number(&current.values[14]);
    UNLOCK();return ESP_OK;
}
static bool setup_fill(snapshot_t *next,const config_setup_candidate_t *candidate)
{
    const unsigned ids[]={0,1,8,9,10};
    const char *src[]={candidate->ssid,candidate->password,candidate->origin,candidate->site,candidate->access_key};
    const size_t caps[]={sizeof candidate->ssid,sizeof candidate->password,sizeof candidate->origin,
                         sizeof candidate->site,sizeof candidate->access_key};
    for(unsigned i=0;i<sizeof ids/sizeof ids[0];i++) {
        const char *end=memchr(src[i],0,caps[i]);
        if(!end)return false;
        value_t *v=&next->values[ids[i]];
        memset(v,0,sizeof *v);v->present=1;v->size=(uint16_t)(end-src[i]+1);
        memcpy(v->data,src[i],v->size);
    }
    return true;
}
esp_err_t config_store_setup_validate(const config_setup_candidate_t *candidate)
{
    if(!candidate)return ESP_ERR_INVALID_ARG;
    snapshot_t *next=calloc(1,sizeof *next);
    if(!next)return ESP_ERR_NO_MEM;
    esp_err_t e=setup_fill(next,candidate)&&valid(next)?ESP_OK:ESP_ERR_INVALID_ARG;
    memset(next,0,sizeof *next);free(next);return e;
}
esp_err_t config_store_setup_begin(uint32_t revision)
{
    if(!ready)return ESP_ERR_INVALID_STATE; /* mutex may not exist before init */
    LOCK();esp_err_t e=ESP_ERR_INVALID_STATE;
    if(ready && !uncertain && !setup_lease && current.revision==revision) {
        setup_lease=true;e=ESP_OK;
    }
    UNLOCK();return e;
}
void config_store_setup_end(void)
{
#ifndef CONFIG_STORE_HOST_TEST
    if(!mutex)return;
#endif
    LOCK();setup_lease=false;UNLOCK();
}
esp_err_t config_store_setup_commit(uint32_t revision,const config_setup_candidate_t *candidate,uint32_t *new_revision)
{
    if(!candidate || !new_revision)return ESP_ERR_INVALID_ARG;
    if(!ready)return ESP_ERR_INVALID_STATE;
    snapshot_t *next=malloc(sizeof *next);if(!next)return ESP_ERR_NO_MEM;
    LOCK();esp_err_t e=ESP_ERR_INVALID_STATE;
    if(setup_lease && identity_ready(&current)) {
        *next=current;
        e=setup_fill(next,candidate)?commit_locked(revision,next,new_revision):ESP_ERR_INVALID_ARG;
    }
    UNLOCK();memset(next,0,sizeof *next);free(next);return e;
}
esp_err_t config_store_apply_patch(const char *token,uint32_t revision,const uint8_t *patch,size_t size,uint32_t *new_revision)
{
    if(!ready)return ESP_ERR_INVALID_STATE;
    if(!token || !patch || !new_revision || size<5 || size>CONFIG_STORE_PATCH_MAX || memcmp(patch,"CFG2",4) || !patch[4])return ESP_ERR_INVALID_ARG;
    LOCK();if(uncertain || setup_lease){UNLOCK();return ESP_ERR_INVALID_STATE;}esp_err_t e=ESP_ERR_INVALID_ARG;
    const value_t *auth=&current.values[2];unsigned diff=0;
    if(!auth->present || strlen(token)!=64)goto done;
    for(unsigned i=0;i<64;i++)diff|=(unsigned)(token[i]^auth->data[i]);
    if(diff)goto done;
    if(revision!=current.revision || revision==UINT32_MAX){e=ESP_ERR_INVALID_STATE;goto done;}
    snapshot_t *next=malloc(sizeof *next);if(!next){e=ESP_ERR_NO_MEM;goto done;}*next=current;
    uint32_t seen=0;size_t pos=5;bool parsed=true;
    for(unsigned j=0;j<patch[4];j++) {
        if(size-pos<4){parsed=false;break;}
        unsigned id=patch[pos++],type=patch[pos++];size_t n=patch[pos]|((size_t)patch[pos+1]<<8);pos+=2;
        if(id>=COUNT || type!=fields[id].type || (seen&(1u<<id)) || n>VALUE_MAX || n>size-pos){parsed=false;break;}
        seen|=1u<<id;value_t *v=&next->values[id];memset(v,0,sizeof *v);v->size=n;v->present=1;memcpy(v->data,patch+pos,n);pos+=n;
    }
    if(parsed && pos==size)e=commit_locked(revision,next,new_revision);
    free(next);
done:UNLOCK();return e;
}
#ifndef CONFIG_STORE_HOST_TEST
static int status_cmd(int argc,char **argv)
{
    (void)argc;(void)argv;uint32_t n=config_store_revision();
    if(!n){puts("CFG_ERROR unavailable");return 1;}printf("CFG_STATUS %u %" PRIu32 "\n",CONFIG_STORE_SCHEMA,n);return 0;
}
static int hex_digit(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
static int update_cmd(int argc,char **argv)
{
    if(argc!=4){puts("CFG_ERROR arguments");return 1;}
    char *end;errno=0;unsigned long rev=strtoul(argv[2],&end,10);
    size_t n=strlen(argv[3]);if(errno || !*argv[2] || *end || rev>UINT32_MAX || n%2 || n>2*CONFIG_STORE_PATCH_MAX){puts("CFG_ERROR arguments");return 1;}
    uint8_t *wire=malloc(n/2);if(!wire){puts("CFG_ERROR memory");return 1;}
    bool ok=true;for(size_t i=0;i<n/2;i++){int a=hex_digit(argv[3][2*i]),b=hex_digit(argv[3][2*i+1]);if(a<0||b<0){ok=false;break;}wire[i]=(uint8_t)((a<<4)|b);}
    uint32_t next=0;esp_err_t e=ok?config_store_apply_patch(argv[1],(uint32_t)rev,wire,n/2,&next):ESP_ERR_INVALID_ARG;
    memset(wire,0,n/2);free(wire);memset(argv[1],0,strlen(argv[1]));memset(argv[3],0,n);
    if(e!=ESP_OK){puts("CFG_ERROR rejected_or_uncertain");return 1;}
    printf("CFG_OK %" PRIu32 " reboot_required\n",next);return 0;
}
esp_err_t config_store_register_console(void)
{
    const esp_console_cmd_t status={.command="config-status",.help="Show config schema/revision (no credentials)",.func=status_cmd};
    const esp_console_cmd_t update={.command="config-update",.help="Local authenticated atomic patch; use private provisioning tool",.func=update_cmd};
    esp_err_t e=esp_console_cmd_register(&status);return e==ESP_OK?esp_console_cmd_register(&update):e;
}
#else
esp_err_t config_store_register_console(void){return ESP_ERR_NOT_SUPPORTED;}
#endif
