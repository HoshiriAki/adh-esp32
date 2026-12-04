#!/usr/bin/env python3
"""Deterministic real WiFi event/Manager commit ordering; external immutable evidence."""
import argparse,datetime,hashlib,json,os,shlex,subprocess
from pathlib import Path
P=Path(__file__).resolve().parents[1]
a=argparse.ArgumentParser();a.add_argument('--output-dir',type=Path,required=True);a.add_argument('--baseline',help='Read only WiFi/Manager implementation from this git revision for RED');a=a.parse_args()
out=a.output_dir/('run-'+datetime.datetime.now().strftime('%Y%m%dT%H%M%S-%f'));out.mkdir(parents=True)
s=out/'source';hashes={}
files=list((P/'main').glob('*.[ch]'))+list((P/'tests').glob('test_*session.c'))+[P/'tests/test_wifi_linearization.c',P/'tests/test_wifi_linearization.py',P/'tests/test_provision_wifi_stubs.h']
files += [p for f in ('network_stubs','ethernet_session_stubs') for p in (P/'tests'/f).rglob('*') if p.is_file()]
for p in files:
 r=p.relative_to(P);t=s/r;t.parent.mkdir(parents=True,exist_ok=True);t.write_bytes(p.read_bytes());hashes[str(r)]=hashlib.sha256(p.read_bytes()).hexdigest()
if a.baseline:
 for n in ('wifi_link.c','wifi_link.h','network_manager.c','network_manager.h'):
  data=subprocess.check_output(['git',*(['--git-dir='+os.environ['BASELINE_GIT_DIR']] if os.environ.get('BASELINE_GIT_DIR') else []),'show',a.baseline+':firmware/esp32/esp32_002_local/main/'+n],cwd=P)
  (s/'main'/n).write_bytes(data)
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
static int depth;
void test_lock_enter(void) {assert(!depth);depth=1;}
void test_lock_exit(void) {assert(depth==1);depth=0;}
void test_assert_unlocked(void) {assert(!depth);}
static struct {uint32_t bits;} group;
esp_event_base_t WIFI_EVENT="wifi",IP_EVENT="ip";
void *test_sta_pointer(void);
void test_wifi_init(void) {events=(EventGroupHandle_t)&group;sta=test_sta_pointer();}
void test_wifi_event(unsigned kind) {
 assert(!depth);
 ip_event_got_ip_t ip={.esp_netif=sta};
 ip.ip_info.ip.addr=++group.bits+0xc0a80100;
 if(kind==0)wifi_event(NULL,IP_EVENT,IP_EVENT_STA_LOST_IP,NULL);
 else if(kind==1)wifi_event(NULL,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,NULL);
 else wifi_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,&ip);
}
EventBits_t xEventGroupClearBits(EventGroupHandle_t g,EventBits_t b) {assert(!depth);uint32_t old=g->bits;g->bits&=~b;return old;}
EventBits_t xEventGroupSetBits(EventGroupHandle_t g,EventBits_t b) {assert(!depth);return g->bits|=b;}
EventBits_t xEventGroupGetBits(EventGroupHandle_t g) {assert(!depth);return g->bits;}
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *p) {assert(!depth);memset(p,0,sizeof *p);return ESP_OK;}
esp_err_t esp_netif_get_ip_info(esp_netif_t *n,esp_netif_ip_info_t *p) {(void)n;(void)p;assert(!depth);return ESP_FAIL;}
void led_status_post(int p) {(void)p;assert(!depth);}
''')
cmd=[os.environ.get('CC','gcc'),*shlex.split(os.environ.get('CFLAGS','')),'-std=c11','-D_POSIX_C_SOURCE=200809L','-Wall','-Wextra','-Werror','-DML307_HOST_TEST','-DWIFI_LINK_LINEARIZATION_TEST=1','-DCONFIG_CAB_ETHERNET_W5500=1','-DCONFIG_CAB_ERP_GATEWAY=1','-ffunction-sections','-fdata-sections','-Itests/ethernet_session_stubs','-Itests/network_stubs','-Imain','-Icjson','-Iwifi','tests/test_wifi_linearization.c','wifi/adapter.c','main/network_manager.c','main/server_session.c','main/erp_gateway.c','main/ml307_at.c','main/ml307_socket.c','main/telemetry.c','cjson/cJSON.c','-lm','-Wl,--gc-sections','-o',str((out/'wifi-linearization').resolve())]
codes=[]
with (out/'commands.log').open('w') as log:
 runs=[[str((out/'wifi-linearization').resolve()),str(i)] for i in range(3)] if a.baseline else [[str((out/'wifi-linearization').resolve())]]
 for i,c in enumerate([cmd,*runs]):
  print('COMMAND '+shlex.join(c),file=log,flush=True)
  r=subprocess.run(c,cwd=s,stdout=log,stderr=subprocess.STDOUT);codes.append(r.returncode);print('EXIT '+str(r.returncode),file=log,flush=True)
  if r.returncode and (i==0 or not a.baseline):break
for p in s.rglob('*'):
 if p.is_file():hashes[str(p.relative_to(s))]=hashlib.sha256(p.read_bytes()).hexdigest()
(out/'source-sha256.json').write_text(json.dumps(hashes,indent=2)+'\n')
result={'phase':'DIRTY iteration, not final HEAD qualification','baseline_implementation_revision':a.baseline,'output':str(out),'exits':codes,'CFLAGS':os.environ.get('CFLAGS',''),'log_sha256':hashlib.sha256((out/'commands.log').read_bytes()).hexdigest()}
(out/'result.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result,indent=2));print((out/'commands.log').read_text())
raise SystemExit(int(any(codes)))
