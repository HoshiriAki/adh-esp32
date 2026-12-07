/* Actual controller with R1 enabled; no network/RTOS/hardware. Reenter the real
 * portal callbacks during Wi-Fi/WSS to test publication and input immutability. */
#include <assert.h>
#include <stdlib.h>
#include <setjmp.h>
#include <time.h>
static time_t test_time(time_t *out);
#define time test_time
#include "wifi_provisioning.c"
#undef time

struct fake_sem { bool held; } sem;
struct fake_queue { bool queued; command_t command; } queue;
struct r1_link { uint32_t epoch; } ws;
static bool portal_live,ap_live,lease,paused,fail_wss,drop_epoch,random_fails;
static unsigned ap_starts,ap_stops,portal_starts,portal_stops,ended,opened,closed,commits,next_boot;
static uint32_t epoch;
static int64_t ms;
static const provision_portal_ops_t *callbacks;
static jmp_buf restart_path;
static config_setup_snapshot_t stored;
static config_setup_candidate_t request={.ssid="candidate-WiFi",.password="not-a-real-wifi-secret",
 .origin="https://candidate.example",.site="candidate-site",.access_key="not-a-real-candidate-access-key-1"};
static char first_token[65];
static time_t test_time(time_t *out){if(out)*out=1800000000;return 1800000000;}
int64_t esp_timer_get_time(void){return ms*1000;}
void vTaskDelay(unsigned ticks){ms+=ticks;}
SemaphoreHandle_t xSemaphoreCreateMutex(void){return &sem;}
SemaphoreHandle_t xSemaphoreCreateBinary(void){return &sem;}
int xSemaphoreTake(SemaphoreHandle_t s,unsigned ticks){(void)ticks;assert(s==&sem&&!s->held);s->held=true;return pdTRUE;}
int xSemaphoreGive(SemaphoreHandle_t s){assert(s==&sem&&s->held);s->held=false;return pdTRUE;}
void vSemaphoreDelete(SemaphoreHandle_t s){(void)s;}
QueueHandle_t xQueueCreate(unsigned n,size_t z){assert(n==1&&z==sizeof(command_t));return &queue;}
int xQueueSend(QueueHandle_t q,const void *p,unsigned ticks){(void)ticks;assert(q==&queue);if(q->queued)return pdFALSE;memcpy(&q->command,p,sizeof q->command);q->queued=true;return pdTRUE;}
int xQueueReceive(QueueHandle_t q,void *p,unsigned ticks){(void)ticks;assert(q==&queue);if(!q->queued)return pdFALSE;memcpy(p,&q->command,sizeof q->command);q->queued=false;return pdTRUE;}
void vQueueDelete(QueueHandle_t q){(void)q;}
int xTaskCreate(void (*fn)(void *),const char *n,unsigned s,void *a,unsigned p,TaskHandle_t *h){(void)fn;(void)n;(void)s;(void)a;(void)p;(void)h;abort();}
void adh_local_status(adh_local_status_t *s){memset(s,0,sizeof *s);}
void ml307_at_status(ml307_status_t *s){memset(s,0,sizeof *s);}
esp_err_t adh_local_maintenance_acquire(void){assert(paused);return ESP_OK;}
void adh_local_maintenance_probe(void){assert(lease&&paused);}
void adh_local_maintenance_release(void){assert(lease&&paused);}
void erp_worker_request_quiesce(bool b){paused=b;}
bool erp_worker_is_quiescent(void){return paused;}
esp_err_t erp_worker_pending_receipt(bool *p){assert(paused);*p=false;return ESP_OK;}
void network_manager_invalidate(void){assert(paused);}
void led_status_set_provisioning_state(led_provision_t v){(void)v;}
esp_err_t provision_button_start(void (*fn)(void *),void *arg){(void)fn;(void)arg;return ESP_OK;}
esp_err_t local_http_start(const char *token){(void)token;abort();}
esp_err_t local_http_stop(void){return ESP_OK;}
void wifi_link_publish_http(void){abort();}
bool config_store_private_lab_enabled(void){return false;}
esp_err_t config_store_get_str(const char *ns,const char *key,char *out,size_t *n){(void)ns;(void)key;(void)out;(void)n;abort();}
esp_err_t config_store_setup_snapshot(config_setup_snapshot_t *s){assert(lease&&!sem.held);*s=stored;return ESP_OK;}
uint32_t config_store_revision(void){return stored.revision;}
esp_err_t config_store_setup_begin(uint32_t n){assert(stored.revision==n&&!lease&&paused);lease=true;return ESP_OK;}
void config_store_setup_end(void){assert(lease&&!paused);lease=false;}
esp_err_t config_store_setup_commit(uint32_t revision,const config_setup_candidate_t *c,uint32_t *next){assert(portal_live&&ap_live&&lease&&paused&&epoch&&closed==opened);assert(revision==stored.revision&&!strcmp(c->access_key,request.access_key));commits++;*next=++stored.revision;return ESP_OK;}
esp_err_t runtime_random_fill(void *p,size_t n){memset(p,0x79,n);return ESP_OK;}
esp_err_t esp_read_mac(uint8_t *m,int mode){(void)mode;memset(m,0xa1,6);return ESP_OK;}
esp_err_t provision_ap_key_load_or_create(char *p,size_t n){assert(n>=33);strcpy(p,"0123456789abcdef0123456789abcdef");return ESP_OK;}
esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *c){(void)c;abort();}
esp_err_t esp_netif_sntp_start(void){abort();}
esp_err_t esp_netif_sntp_sync_wait(unsigned n){(void)n;abort();}
esp_err_t wifi_link_provision_prepare(void){assert(lease&&!ap_live);return ESP_OK;}
esp_err_t wifi_link_provision_scan(wifi_setup_network_t *out,size_t n,size_t *count){assert(n==32&&!sem.held);strcpy(out[0].ssid,"discovered");out[0].rssi=-45;out[0].auth=3;*count=1;return ESP_OK;}
esp_err_t wifi_link_provision_ap_start(const char *ssid,const char *key){assert(!ap_live&&!strncmp(ssid,"ADH-Setup-",10)&&strlen(key)==32);ap_starts++;ap_live=true;return ESP_OK;}
esp_err_t wifi_link_provision_ap_stop(void){assert(ap_live&&!portal_live);ap_stops++;ap_live=false;return ESP_OK;}
esp_err_t provision_portal_start(const char *ip,const char *token,const provision_portal_ops_t *ops){assert(ap_live&&!portal_live&&!strcmp(ip,AP_IP));portal_live=true;portal_starts++;callbacks=ops;strcpy(first_token,token);return ESP_OK;}
esp_err_t provision_portal_stop(void){assert(portal_live&&ap_live);portal_live=false;portal_stops++;return ESP_OK;}
esp_err_t wifi_link_provision_restore(bool registered){assert(!ap_live&&!portal_live&&lease&&registered);return ESP_OK;}
static void get_status(char out[4096]){assert(portal_live&&callbacks->status(NULL,out,4096)==ESP_OK);}
esp_err_t wifi_link_provision_candidate(const char *ssid,const char *pass,uint32_t timeout,wifi_setup_result_t *out){
    assert(ap_live&&portal_live&&!epoch&&lease&&paused&&timeout==30000&&!sem.held);
    assert(!strcmp(ssid,request.ssid)&&!strcmp(pass,request.password));
    char status[4096];get_status(status);assert(strstr(status,"candidate_connecting")&&strstr(status,"\"wifi\":\"pending\""));
    epoch=100+(++next_boot);*out=(wifi_setup_result_t){.epoch=epoch,.dhcp=true,.associated=true};return ESP_OK;
}
esp_err_t wifi_link_provision_candidate_end(void){assert(portal_live&&ap_live&&!sem.held);ended++;epoch=0;return ESP_OK;}
bool wifi_link_has_ip(void){return epoch!=0;}
uint32_t wifi_link_session(void){return epoch;}
bool r1_link_random_id(char out[33]){if(random_fails)return false;snprintf(out,33,"%032u",next_boot);return true;}
esp_err_t r1_link_open(network_transport_t transport,uint32_t generation,const r1_credentials_t *c,const char *pending,r1_link_t **out){
    assert(transport==NETWORK_WIFI&&generation==epoch&&!pending[0]&&!sem.held);
    assert(!strcmp(c->device,stored.device_id)&&!strcmp(c->model,stored.model)&&!strcmp(c->hardware,stored.hw_rev));
    assert(!strcmp(c->origin,request.origin)&&!strcmp(c->site,request.site)&&!strcmp(c->access_key,request.access_key));
    assert(strlen(c->boot)==32);char boot[33];snprintf(boot,sizeof boot,"%032u",next_boot);assert(!strcmp(c->boot,boot));
    char status[4096];get_status(status);assert(strstr(status,"\"wifi\":\"pass\"")&&strstr(status,"\"ready\":\"not_run\""));
    assert(!strstr(status,request.access_key)&&!strstr(status,request.origin)&&!strstr(status,first_token));
    assert(callbacks->submit(NULL,&request)==ESP_ERR_INVALID_STATE);
    assert(callbacks->cancel(NULL)==ESP_ERR_INVALID_STATE);
    assert(callbacks->scan(NULL,status,sizeof status)==ESP_OK&&strstr(status,"discovered"));
    opened++; if(drop_epoch)epoch++;
    ws.epoch=generation;*out=&ws;
    return fail_wss?ESP_FAIL:ESP_OK;
}
uint32_t r1_link_generation(const r1_link_t *s){assert(s==&ws);return ws.epoch;}
void r1_link_close(r1_link_t **s){assert(*s==&ws&&ap_live&&portal_live);closed++;*s=NULL;}
/* No fake for r1_link_activate, r1_link_receive, or legacy HTTPS probe:
 * any mistaken dependency on one fails to link this test. */
void esp_restart(void){assert(commits==1&&ap_stops==1&&portal_stops==1&&lease&&paused&&!ap_live);longjmp(restart_path,1);}

static void attempt(bool save)
{
    config_setup_candidate_t body=request;
    assert((save?callbacks->submit(NULL,&body):callbacks->preverify(NULL,&body))==ESP_OK);
    memset(&body,0xa5,sizeof body); /* portal can reuse its request buffer */
    command_t task={0};assert(xQueueReceive(&queue,&task,0));
    assert((task.action==VERIFY)==save);
    candidate_run(&task.candidate,save);
    for(size_t i=0;i<sizeof task.candidate;i++)assert(!((unsigned char *)&task.candidate)[i]);
}
int main(void)
{
    stored=(config_setup_snapshot_t){.revision=9,.wifi_state=CONFIG_WIFI_CONFIGURED,.identity_ready=true,.protocol=1};
    strcpy(stored.device_id,"saved-device");strcpy(stored.model,"saved-model");strcpy(stored.hw_rev,"saved-hw");
    strcpy(stored.values.origin,"https://old.example");strcpy(stored.values.site,"old-site");
    setup.mutex=&sem;setup.commands=&queue;setup.startup_revision=stored.revision;setup.controller_started=true;
    assert(window_enter()==ESP_OK);wifi_provisioning_activate();
    const int64_t deadline=setup.deadline;char status[4096];
    fail_wss=true;attempt(false);get_status(status);
    assert(strstr(status,"\"state\":\"failed\"")&&strstr(status,"wss_handshake")&&strstr(status,"not_verified"));
    assert(ended==1&&opened==1&&closed==1&&!commits);
    fail_wss=false;drop_epoch=true;attempt(true);get_status(status);
    assert(strstr(status,"candidate_epoch_or_window_expired")&&!commits);
    drop_epoch=false;random_fails=true;attempt(true);get_status(status);
    assert(strstr(status,"entropy")&&opened==2&&ended==3&&!commits);
    random_fails=false;attempt(false);get_status(status);
    assert(strstr(status,"\"state\":\"verified\"")&&strstr(status,"\"site_binding\":\"pass\"")&&strstr(status,"\"ready\":\"not_run\""));
    assert(ap_starts==1&&portal_starts==1&&!ap_stops&&!portal_stops&&setup.deadline==deadline);
    assert(!strcmp(setup.csrf,first_token)&&!strcmp(setup.saved.values.origin,"https://old.example"));
    if(!setjmp(restart_path))attempt(true);
    assert(commits==1&&stored.revision==10&&setup.committed_revision==10&&opened==4&&closed==4&&ended==5);
    puts("PASS R1 controller: AP/listeners/lease retained across fault and retry; temporary WSS never READY; concurrent callback snapshot safe; durable commit precedes shutdown");
    return 0;
}
