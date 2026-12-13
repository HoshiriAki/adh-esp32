/* Exercise the deployed wire client against a controlled durable lease. */
#include <assert.h>
#include "../main/erp_gateway.c"

bool network_manager_finish_lease_retry(bool valid) { return valid; }
static int64_t now = 1000000;
static int random_byte, mode, calls;
static char reserved[96];
static unsigned generation = 3;

int64_t esp_timer_get_time(void) { return now; }
esp_err_t runtime_random_fill(void *p, size_t n) { memset(p, ++random_byte, n); return ESP_OK; }
uint32_t network_manager_generation(void) { return generation; }
bool network_manager_is_current(uint32_t g) { return g == generation; }
bool network_manager_server_result(uint32_t g, bool ok) { (void)ok;return g==generation; }

esp_err_t network_manager_post(const char *url,const char *json,const char *auth,char *response,size_t n,int *status)
{
    assert(strstr(url,"/huangpu/poll") && !strcmp(auth,"Bearer test"));
    calls++;
    *status=200;
    if(mode==1) {
        cJSON *o=cJSON_Parse(json);
        assert(cJSON_IsTrue(cJSON_GetObjectItem(o,"retryUnacknowledged")));
        const char *uuid=cJSON_GetStringValue(cJSON_GetObjectItem(o,"claimRequestId"));
        assert(erp_gateway_valid_id(uuid) && uuid[14]=='4' && strchr("89ab",uuid[19]));
        cJSON_Delete(o);
        snprintf(reserved,sizeof reserved,"%s",json);
        *status=-1;return ESP_ERR_TIMEOUT;
    }
    if(mode==2) {
        assert(!strcmp(json,reserved));
        snprintf(response,n,"{\"command\":{\"id\":\"00000000-0000-4000-8000-000000000042\",\"siteId\":\"huangpu\",\"mappingVersion\":\"E100\",\"row\":10,\"column\":4,\"holdMs\":200,\"expiresAt\":\"2026-12-14T00:00:15.000Z\"}}");
    } else if(mode==3) {
        assert(strcmp(json,reserved) && strcmp(json,"{}"));
        snprintf(response,n,"{\"command\":null}");
    } else if(mode==7 && !strstr(json,"retryUnacknowledged")) {
        assert(strstr(json,"claimRequestId"));
        snprintf(response,n,"{\"command\":null}");
    } else if((mode==4 || mode==7) && strcmp(json,"{}")) {
        *status=400;snprintf(response,n,"{\"error\":\"invalid_request\"}");
    } else if(mode==5) {
        assert(strcmp(json,"{}"));
        *status=503;return ESP_ERR_INVALID_RESPONSE;
    } else if(mode==6) {
        assert(!strcmp(json,reserved));
        *status=400;snprintf(response,n,"{\"error\":\"other_error\"}");
    } else {
        assert(!strcmp(json,"{}"));snprintf(response,n,"{\"command\":null}");
    }
    return ESP_OK;
}

int main(void)
{
    configured=true;strcpy(base_url,"https://example.org");strcpy(site_id,"huangpu");strcpy(authorization,"Bearer test");
    erp_gateway_command_t command; bool available;
    mode=1;assert(erp_gateway_poll(&command,&available)==ESP_ERR_TIMEOUT && !available);
    now+=2600000;generation++;
    mode=2;assert(erp_gateway_poll(&command,&available)==ESP_OK && available && command.column==4 && command.row==10 && command.generation==generation);
    mode=3;assert(erp_gateway_poll(&command,&available)==ESP_OK && !available);
    mode=1;assert(erp_gateway_poll(&command,&available)==ESP_ERR_TIMEOUT);
    mode=6;assert(erp_gateway_poll(&command,&available)==ESP_ERR_INVALID_RESPONSE);
    now+=18000000;mode=3;assert(erp_gateway_poll(&command,&available)==ESP_OK && !available);
    int before=calls;
    mode=5;assert(erp_gateway_poll(&command,&available)==ESP_ERR_INVALID_RESPONSE && calls==before+1);
    mode=4;assert(erp_gateway_poll(&command,&available)==ESP_OK && calls==before+4 && !available);
    mode=0;assert(erp_gateway_poll(&command,&available)==ESP_OK && !available);
    now+=61000000;mode=7;before=calls;
    assert(erp_gateway_poll(&command,&available)==ESP_OK && calls==before+2 && !available);
    assert(erp_gateway_poll(&command,&available)==ESP_OK && calls==before+3 && !available);
    now+=61000000;mode=3;assert(erp_gateway_poll(&command,&available)==ESP_OK && !available);
    puts("PASS same UUIDv4 poll ticket after lost claim response; original command and expiry, epoch renewal, new ticket after expiry or accepted response, safe legacy negotiation, no downgrade on 5xx");
    return 0;
}
