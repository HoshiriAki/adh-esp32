"""Exercise the production registration policy with scripted UART and wired health."""
from pathlib import Path
import subprocess, tempfile
r=Path(__file__).parent
src=(r.parent/'main/ml307_at.c').read_text()
guard=src[src.index('static bool recovery_allowed('):src.index('static void worker(')]
start=guard.index('static int registration_diagnostic')
end=guard.index('/* Reset the one-shot latch',start)
guard=guard[:start]+'''static int registration_diagnostic(bool before,ml307_diag_t *out){
  assert(before);out->selection=selection;strcpy(out->cause,cause);
  return ml307_socket_functionality(&socket_core);
}
'''+guard[end:]
defines=src[src.index('#define RECOVERY_ACK_AGE_SEC'):src.index('esp_err_t ml307_at_request_')]
setup=r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>
#include <assert.h>
enum {NETWORK_NONE,NETWORK_WIFI,NETWORK_ETHERNET,NETWORK_CELLULAR};
typedef int network_transport_t;
enum {RUNTIME_EVENT_NETWORK};
#define ESP_LOGW(...) ((void)0)
static struct {bool broken, connected;} socket_core;
enum {ESP_OK=0};
static struct {unsigned rssi,reg_status_plus_one,pdp_state;bool registration_idle,attachment_reported,attached;} status;
static bool auto_select_attempted,registration_denied;
static unsigned selection_states, selects;
static int selection, new_state;
static const char *cause;
typedef struct {int selection,cause_code;char cause[24];} ml307_diag_t;
static void ml307_socket_read_reject(void *s,ml307_diag_t *d){(void)s;d->cause_code=-1;strcpy(d->cause,"test");}
#define xSemaphoreTake(...) ((void)0)
#define xSemaphoreGive(...) ((void)0)
static bool ml307_at_status_eligible(void *s){(void)s;return status.attached && status.pdp_state==3;}
static int ml307_socket_enable_reg_urc(void *s,int *cme){(void)s;*cme=-1;return 0;}
static int ml307_socket_select_auto(void *s,int *cme){(void)s;++selects;*cme=-1;return 0;}
static unsigned t,ack,route,was_route,standby_fault_since,last_fault_sample,last_recovery_attempt,rb,c1,at;
static atomic_uint recovery_requested_at;
static bool online,renew;
static int mode;static char event[256];
static int64_t esp_timer_get_time(void){return (int64_t)t*1000000;}
static bool network_manager_server_online(void){return online;}
static int network_manager_transport(void){return route;}
static unsigned network_manager_last_ack_sec(void){return ack;}
static int network_manager_last_ack_route(void){return was_route;}
static bool recover(void){return true;}
static int ml307_socket_command(void *s,const char *cmd){(void)s;if(!strcmp(cmd,"AT"))++at;else if(!strcmp(cmd,"AT+CFUN=1"))++c1;else if(!strcmp(cmd,"AT+CEREG?")){
 status.registration_idle=new_state==0;if(new_state==3)registration_denied=true;}else assert(0);return 0;}
static int ml307_socket_functionality(void *s){(void)s;if(renew)ack=t;return mode;}
static int ml307_socket_reboot(void *s){(void)s;++rb;return 0;}
static void network_manager_publish_cellular(bool v){assert(!v);}
static int event_journal_submit(int k,const char *b,size_t n,int64_t m){(void)k;(void)n;(void)m;snprintf(event,sizeof event,"%s",b);return 0;}
static void reset(void){t=2000;standby_fault_since=1550;last_fault_sample=2000;ack=1998;route=was_route=NETWORK_ETHERNET;online=true;renew=false;mode=1;status.rssi=27;rb=c1=at=0;last_recovery_attempt=0;recovery_requested_at=0;socket_core.connected=false;event[0]=0;selects=0;registration_denied=false;auto_select_attempted=false;selection=0;cause="unavailable";new_state=0;status.registration_idle=true;status.attachment_reported=true;status.attached=false;status.pdp_state=0;}
'''
main=r'''
int main(void){
 reset();assert(service_recovery_request()&&selects==1&&!rb&&at==1);t+=3601;ack=t;last_fault_sample=t;
 assert(!service_recovery_request()&&selects==1&&!rb);observe_auto_selection();
 status.attached=true;status.pdp_state=3;observe_auto_selection();assert(!auto_select_attempted);
 reset();new_state=3;assert(service_recovery_request()&&!selects&&registration_denied&&!rb);
 reset();new_state=2;assert(service_recovery_request()&&!selects&&!rb);
 reset();selection=1;assert(!service_recovery_request()&&!selects&&!rb);
 reset();cause="congestion";assert(!service_recovery_request()&&registration_denied&&!selects&&!rb);
 reset();selection=-1;assert(!service_recovery_request()&&!selects&&!rb);
 reset();mode=4;assert(service_recovery_request()&&c1==1&&rb==0);
 reset();status.rssi=99;assert(!service_recovery_request()&&at==1&&rb==0);
 reset();mode=-1;assert(!service_recovery_request()&&rb==0);
 reset();socket_core.connected=true;assert(!service_recovery_request()&&at==0&&rb==0);
 reset();standby_fault_since=t-179;assert(!service_recovery_request()&&at==0);
 reset();last_fault_sample=t-46;assert(!service_recovery_request()&&at==0);
 reset();online=false;standby_fault_since=0;ack=t-241;recovery_requested_at=t-61;assert(!service_recovery_request()&&at==0);
 reset();online=false;route=NETWORK_NONE;ack=t-241;recovery_requested_at=t;assert(service_recovery_request()&&rb==1);
 reset();online=false;route=NETWORK_NONE;ack=t-241;recovery_requested_at=t;renew=true;assert(!service_recovery_request()&&rb==0);
 reset();online=false;route=NETWORK_NONE;ack=t-239;recovery_requested_at=t;assert(!service_recovery_request()&&at==0);
 reset();was_route=NETWORK_CELLULAR;assert(!service_recovery_request()&&at==0);
 puts("PASS: wired and outage gates, one selection per outage, rearm after packet context, denial/search before selection, congestion, manual mode, UART ownership and ACK recovery");
}
'''
with tempfile.TemporaryDirectory() as td:
 p=Path(td);(p/'r.c').write_text(setup+defines+guard+main)
 subprocess.run(['cc','-std=c11','-fsanitize=address,undefined','-Wall','-Werror',str(p/'r.c'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
