/* Real gateway JSON/receipt parser, real session (HELLO/READY), real route
 * epochs, real manager retry loop. Only HTTPS/RTOS/ethernet I/O are fixtures. */
#define LEASE_RETRY_HOST_TEST
#include "test_ethernet_session.c"
#undef main
static const char *scenario;
static unsigned hello_count, ready_count, business;
static uint32_t initial_generation;
static int64_t started_at, lease_deadline;
static char first_url[200], first_json[150];
static bool is(const char *mode) { return !strcmp(scenario, mode); }
esp_err_t https_post_observed_until(const char *url, const char *json, const char *auth,
        char *response,size_t capacity,int *status, https_diagnostics_t *diag,int64_t until)
{
    *diag=(https_diagnostics_t){.stage="http_complete"};
    if (strstr(url,"/session/")) {
        if (strstr(url,"/bootstrap")) ++hello_count; else ++ready_count;
        return base_native_post(url,json,auth,response,capacity,status);
    }
    assert(strstr(url,"/poll") || strstr(url,"/result"));
    assert(network_manager_generation()==initial_generation);
    assert(network_manager_transport()==NETWORK_ETHERNET);
    assert(network_manager_server_online() == !is("legacy"));
    ++business;
    if (!strncmp(scenario, "cold_", 5)) {
        if (business % 2) {
            diag->reused = !is("cold_no_warm");
            diag->stage = "read";
            now_us += 1509000; *status = -1;
            return ESP_ERR_TIMEOUT;
        }
        int64_t attempt_start = now_us;
        now_us += 2935000;
        diag->cold_measured = true;
        diag->cold = (https_cold_timing_t){.dns_ms={2500,250}, .connect_ms=140,
            .first_ms=45, .read_at_us=attempt_start+2890000};
        *status = 200;
        if (is("cold_link")) ++eth;
        if (is("cold_bad_json")) strcpy(response,"{}");
        else if (strstr(url,"/poll")) strcpy(response,"{\"command\":null}");
        else snprintf(response,capacity,"{\"operation\":{\"id\":\"%s\",\"status\":\"completed\"}}",
                  is("cold_bad_id") ? "11234567-89ab-cdef-0123-456789abcdef" : "01234567-89ab-cdef-0123-456789abcdef");
        return ESP_OK;
    }
    if (!strncmp(scenario, "edge_", 5)) {
        assert(business == 1);
        diag->complete_at_edge = true;
        *status = 200;
        if (is("edge_expired")) now_us = lease_deadline;
        else now_us += 1511000;
        if (is("edge_bad_json")) strcpy(response, "{}");
        else if (strstr(url, "/poll")) strcpy(response, "{\"command\":null}");
        else {
            const char *reported_id = is("edge_wrong_id") ? "11234567-89ab-cdef-0123-456789abcdef" :
                "01234567-89ab-cdef-0123-456789abcdef";
            snprintf(response, capacity, "{\"operation\":{\"id\":\"%s\",\"status\":\"completed\"}}", reported_id);
        }
        return ESP_OK;
    }
    if (business==1) {
        strcpy(first_url,url);strcpy(first_json,json);
        assert(until==started_at+7000000);
        *diag=(https_diagnostics_t){.reused=true,.stage=is("first_connect")?"connect_tls":"read"};
        now_us+=1500000;
        *status=-1;return ESP_ERR_TIMEOUT;
    }
    assert(!strcmp(url,first_url) && !strcmp(json,first_json));
    if (business==2) {
        assert(until==started_at+7000000);
        now_us=until;
        *diag=(https_diagnostics_t){.stage=is("dns")?"dns":"connect_tls",
                                    .tcp_connect_failure=is("native_connect")};
        *status=-1;
        if (is("link")) ++eth;
        if (is("certificate")) diag->certificate_flags=2;
        if (is("revoked")) { *status=401;return ESP_OK; }
        return (is("native_connect") || is("unknown_tls"))?ESP_FAIL:ESP_ERR_TIMEOUT;
    }
    /* Same synchronous call re-enters immediately: no worker sleep, no
     * telemetry or HELLO, no new URL/body or lease extension. */
    assert(business==3 && now_us==started_at+7000000);
    assert(hello_count==1 && ready_count==1);
    assert(server_session_retry_until(initial_generation)==lease_deadline);
    assert(until==started_at+11000000);
    assert(network_manager_last_ack_sec()==(unsigned)(started_at/1000000));
    if (is("continuous")) {
        now_us=until;*status=-1;diag->stage="read";return ESP_ERR_TIMEOUT;
    }
    now_us+=110000; *status=200;
    diag->complete_at_edge = is("poll") || is("result") || is("protocol");
    if (is("protocol")) strcpy(response,"{}");
    else if(strstr(url,"/poll")) strcpy(response,"{\"command\":null}");
    else strcpy(response,"{\"operation\":{\"id\":\"01234567-89ab-cdef-0123-456789abcdef\",\"status\":\"completed\"}}");
    return ESP_OK;
}
int main(int argc,char **argv)
{
    assert(argc==2);scenario=argv[1];
    now_us=20000000; eth=9; lease_ms=is("expired")?6500:60000;
    assert(erp_gateway_init()==ESP_OK && server_session_init()==ESP_OK);
    network_manager_refresh();
    initial_generation=network_manager_generation();
    if (is("legacy")) { /* no authenticated v1 lease at entry */ }
    else handshake();
    if (is("stale_ack")) now_us+=17000000;
    lease_deadline=server_session_retry_until(initial_generation);
    started_at=now_us;
    unsigned ack_before=network_manager_last_ack_sec();
    erp_gateway_command_t command;bool available=true;
    esp_err_t result=(is("result") || is("edge_result") || is("edge_wrong_id") || is("cold_result") || is("cold_bad_id"))?erp_gateway_report("01234567-89ab-cdef-0123-456789abcdef", ERP_GATEWAY_ACCEPTED):
                                 erp_gateway_poll(&command,&available);
    network_lease_retry_stats_t s=network_manager_lease_retry_stats();
    if (!strncmp(scenario, "cold_", 5)) {
        bool recorded=is("cold_poll") || is("cold_result");
        assert(business==2 && ((result==ESP_OK)==(recorded || is("cold_no_warm"))));
        assert(s.cold.poll==(unsigned)is("cold_poll") && s.cold.result==(unsigned)is("cold_result"));
        if (recorded) {
            const network_cold_retry_stats_t *c=&s.cold;
            assert(c->attempt==2 && c->main_dns_ms==2500 && c->backup_dns_ms==250 &&
                   c->tcp_tls_ms==140 && c->first_ms==45 && c->valid_ms==45 && c->total_ms==2935);
            char stats[1536];
            assert(telemetry_snapshot(stats,sizeof stats,NETWORK_ETHERNET)==ESP_OK);
            assert(strstr(stats,is("cold_result") ? "\"coldRetry\":{\"n\":[0,1],\"last\":[\"result\",2,2500,250,140,45,45,2935]}" :
                                                "\"coldRetry\":{\"n\":[1,0],\"last\":[\"poll\",2,2500,250,140,45,45,2935]}"));
            result=is("cold_poll")?erp_gateway_report("01234567-89ab-cdef-0123-456789abcdef",ERP_GATEWAY_ACCEPTED):
                                   erp_gateway_poll(&command,&available);
            s=network_manager_lease_retry_stats();
            assert(result==ESP_OK && business==4 && s.cold.poll==1 && s.cold.result==1);
            assert(network_manager_finish_lease_retry(true));
            s=network_manager_lease_retry_stats();
            assert(s.cold.poll==1 && s.cold.result==1 && !s.used);
        } else assert(!s.cold.attempt);
        printf("PASS observed cold recovery %s: %u HTTP calls, no extra diagnostic request\n",scenario,business);
        return 0;
    }
    if (!strncmp(scenario, "edge_", 5)) {
        assert(business == 1 && !s.used && !s.recovered && !s.escalated);
        assert((result == ESP_OK) == (is("edge_poll") || is("edge_result")));
        assert(s.edge_poll == (unsigned)is("edge_poll") && s.edge_result == (unsigned)is("edge_result"));
        assert(network_manager_finish_lease_retry(true));
        network_lease_retry_stats_t after = network_manager_lease_retry_stats();
        assert(after.edge_poll == s.edge_poll && after.edge_result == s.edge_result);
        printf("PASS strict edge confirmation %s: one HTTP, counters %u/%u\n", scenario, s.edge_poll, s.edge_result);
        return 0;
    }
    bool accepted=is("poll")||is("result")||is("native_connect");
    bool used=accepted||is("continuous")||is("protocol");
    assert(s.used==(unsigned)used && s.recovered==(unsigned)accepted && s.escalated==(unsigned)(used&&!accepted));
    assert(s.edge_poll == (unsigned)is("poll") && s.edge_result == (unsigned)is("result"));
    assert(business==(used?3u:is("first_connect")||is("legacy")?1u:2u));
    if (accepted) {
        assert(result==ESP_OK && network_manager_generation()==initial_generation);
        assert(server_session_retry_until(initial_generation)==lease_deadline && network_manager_last_ack_sec()==ack_before);
        assert(hello_count==1 && ready_count==1);
        char stats[1536];assert(telemetry_snapshot(stats,sizeof stats, NETWORK_ETHERNET)==ESP_OK);
        assert(strstr(stats,"\"leaseRetry\":{\"used\":1,\"recovered\":1,\"escalated\":0}"));
    } else {
        assert(result!=ESP_OK && (!network_manager_is_current(initial_generation) || !server_session_ready()));
        assert(now_us<=started_at+11000000);
    }
    printf("PASS lease retry %s: %u business POST, counters %u/%u/%u, total %.3fs\n",
           scenario,business,s.used,s.recovered,s.escalated,(double)(now_us-started_at)/1000000);
    return 0;
}
