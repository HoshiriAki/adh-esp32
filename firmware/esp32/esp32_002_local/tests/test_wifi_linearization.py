#!/usr/bin/env python3
"""Deterministic real WiFi event/Manager commit ordering; external immutable evidence."""
import argparse,datetime,hashlib,json,os,shlex,subprocess,sys
from pathlib import Path
P=Path(__file__).resolve().parents[1]
a=argparse.ArgumentParser();a.add_argument('--output-dir',type=Path,required=True);a.add_argument('--baseline',help='Read only WiFi/Manager implementation from this git revision for RED');a.add_argument('--ethernet-baseline',help='Use the baseline Manager and run the Ethernet CAS regression');a=a.parse_args()
out=a.output_dir/('run-'+datetime.datetime.now().strftime('%Y%m%dT%H%M%S-%f'));out.mkdir(parents=True)
s=out/'source';hashes={}
files=list((P/'main').glob('*.[ch]'))+list((P/'tests').glob('test_*session.c'))+[P/'tests/test_wifi_linearization.c',P/'tests/test_wifi_linearization.py',P/'tests/test_provision_wifi_stubs.h']
files += [p for f in ('network_stubs','ethernet_session_stubs') for p in (P/'tests'/f).rglob('*') if p.is_file()]
for p in files:
 r=p.relative_to(P);t=s/r;t.parent.mkdir(parents=True,exist_ok=True);t.write_bytes(p.read_bytes());hashes[str(r)]=hashlib.sha256(p.read_bytes()).hexdigest()
historical = a.baseline or a.ethernet_baseline
if historical:
 # These options replay the earlier Wi-Fi/Ethernet RED fixtures with their
 # original Manager interface. New Cellular tests run from current sources.
 original = '61d64ac9a979a142d6ce036a1fe964e87292c0a3570133f01f5a083fd90f3743'
 def copy_from(revision, files):
  git = ['git', *(['--git-dir='+os.environ['BASELINE_GIT_DIR']] if os.environ.get('BASELINE_GIT_DIR') else [])]
  for name in files:
   (s/name).write_bytes(subprocess.check_output(
       [*git, 'show', revision+':firmware/esp32/esp32_002_local/'+name], cwd=P))
 copy_from(original, ('tests/test_wifi_linearization.c','tests/test_network_session.c','main/server_session.c'))
 names = ['main/network_manager.c','main/network_manager.h']
 if a.baseline: names += ['main/wifi_link.c','main/wifi_link.h']
 if a.ethernet_baseline: names += ['main/server_session.c']
 copy_from(historical, names)
cj=Path(os.environ.get('CJSON_DIR') or Path(os.environ.get('IDF_PATH',''))/'components/json/cJSON')
if not (cj/'cJSON.c').is_file(): raise SystemExit('Set CJSON_DIR or IDF_PATH to existing cJSON source')
for n in ('cJSON.c','cJSON.h'):
 t=s/'cjson'/n;t.parent.mkdir(exist_ok=True);t.write_bytes((cj/n).read_bytes())
(s/'tests/ethernet_session_stubs/esp_log.h').write_text('#pragma once\nvoid test_log_warning(const char *,const char *,...);\n#define ESP_LOGW(...) test_log_warning(__VA_ARGS__)\n')
# WiFi gets isolated SDK headers, while project Manager/Session remain real.
w=s/'wifi';w.mkdir()
for n in ('wifi_link.c','wifi_link.h'): (w/n).write_bytes((s/'main'/n).read_bytes())
h=(P/'tests/test_provision_wifi_stubs.h').read_text()
start=h.index('typedef int esp_err_t;');end=h.index('#ifndef CONFIG_CAB_ERP_GATEWAY')
h=h[:start]+'#include "esp_err.h"\n#include "network_manager.h"\n#define ESP_ERR_WIFI_NOT_STARTED 500\n#define ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED 501\n#define ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED 502\n'+h[end:]
h=h.replace('typedef enum { NETWORK_NONE, NETWORK_WIFI, NETWORK_CELLULAR, NETWORK_ETHERNET } network_transport_t;','')
h=h.replace('esp_err_t event_journal_submit(int,const char *,size_t,int64_t);','esp_err_t event_journal_submit(uint16_t,const void *,size_t,uint64_t);')
h+='\n#undef portENTER_CRITICAL\n#undef portEXIT_CRITICAL\ntypedef int portMUX_TYPE;\n#define portMUX_INITIALIZER_UNLOCKED 0\nvoid test_lock_enter(void);\nvoid test_lock_exit(void);\n#define portENTER_CRITICAL(p) ((void)(p),test_lock_enter())\n#define portEXIT_CRITICAL(p) ((void)(p),test_lock_exit())\nesp_netif_t *esp_netif_get_default_netif(void);\nesp_err_t esp_netif_set_default_netif(esp_netif_t *);\nesp_err_t esp_netif_get_netif_impl_name(esp_netif_t *,char *);\n'
(w/'sdk.h').write_text(h)
for n in ('esp_event.h','esp_log.h','esp_netif.h','esp_wifi.h','freertos/FreeRTOS.h','freertos/event_groups.h','freertos/semphr.h','freertos/task.h','led_status.h','config_store.h','event_journal.h','runtime_events.h','runtime_random.h','esp_timer.h'):
 t=w/n;t.parent.mkdir(parents=True,exist_ok=True);t.write_text('#include "sdk.h"\n')
(w/'adapter.c').write_text('''#ifndef WIFI_LINK_LINEARIZATION_TEST
#error test adapter must never enter production
#endif
#include "wifi_link.c"
#include <assert.h>
#include <errno.h>
#include <pthread.h>

static pthread_mutex_t session_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t schedule_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t event_progress = PTHREAD_COND_INITIALIZER;
static pthread_t event_thread;
static _Thread_local bool depth, scheduled_event;
static bool event_contended, event_finished;
static unsigned scheduled_kind;

void test_before_manager_lock(void);
void test_lock_enter(void)
{
    assert(!depth);
#ifndef PR22_HISTORICAL_FIXTURE
    if (!scheduled_event) test_before_manager_lock();
#endif
    if (scheduled_event) {
        int rc = pthread_mutex_trylock(&session_lock);
        if (rc == EBUSY) {
            assert(!pthread_mutex_lock(&schedule_lock));
            event_contended = true;
            assert(!pthread_cond_signal(&event_progress));
            assert(!pthread_mutex_unlock(&schedule_lock));
            assert(!pthread_mutex_lock(&session_lock));
        } else assert(!rc);
    } else assert(!pthread_mutex_lock(&session_lock));
    depth = true;
}
void test_lock_exit(void)
{
    assert(depth);
    depth = false;
    assert(!pthread_mutex_unlock(&session_lock));
}
void test_assert_unlocked(void) { assert(!depth); }
static struct {uint32_t bits;} group;
esp_event_base_t WIFI_EVENT="wifi",IP_EVENT="ip";
void *test_sta_pointer(void);
void test_wifi_init(void) {events=(EventGroupHandle_t)&group;sta=test_sta_pointer();}
void test_wifi_event(unsigned kind) {
 assert(!depth);
 ip_event_got_ip_t ip={.esp_netif=sta};
 static uint32_t ip_sequence;
 ip.ip_info.ip.addr=++ip_sequence+0xc0a80100;
 if(kind==0)wifi_event(NULL,IP_EVENT,IP_EVENT_STA_LOST_IP,NULL);
 else if(kind==1)wifi_event(NULL,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,NULL);
 else wifi_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,&ip);
}
/* Return only when the real event reaches the held mux or finishes with
 * an uncontended mux. The latter reproduces the old CAS/publication gap. */
static void *publish_event(void *unused)
{
    (void)unused;
    scheduled_event = true;
#ifndef PR22_HISTORICAL_FIXTURE
    if (scheduled_kind >= 4) {
        network_manager_publish_cellular(false);
        if (scheduled_kind == 5) network_manager_publish_cellular(true);
    } else
#endif
    test_wifi_event(scheduled_kind);
    assert(!pthread_mutex_lock(&schedule_lock));
    event_finished = true;
    assert(!pthread_cond_signal(&event_progress));
    assert(!pthread_mutex_unlock(&schedule_lock));
    return NULL;
}
bool test_start_wifi_event(unsigned kind)
{
    assert(!pthread_mutex_lock(&schedule_lock));
    event_contended = event_finished = false;
    scheduled_kind = kind;
    assert(!pthread_create(&event_thread, NULL, publish_event, NULL));
    while (!event_contended && !event_finished)
        assert(!pthread_cond_wait(&event_progress, &schedule_lock));
    assert(event_contended != event_finished);
    bool contended = event_contended;
    assert(!pthread_mutex_unlock(&schedule_lock));
    return contended;
}
void test_join_wifi_event(void)
{
    assert(!depth);
    assert(!pthread_join(event_thread, NULL));
}

EventBits_t xEventGroupClearBits(EventGroupHandle_t g,EventBits_t b) {assert(!depth);uint32_t old=g->bits;g->bits&=~b;return old;}
EventBits_t xEventGroupSetBits(EventGroupHandle_t g,EventBits_t b) {assert(!depth);return g->bits|=b;}
EventBits_t xEventGroupGetBits(EventGroupHandle_t g) {assert(!depth);return g->bits;}
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *p) {assert(!depth);memset(p,0,sizeof *p);return ESP_OK;}
esp_err_t esp_netif_get_ip_info(esp_netif_t *n,esp_netif_ip_info_t *p) {(void)n;(void)p;assert(!depth);return ESP_FAIL;}
void led_status_post(int p) {(void)p;assert(!depth);}
''')
# Instrument only the Manager's successful strong CAS. Keep the seam outside
# production and use the same splice on the baseline and the fixed source.
(w/'manager.c').write_text('''#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
void test_manager_cas_committed(void);
static bool test_manager_cas(_Atomic uint32_t *value, uint32_t *expected, uint32_t next)
{
    if (!atomic_compare_exchange_strong(value, expected, next)) return false;
    test_manager_cas_committed();
    return true;
}
#undef atomic_compare_exchange_strong
#define atomic_compare_exchange_strong test_manager_cas
#ifndef PR22_HISTORICAL_FIXTURE
#define network_manager_server_result manager_server_result_fixture
#endif
#include "../main/network_manager.c"
#ifndef PR22_HISTORICAL_FIXTURE
#undef network_manager_server_result
void test_before_server_result(bool authenticated);
bool network_manager_server_result(uint32_t epoch, bool authenticated)
{
    test_before_server_result(authenticated);
    return manager_server_result_fixture(epoch, authenticated);
}
uint64_t test_cell_revision(void) { return cell_revision; }
uint32_t test_authenticated_epoch(void) { return atomic_load(&authenticated_epoch); }
#endif
''')
cmd=[os.environ.get('CC','gcc'),*shlex.split(os.environ.get('CFLAGS','')),'-std=c11','-D_POSIX_C_SOURCE=200809L','-Wall','-Wextra','-Werror','-DML307_HOST_TEST','-DWIFI_LINK_LINEARIZATION_TEST=1','-DCONFIG_CAB_ETHERNET_W5500=1','-DCONFIG_CAB_ERP_GATEWAY=1','-ffunction-sections','-fdata-sections','-Itests/ethernet_session_stubs','-Itests/network_stubs','-Imain','-Icjson','-Iwifi','tests/test_wifi_linearization.c','wifi/adapter.c','wifi/manager.c','main/server_session.c','main/erp_gateway.c','main/ml307_at.c','main/ml307_socket.c','main/telemetry.c','cjson/cJSON.c','-lm','-pthread','-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections','-o',str((out/'wifi-linearization').resolve())]
if historical: cmd.insert(1, '-DPR22_HISTORICAL_FIXTURE=1')
codes=[]
with (out/'commands.log').open('w') as log:
 runs=[[str((out/'wifi-linearization').resolve()),str(i)] for i in range(3)] if a.baseline else [[str((out/'wifi-linearization').resolve()), 'ethernet-race']] if a.ethernet_baseline else [[str((out/'wifi-linearization').resolve())]]
 for i,c in enumerate([cmd,*runs]):
  print('COMMAND '+shlex.join(c),file=log,flush=True)
  r=subprocess.run(c,cwd=s,stdout=log,stderr=subprocess.STDOUT);codes.append(r.returncode);print('EXIT '+str(r.returncode),file=log,flush=True)
  if r.returncode and (i==0 or not a.baseline):break
for p in s.rglob('*'):
 if p.is_file():hashes[str(p.relative_to(s))]=hashlib.sha256(p.read_bytes()).hexdigest()
(out/'source-sha256.json').write_text(json.dumps(hashes,indent=2)+'\n')
result={'phase':'DIRTY iteration, not final HEAD qualification','baseline_implementation_revision':a.baseline or a.ethernet_baseline,'output':str(out),'exits':codes,'CFLAGS':os.environ.get('CFLAGS',''),'log_sha256':hashlib.sha256((out/'commands.log').read_bytes()).hexdigest()}
(out/'result.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result,indent=2));print((out/'commands.log').read_text())
raise SystemExit(int(any(codes)))
