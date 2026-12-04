/* Reuse the ORIGINAL active/legacy/cellular regression body and mocks unchanged. */
#define main legacy_regression_main
#define runtime_random_fill regression_runtime_random_fill
#define https_post regression_https_post
#include "test_network_session.c"
#undef main
#undef runtime_random_fill
#undef https_post
#include "config_store.h"
#include "erp_https.h"
static bool process_boot_fixture;
static unsigned process_boot_random_calls;
static unsigned fail_random_countdown;
static char active_boot[33], observed_boot[33], observed_nonce[33], observed_request[33], previous_request[33];
esp_err_t runtime_random_fill(void *p,size_t n)
{
    if (fail_random_countdown && !--fail_random_countdown) return ESP_FAIL;
    if (!process_boot_fixture) return regression_runtime_random_fill(p,n);
    /* Separate executable instances represent real BSS-clearing process boots.
     * Give the SDK RNG boundary host entropy instead of the legacy fixed seed. */
    ++process_boot_random_calls;
    FILE *f=fopen("/dev/urandom","rb");assert(f);
    size_t read=fread(p,1,n,f);assert(!fclose(f) && read==n);return ESP_OK;
}
static void read_id(const cJSON *body,const char *key,char out[33])
{
    const char *id=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body,key));
    assert(id && strlen(id)==32);strcpy(out,id);
}
esp_err_t https_post(const char *u,const char *j,const char *a,char *r,size_t n,int *status)
{
    if (strstr(u,"/session/")) {
        cJSON *body=cJSON_Parse(j);char b[33];assert(body);read_id(body,"bootId",b);
        if (*active_boot) assert(!strcmp(active_boot,b));
        strcpy(active_boot,b);cJSON_Delete(body);
    }
    return regression_https_post(u,j,a,r,n,status);
}
static unsigned probe_calls, snapshot_calls;
static int scenario;
static bool unavailable_time;
time_t __real_time(time_t *out);
time_t __wrap_time(time_t *out)
{
    if (!unavailable_time) return __real_time(out);
    if (out) *out=0;
    return 0;
}
static bool identity_ready=true;
static uint8_t setup_protocol=1;
static char saved_bootstrap[1536];
esp_err_t config_store_setup_snapshot(config_setup_snapshot_t *s)
{
    ++snapshot_calls;memset(s,0,sizeof *s);s->identity_ready=identity_ready;s->protocol=setup_protocol;
    strcpy(s->device_id,"setup-device");strcpy(s->model,"setup-model");strcpy(s->hw_rev,"setup-rev");
    strcpy(s->values.access_key,"OLD-SECRET-NEVER-USED");return scenario==16?ESP_FAIL:ESP_OK;
}
esp_err_t https_dns_probe(const char *host,uint32_t timeout)
{
    assert(!strcmp(host,"candidate.example"));assert(timeout==5000);
    if(scenario==1)return ESP_ERR_TIMEOUT;
    if(scenario==13)++wifi;
    return ESP_OK;
}
esp_err_t https_post_diagnosed(const char *url,const char *json,const char *auth,char *r,size_t n,int *status,https_diagnostics_t *d)
{
    ++probe_calls;assert(!strcmp(auth,"Bearer 0123456789abcdef0123456789abcdef"));
    bool hello=strstr(url,"/session/bootstrap")!=NULL;
    assert(hello || strstr(url,"/session/ready")); /* Never poll/site side effects. */
    assert(strstr(json,"setup-device") && !strstr(json,"device-1"));
    cJSON *body=cJSON_Parse(json);assert(body);
    char b[33],nonce[33],request[33];read_id(body,"bootId",b);read_id(body,"sessionNonce",nonce);read_id(body,"requestId",request);
    assert(strcmp(previous_request,request));strcpy(previous_request,request);
    if (hello) {strcpy(observed_boot,b);strcpy(observed_nonce,nonce);strcpy(observed_request,request);}
    else assert(!strcmp(observed_boot,b) && !strcmp(observed_nonce,nonce) && strcmp(observed_request,request));
    cJSON_Delete(body);
    if(!hello){assert(strstr(json,"\"status\""));assert(strstr(json,"\"qualified\":false"));}
    memset(d,0,sizeof *d);*status=200;
    if(scenario==2){d->certificate_flags=1;return ESP_FAIL;}
    if(scenario==3)return ESP_ERR_TIMEOUT;
    if(scenario==4)return ESP_OK; /* No ON_CONNECTED even though mock returned OK. */
    d->connected=true;
    if(scenario==5){*status=401;return ESP_OK;}
    if(scenario==6){*status=403;return ESP_OK;}
    if(scenario==7){*status=302;return ESP_OK;}
    if(scenario==8){strcpy(r,"not JSON, possibly contains a secret");return ESP_OK;}
    if(scenario==9)corrupt_nonce=1;
    if(scenario==10)corrupt_request=1;
    if(scenario==11)bad_ack=true;
    ack_body(json,r,n);corrupt_nonce=corrupt_request=0;bad_ack=false;
    if(scenario==12 && !hello)++wifi;
    if(scenario==14 && !hello)strcpy(r,saved_bootstrap);
    if(hello)strcpy(saved_bootstrap,r);
    if(scenario==15 && !hello){*status=401;return ESP_OK;}
    if(scenario==17 && !hello)strcpy(r,"{}");
    return ESP_OK;
}
static server_provision_result_t run_probe(int mode)
{
    scenario=mode;probe_calls=0;wifi=99001;
    uint32_t generation=server_session_generation();char id[65];strcpy(id,server_session_id());
    unsigned old_wifi=wifi_calls,old_cell=cell_calls;
    server_provision_result_t r;
    esp_err_t e=server_session_provision_probe("https://candidate.example","local-site",
        "0123456789abcdef0123456789abcdef",wifi,&r);
    assert(e==r.error);assert(server_session_generation()==generation && !strcmp(id,server_session_id()));
    assert(wifi_calls==old_wifi && cell_calls==old_cell);
    if(mode==0){assert(e==ESP_OK);assert(probe_calls==2);assert(r.dns==PROVISION_CHECK_PASS && r.tls==PROVISION_CHECK_PASS && r.auth==PROVISION_CHECK_PASS && r.bootstrap==PROVISION_CHECK_PASS && r.ready==PROVISION_CHECK_PASS);}
    else {assert(e!=ESP_OK);assert(r.ready!=PROVISION_CHECK_PASS);}
    return r;
}
int main(int argc,char **argv)
{
    if (argc==2) {
        assert(!strcmp(argv[1],"--process-boot-fixture"));process_boot_fixture=true;
        /* No init/reset has run: this first probe must lazily generate bootId. */
        run_probe(0);assert(process_boot_random_calls==4);char first_boot[33],first_nonce[33],first_request[33];
        strcpy(first_boot,observed_boot);strcpy(first_nonce,observed_nonce);strcpy(first_request,observed_request);
        run_probe(0);assert(process_boot_random_calls==7 && !strcmp(first_boot,observed_boot) && strcmp(first_nonce,observed_nonce) && strcmp(first_request,observed_request));
        assert(server_session_init()==ESP_OK && process_boot_random_calls==7);
        run_probe(0);assert(process_boot_random_calls==10 && !strcmp(first_boot,observed_boot));
        printf("%s\n",first_boot);return 0;
    }
    assert(argc==1);assert(legacy_regression_main()==0);
    char initialized_boot[33];strcpy(initialized_boot,active_boot);assert(*initialized_boot);
    /* Probe must work with old active config/identity unusable or protocol legacy. */
    protocol=0;assert(server_session_init()==ESP_OK);
    server_provision_result_t r=run_probe(0);assert(server_session_legacy_mode());
    assert(!strcmp(initialized_boot,observed_boot));
    char first_nonce[33],first_request[33];strcpy(first_nonce,observed_nonce);strcpy(first_request,observed_request);
    r=run_probe(0);assert(!strcmp(initialized_boot,observed_boot) && strcmp(first_nonce,observed_nonce) && strcmp(first_request,observed_request));
    r=run_probe(1);assert(r.layer==PROVISION_ERROR_DNS && !probe_calls && r.tls==PROVISION_CHECK_NOT_RUN);
    r=run_probe(2);assert(r.layer==PROVISION_ERROR_TLS_CERTIFICATE && r.tls==PROVISION_CHECK_FAIL);
    for(int i=3;i<=4;i++){r=run_probe(i);assert(r.layer==PROVISION_ERROR_TLS_NOT_VERIFIED && r.auth!=PROVISION_CHECK_PASS);}
    for(int i=5;i<=6;i++){r=run_probe(i);assert(r.layer==PROVISION_ERROR_AUTH && r.auth==PROVISION_CHECK_FAIL);}
    r=run_probe(7);assert(r.layer==PROVISION_ERROR_HTTP && probe_calls==1);
    for(int i=8;i<=11;i++){r=run_probe(i);assert(r.layer==PROVISION_ERROR_BOOTSTRAP && r.auth==PROVISION_CHECK_FAIL && r.bootstrap==PROVISION_CHECK_FAIL && r.ready==PROVISION_CHECK_NOT_RUN);}
    r=run_probe(12);assert(r.layer==PROVISION_ERROR_WIFI_EPOCH && r.ready==PROVISION_CHECK_FAIL);
    r=run_probe(13);assert(r.layer==PROVISION_ERROR_WIFI_EPOCH && !probe_calls);
    r=run_probe(14);assert(r.layer==PROVISION_ERROR_READY && r.bootstrap==PROVISION_CHECK_PASS);
    r=run_probe(15);assert(r.layer==PROVISION_ERROR_AUTH && r.auth==PROVISION_CHECK_FAIL);
    r=run_probe(16);assert(r.layer==PROVISION_ERROR_IDENTITY_MISSING && !probe_calls);
    r=run_probe(17);assert(r.layer==PROVISION_ERROR_READY && r.auth==PROVISION_CHECK_PASS);
    identity_ready=false;r=run_probe(18);assert(r.layer==PROVISION_ERROR_IDENTITY_MISSING && !probe_calls);identity_ready=true;
    setup_protocol=0;r=run_probe(18);assert(r.layer==PROVISION_ERROR_IDENTITY_MISSING);setup_protocol=1;
    fail_rng=true;r=run_probe(18);assert(r.layer==PROVISION_ERROR_RANDOM && !probe_calls);fail_rng=false;
    unavailable_time=true;r=run_probe(18);assert(r.layer==PROVISION_ERROR_TIME_UNAVAILABLE && r.tls==PROVISION_CHECK_FAIL && !probe_calls && r.dns==PROVISION_CHECK_NOT_RUN);unavailable_time=false;
    assert(server_session_provision_probe("https://candidate.example","site","0123456789abcdef0123456789abcdef",0,&r)==ESP_ERR_INVALID_STATE && r.layer==PROVISION_ERROR_WIFI_EPOCH);
    unsigned snapshots=snapshot_calls;
    assert(server_session_provision_probe("http://bad","site","short",1,&r)==ESP_ERR_INVALID_ARG);
    assert(r.layer==PROVISION_ERROR_INPUT && snapshot_calls==snapshots);
    const char *invalid[]={"https://a..b","https://-a.b","https://a.b-","https://a.b/","https://127.0.0.1","https://a.b:443","https://user@a.b","https://a.b?x","https://a.b#x"};
    for(unsigned i=0;i<sizeof invalid/sizeof *invalid;i++)assert(server_session_provision_probe(invalid[i],"site","0123456789abcdef0123456789abcdef",wifi,&r)==ESP_ERR_INVALID_ARG);
    assert(server_session_provision_probe("https://candidate.example","bad_site","0123456789abcdef0123456789abcdef",wifi,&r)==ESP_ERR_INVALID_ARG);
    assert(server_session_provision_probe("https://candidate.example","site","0123456789abcdef0123456789abc\ndef",wifi,&r)==ESP_ERR_INVALID_ARG);
    /* With a real already-ready active session, failed DNS/transport/RNG probes
     * must preserve authorization and manager state, not merely its string ID. */
    protocol=1;assert(server_session_init()==ESP_OK);network_manager_invalidate();network_manager_refresh();handshake();
    assert(server_session_ready() && network_manager_server_online() && !strcmp(initialized_boot,active_boot));
    uint32_t active_generation=server_session_generation();
    r=run_probe(1);assert(r.layer==PROVISION_ERROR_DNS && server_session_ready() && server_session_command_allowed(active_generation) && network_manager_server_online());
    r=run_probe(3);assert(r.layer==PROVISION_ERROR_TLS_NOT_VERIFIED && server_session_ready() && server_session_command_allowed(active_generation) && network_manager_server_online());
    fail_rng=true;r=run_probe(18);fail_rng=false;
    assert(r.layer==PROVISION_ERROR_RANDOM && server_session_ready() && server_session_command_allowed(active_generation) && network_manager_server_online());
    fail_random_countdown=2;r=run_probe(18);
    assert(r.bootstrap==PROVISION_CHECK_FAIL && server_session_ready() && server_session_command_allowed(active_generation) && network_manager_server_online());
    r=run_probe(0);assert(!strcmp(initialized_boot,observed_boot) && server_session_ready() && server_session_command_allowed(active_generation) && network_manager_server_online());
    puts("provision session production C: PASS (strict ACK, auth, transport diagnosis, replay, epoch, isolated identity, one bootId across candidates/init/reset, independent nonce/requestId, ready active survives probe RNG/transport failures, original active/cellular/legacy regressions)");
    return 0;
}
