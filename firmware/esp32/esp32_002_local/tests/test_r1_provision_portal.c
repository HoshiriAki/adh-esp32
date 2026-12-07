/* Real bind_socket(), with no socket operations performed on the host. The
 * HOST_TEST seam keeps pthread/libc; ESP_PLATFORM enables R1 binding policy. */
#include <assert.h>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
static int fake_socket(int,int,int);
static int fake_close(int);
static int fake_bind(int,const struct sockaddr *,socklen_t);
static int fake_listen(int,int);
static int fake_setsockopt(int,int,int,const void *,socklen_t);
static int fake_fcntl(int,int,...);
#define socket fake_socket
#define close fake_close
#define bind fake_bind
#define listen fake_listen
#define setsockopt fake_setsockopt
#define fcntl fake_fcntl
#include "provision_portal.c"
#undef socket
#undef close
#undef bind
#undef listen
#undef setsockopt
#undef fcntl

const unsigned char _binary_provisioning_html_start[64]="<html>{{CSRF}}</html>",_binary_provisioning_html_end[]={0};
static int iface_failed,device_failed,type,steps,closed,sockets;
static int fake_socket(int domain,int kind,int protocol){assert(domain==AF_INET&&!protocol);type=kind;steps=0;sockets++;return 7;}
static int fake_close(int fd){assert(fd==7);closed++;return 0;}
esp_err_t wifi_link_provision_ap_ifname(char *out,size_t n){assert(n>=8&&steps==0);if(iface_failed==1)return ESP_FAIL;
    if(iface_failed==2)return ESP_OK; /* lwIP interprets empty as UNBIND */
    if(iface_failed==3){memset(out,'A',n);return ESP_OK;}
    strcpy(out,"ap3");steps++;return ESP_OK;
}
static int fake_setsockopt(int fd,int level,int opt,const void *value,socklen_t n){
    assert(fd==7&&level==SOL_SOCKET);
    if(opt==SO_BINDTODEVICE){assert(steps==1&&n==sizeof(struct ifreq)&&!strcmp(((const struct ifreq *)value)->ifr_name,"ap3"));steps++;return device_failed?-1:0;}
    assert(opt==SO_REUSEADDR&&steps==2);steps++;return 0;
}
static int fake_bind(int fd,const struct sockaddr *sa,socklen_t n){assert(steps==3&&fd==7&&n==sizeof(struct sockaddr_in));
    const struct sockaddr_in *sin=(const struct sockaddr_in *)sa;
    assert(sin->sin_family==AF_INET&&sin->sin_addr.s_addr==p.addr.s_addr&&ntohs(sin->sin_port)==(type==SOCK_STREAM?80:53));steps++;return 0;}
static int fake_fcntl(int fd,int cmd,...){assert(fd==7&&cmd==F_SETFL&&steps==4);steps++;return 0;}
static int fake_listen(int fd,int backlog){assert(fd==7&&backlog==3&&type==SOCK_STREAM&&steps==5);steps++;return 0;}
esp_err_t config_store_setup_validate(const config_setup_candidate_t *c){(void)c;abort();}
int main(void){
    assert(inet_pton(AF_INET,"192.168.4.1",&p.addr)==1);
    assert(bind_socket(SOCK_STREAM,80)==7&&steps==6);
    assert(bind_socket(SOCK_DGRAM,53)==7&&steps==5);
    for(iface_failed=1;iface_failed<=3;iface_failed++)assert(bind_socket(SOCK_STREAM,80)==-1&&steps==0);
    iface_failed=0;device_failed=1;assert(bind_socket(SOCK_DGRAM,53)==-1&&steps==2);
    assert(closed==4&&sockets==6);
    puts("PASS R1 HTTP and DNS physical AP confinement before IP bind; fail closed on lookup or SO_BINDTODEVICE failure");
    return 0;
}
