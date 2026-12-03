/* Real mbedTLS + production AT Socket + production HTTP client, TCP modem emulator. */
#include "ml307_tls.h"
#include "ml307_at.h"
#include "network_manager.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/ssl.h"
#include "psa/crypto.h"
#include "mbedtls/debug.h"
#include <sys/socket.h>
#include <arpa/inet.h>
#include <sys/select.h>
#include <unistd.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <openssl/rand.h>
static int fd=-1,port,leased,released;static unsigned generation=1;
static char rxbuf[8192],cmd[4096];static size_t used,pos,len;
static ml307_socket_t sock;
static mbedtls_x509_crt ca;
static void debug(void *ctx,int level,const char *file,int line,const char *str){(void)ctx;(void)file;(void)line;if(level<=1)fprintf(stderr,"mbedTLS: %s",str);}
int64_t esp_timer_get_time(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (int64_t)t.tv_sec*1000000+t.tv_nsec/1000;}
esp_err_t runtime_random_fill(void *p,size_t n){return RAND_bytes(p,(int)n)==1?ESP_OK:ESP_FAIL;}
int esp_crt_bundle_attach(mbedtls_ssl_config *cfg){mbedtls_ssl_conf_dbg(cfg,debug,NULL);mbedtls_debug_set_threshold(1);mbedtls_x509_crt_init(&ca);int r=mbedtls_x509_crt_parse_file(&ca,getenv("ML307_CA"));if(r)return -1;mbedtls_ssl_conf_ca_chain(cfg,&ca,NULL);return 0;}
void esp_crt_bundle_detach(mbedtls_ssl_config *cfg){(void)cfg;mbedtls_x509_crt_free(&ca);}
uint32_t network_manager_generation(void){return generation;}
bool network_manager_is_current(uint32_t g){return generation==g;}
network_transport_t network_manager_transport(void){return NETWORK_CELLULAR;}
static void queue(const char *p){size_t n=strlen(p);if(pos==len)pos=len=0;assert(len+n<sizeof rxbuf);memcpy(rxbuf+len,p,n+1);len+=n;}
static int hex(char c){return c<='9'?c-'0':c-'A'+10;}
static int wr(void *ctx,const void *p,size_t n)
{
 (void)ctx;memcpy(cmd+used,p,n);used+=n;cmd[used]=0;
 if(used>1&&!strcmp(cmd+used-2,"\r\n")) {
  if(strstr(cmd,"MIPCFG"))queue("OK\r\n");
  else if(strstr(cmd,"MDNSGIP"))queue("OK\r\n+MDNSGIP: \"localhost\",\"127.0.0.1\"\r\n");
  else if(strstr(cmd,"MIPOPEN")) {
   fd=socket(AF_INET,SOCK_STREAM,0);struct sockaddr_in a={.sin_family=AF_INET,.sin_port=htons(port)};inet_pton(AF_INET,"127.0.0.1",&a.sin_addr);
   assert(!connect(fd,(void*)&a,sizeof a));queue("OK\r\n+MIPOPEN: 0,0\r\n");
  } else if(strstr(cmd,"MIPSEND")) {
   unsigned size;int off=0;assert(sscanf(cmd,"AT+MIPSEND=0,%u,\"%n",&size,&off)==1);unsigned char b[512];assert(size<=sizeof b);
   for(unsigned i=0;i<size;i++)b[i]=(hex(cmd[off+2*i])<<4)|hex(cmd[off+2*i+1]);
   size_t sent=0;while(sent<size){int r=send(fd,b+sent,size-sent,MSG_NOSIGNAL);if(r<1)break;sent+=(size_t)r;}
   char line[80];snprintf(line,sizeof line,"+MIPSEND: 0,%u\r\nOK\r\n",size);queue(line);
  } else if(strstr(cmd,"MIPRD")) {
   unsigned size;assert(sscanf(cmd,"AT+MIPRD=0,%u",&size)==1);assert(size<=512);
   fd_set f;FD_ZERO(&f);FD_SET(fd,&f);struct timeval tv={.tv_sec=0,.tv_usec=100000};int r=select(fd+1,&f,NULL,NULL,&tv);
   unsigned char b[512];int count=r>0?(int)recv(fd,b,size,0):0;
   if(count>0){char line[1200];int off=snprintf(line,sizeof line,"+MIPRD: 0,0,%d,",count);for(int i=0;i<count;i++)off+=sprintf(line+off,"%02X",b[i]);strcpy(line+off,"\r\nOK\r\n");queue(line);}
   else if(r>0)queue("+MIPURC: \"disconn\",0,1\r\n");else queue("OK\r\n");
  } else if(strstr(cmd,"MIPCLOSE")){if(fd>=0)close(fd);fd=-1;queue("+MIPCLOSE: 0\r\nOK\r\n");}
  else assert(0);
  used=0;
 }
 return (int)n;
}
static int rd(void *ctx,void *p,size_t n,unsigned ms){(void)ctx;(void)n;if(pos<len){*(char*)p=rxbuf[pos++];return 1;}struct timespec t={.tv_nsec=(long)ms*1000000};nanosleep(&t,NULL);return 0;}
static int64_t now(void *ctx){(void)ctx;return esp_timer_get_time()/1000;}
esp_err_t ml307_at_acquire(ml307_socket_t **out){assert(!leased);leased=1;ml307_socket_io_t io={.write=wr,.read=rd,.now=now};ml307_socket_init(&sock,&io);*out=&sock;return ESP_OK;}
void ml307_at_release(void){assert(leased);leased=0;released++;if(fd>=0)close(fd);fd=-1;}
int main(int argc,char **argv)
{
 assert(psa_crypto_init()==PSA_SUCCESS);
 assert(argc==3);port=atoi(argv[1]);int expected=atoi(argv[2]);char response[64];int status=0;
 esp_err_t e;
 if(expected==2) {
  ml307_tls_stream_t *stream=NULL;e=ml307_tls_open("https://localhost/test","Bearer test",NULL,&stream,&status);
  assert(e==ESP_OK&&stream);generation++;size_t before=used;
  assert(!ml307_tls_valid(stream));assert(ml307_tls_read(stream,response,sizeof response)<0);assert(used==before);
  ml307_tls_close(stream);
 } else e=ml307_tls_post("https://localhost/test","{}","Bearer test",response,sizeof response,&status);
 fprintf(stderr,"TLS test result e=%d status=%d broken=%d rx=%zu/%zu\n",e,status,sock.broken,pos,len);
 if(expected==2){assert(e==ESP_OK&&status==200);}else if(expected){assert(e==ESP_OK);assert(status==200);assert(!strcmp(response,"OK"));}else assert(e!=ESP_OK);
 assert(!leased&&released==1);
 printf("production mbedTLS/AT/HTTP expected_success=%d error=%d status=%d release=%d PASS\n",expected,e,status,released);
}
