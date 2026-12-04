/* Real Config Store + Session + ERP integration. Reuse only existing host NVS
 * and radio/time mocks, replacing the historical impossible "secret" snapshot. */
#define main config_regression_main
#include "test_config_store.c"
#undef main
#define main network_regression_main
#define config_store_get_str unused_regression_get_str
#define config_store_get_u8 unused_regression_get_u8
#define https_post regression_https_post
#include "test_network_session.c"
#undef main
#undef config_store_get_str
#undef config_store_get_u8
#undef https_post
#include "erp_https.h"
static unsigned posts, ack_fault;
static const char *response_override;
static int response_status=200;
static const char *expected_origin="https://erp.example";
static const char *expected_key="BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB";
static void response_ack(const char *json,char *out,size_t cap)
{
 ack_body(json,out,cap);
 if(!ack_fault)return;
 cJSON *a=cJSON_Parse(out);assert(a);
 const char *key=ack_fault==1?"deviceId":ack_fault==2?"bootId":ack_fault==3?"sessionId":
                 ack_fault==4?"sessionNonce":"requestId";
 cJSON_ReplaceItemInObjectCaseSensitive(a,key,cJSON_CreateString(ack_fault==3?"bad/id":"wrong"));
 char *s=cJSON_PrintUnformatted(a);assert(strlen(s)<cap);strcpy(out,s);free(s);cJSON_Delete(a);
}
esp_err_t https_post(const char *url,const char *json,const char *auth,char *response,size_t cap,int *status)
{
 ++posts;char bearer[200];snprintf(bearer,sizeof bearer,"Bearer %s",expected_key);
 assert(!strcmp(auth,bearer));assert(!strncmp(url,expected_origin,strlen(expected_origin)));
 if(response_override){assert(strlen(response_override)<cap);strcpy(response,response_override);*status=response_status;return ESP_OK;}
 if(strstr(url,"/session/")){*status=200;response_ack(json,response,cap);return ESP_OK;}
 /* Existing command/telemetry response fixture, without its legacy short key. */
 return regression_https_post(url,json,"Bearer secret",response,cap,status);
}
esp_err_t https_dns_probe(const char *host,uint32_t timeout)
{assert(!strcmp(host,expected_origin+8) && timeout==5000);return ESP_OK;}
esp_err_t https_post_diagnosed(const char *url,const char *json,const char *auth,char *r,size_t n,int *status,https_diagnostics_t *d)
{memset(d,0,sizeof *d);d->connected=true;return https_post(url,json,auth,r,n,status);}
static esp_err_t boundary_poll(erp_gateway_command_t *cmd,bool *found)
{
 /* Invalid responses deliberately invalidate routing/back off. Advance the
  * independent real monotonic route deadline before testing the next body. */
 now_us+=61000000;network_manager_refresh();return erp_gateway_poll(cmd,found);
}
static esp_err_t boundary_report(const char *id,erp_gateway_outcome_t outcome)
{now_us+=61000000;network_manager_refresh();return erp_gateway_report(id,outcome);}
static void gateway_boundaries(void)
{
 static const char valid_command[]="{\"command\":{\"id\":\"01234567-89ab-cdef-0123-456789abcdef\",\"siteId\":\"site-1\",\"mappingVersion\":\"E100\",\"holdMs\":200,\"row\":1,\"column\":1,\"expiresAt\":\"2026-12-01T00:00:00.000Z\"}}";
 const struct {const char *key,*json;} bad[]={
  {"id","\"01234567-89AB-cdef-0123-456789abcdef\""},{"id","\"short\""},
  {"siteId","\"other-site\""},{"mappingVersion","\"E101\""},{"holdMs","201"},
  {"row","0"},{"row","11"},{"row","1.5"},{"column","5"},{"column","null"},
  {"expiresAt","\"2026-02-30T00:00:00.000Z\""}
 };
 erp_gateway_command_t cmd;bool found;
 for(unsigned i=0;i<sizeof bad/sizeof *bad;i++) {
  cJSON *body=cJSON_Parse(valid_command);assert(body);
  cJSON *item=cJSON_GetObjectItemCaseSensitive(body,"command");
  cJSON_ReplaceItemInObjectCaseSensitive(item,bad[i].key,cJSON_Parse(bad[i].json));
  char *s=cJSON_PrintUnformatted(body);response_override=s;
  assert(boundary_poll(&cmd,&found)==ESP_ERR_INVALID_RESPONSE && !found);
  free(s);cJSON_Delete(body);
 }
 const char *malformed[]={"{}","{\"command\":null,\"command\":null}","{\"command\":null} trailing"};
 for(unsigned i=0;i<sizeof malformed/sizeof *malformed;i++) {
  response_override=malformed[i];assert(boundary_poll(&cmd,&found)==ESP_ERR_INVALID_RESPONSE && !found);
 }
 response_override="{\"command\":null}";assert(boundary_poll(&cmd,&found)==ESP_OK && !found);
 response_status=401;assert(boundary_poll(&cmd,&found)==ESP_ERR_INVALID_RESPONSE);response_status=200;
 const char *id="01234567-89ab-cdef-0123-456789abcdef";
 const char *terminal[]={"completed","failed","needs_review"};char ack[256];
 for(unsigned i=0;i<3;i++) {
  snprintf(ack,sizeof ack,"{\"operation\":{\"id\":\"%s\",\"status\":\"%s\"}}",id,terminal[i]);
  response_override=ack;assert(boundary_report(id,ERP_GATEWAY_ACCEPTED)==ESP_OK);
 }
 const char *bad_result[]={"{}","{\"operation\":{\"id\":\"wrong\",\"status\":\"completed\"}}",
  "{\"operation\":{\"id\":\"01234567-89ab-cdef-0123-456789abcdef\",\"status\":\"pending\"}}"};
 for(unsigned i=0;i<sizeof bad_result/sizeof *bad_result;i++) {
  response_override=bad_result[i];assert(boundary_report(id,ERP_GATEWAY_ACCEPTED)==ESP_ERR_INVALID_RESPONSE);
 }
 unsigned prior=posts;
 assert(boundary_report("bad",ERP_GATEWAY_ACCEPTED)==ESP_ERR_INVALID_ARG);
 assert(boundary_report(id,(erp_gateway_outcome_t)99)==ESP_ERR_INVALID_ARG);
 char out[64];assert(erp_gateway_device_post("../bad","{}",out,sizeof out)==ESP_ERR_INVALID_ARG);
 assert(posts==prior);response_override=NULL;
 puts("PASS Gateway boundaries: site/UUID/mapping/hold/coordinates/UTC/JSON/HTTP, exact terminal result ACK and operation path remain independently validated");
}
static void initialize(void)
{
 assert(config_store_init()==ESP_OK);
 assert(erp_gateway_init()==ESP_OK && server_session_init()==ESP_OK);
 network_manager_invalidate();network_manager_refresh();
}
int main(void)
{
 /* These values really crossed valid(), rather than a mock claiming they did. */
 fresh_identity();initialize();handshake();assert(network_manager_server_online());
 assert(!strcmp(erp_gateway_origin(),expected_origin));
 assert(!strcmp(erp_gateway_authorization(),"Bearer BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB"));
 erp_gateway_command_t cmd;bool found;
 assert(erp_gateway_poll(&cmd,&found)==ESP_OK && found && cmd.row==1 && cmd.column==1);
 assert(server_session_command_allowed(cmd.generation) && erp_gateway_command_is_current(&cmd));
 server_provision_result_t r;
 assert(server_session_provision_probe(expected_origin,"site-1",expected_key,wifi,&r)==ESP_OK);
 assert(r.bootstrap==PROVISION_CHECK_PASS && r.ready==PROVISION_CHECK_PASS);
 for(ack_fault=1;ack_fault<=5;ack_fault++) {
  assert(server_session_provision_probe(expected_origin,"site-1",expected_key,wifi,&r)==ESP_ERR_INVALID_RESPONSE);
  assert(r.bootstrap==PROVISION_CHECK_FAIL && r.ready==PROVISION_CHECK_NOT_RUN);
 }
 ack_fault=0;
 gateway_boundaries();
 /* Every required getter remains an independent missing-field/error boundary. */
 for(unsigned id=8;id<=13;id++) {
  fresh_identity();remove_item(fields[id].ns,fields[id].key);assert(config_store_init()==ESP_OK);
  if(id<=10){assert(erp_gateway_init()==ESP_ERR_NVS_NOT_FOUND);assert(!erp_gateway_origin() && !erp_gateway_authorization());}
  else {
   assert(server_session_init()==ESP_ERR_NVS_NOT_FOUND);unsigned prior=posts;
   assert(server_session_provision_probe(expected_origin,"site-1",expected_key,wifi,&r)==ESP_ERR_INVALID_STATE);
   assert(r.layer==PROVISION_ERROR_IDENTITY_MISSING && posts==prior);
  }
 }
 fresh();uint8_t zero=0;put("device_cfg","protocol",U8,&zero,1);
 assert(config_store_init()==ESP_OK && server_session_init()==ESP_OK && server_session_legacy_mode());
 unsigned prior=posts;
 assert(server_session_provision_probe(expected_origin,"site-1",expected_key,wifi,&r)==ESP_ERR_INVALID_STATE);
 assert(r.layer==PROVISION_ERROR_IDENTITY_MISSING && posts==prior);
 /* Missing protocol in a valid schema2 snapshot retains the explicit init
  * default, but is NOT identity-ready for provisioning (no silent migration). */
 fresh_identity();assert(config_store_init()==ESP_OK);snapshot_t raw=current;
 memset(&raw.values[14],0,sizeof raw.values[14]);raw.crc=crc32(&raw,offsetof(snapshot_t,crc));
 put("cfg_store","state",0,&raw,sizeof raw);reboot();
 assert(config_store_init()==ESP_OK && server_session_init()==ESP_OK && !server_session_legacy_mode());
 assert(server_session_provision_probe(expected_origin,"site-1",expected_key,wifi,&r)==ESP_ERR_INVALID_STATE);
 /* Maximum-sized actual validated identities and visible-ASCII key initialize,
  * retain exact bytes and complete both active/probe ACK bindings. */
 fresh_identity();char device[65],m[33],hw[33],key[193],origin[128],site[33];
 memcpy(origin,"https://",8);memset(origin+8,'a',63);origin[71]='.';memset(origin+72,'b',55);origin[127]=0;
 memset(site,'S',32);site[32]=0;
 put("erp_cfg","base_url",STR,origin,sizeof origin);put("erp_cfg","site_id",STR,site,sizeof site);expected_origin=origin;
 memset(device,'D',64);device[64]=0;memset(m,'M',32);m[32]=0;memset(hw,'H',32);hw[32]=0;
 for(unsigned i=0;i<192;i++){key[i]=(char)(0x21+i%94);}key[192]=0;
 put("device_cfg","device_id",STR,device,sizeof device);put("device_cfg","model",STR,m,sizeof m);
 put("device_cfg","hw_rev",STR,hw,sizeof hw);put("erp_cfg","token",STR,key,sizeof key);
 expected_key=key;initialize();handshake();
 assert(!strcmp(erp_gateway_origin(),origin));
 assert(server_session_provision_probe(expected_origin,site,expected_key,wifi,&r)==ESP_OK);
 puts("PASS real validated ConfigStore -> Session/Gateway: required getters, legacy0/default1, maximum identity/key, exact Bearer/origin, active Bootstrap/Ready and ERP command, probe ACK device/boot/session/nonce/request rejection");
 return 0;
}
