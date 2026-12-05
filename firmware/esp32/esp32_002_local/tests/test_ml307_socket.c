#include "ml307_socket.h"
#include "ml307_at.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct {char rx[8192],cmd[2048];size_t pos,len,used;long long now;int mode,reads;bool valid;} fake_t;
static void queue(fake_t *f,const char *s){assert(f->len+strlen(s)<sizeof f->rx);strcpy(f->rx+f->len,s);f->len+=strlen(s);}
static int tx(void *ctx,const void *data,size_t size)
{
 fake_t *f=ctx;memcpy(f->cmd+f->used,data,size);f->used+=size;f->cmd[f->used]=0;
 if(f->used>=2 && !strcmp(f->cmd+f->used-2,"\r\n")){
  if(strstr(f->cmd,"MNTP"))queue(f,f->mode==8?"OK\r\n+MNTP: 1\r\n":"+MNTP: 0,\"26/12/03,12:00:00+32\"\r\nOK\r\n");
  else if(strstr(f->cmd,"MDNSGIP"))queue(f,"+CEREG: 1\r\n+MDNSGIP: \"example.com\",\"127.0.0.1\"\r\nOK\r\n");
  else if(strstr(f->cmd,"MIPOPEN"))queue(f,f->mode==1?"OK\r\n+MIPOPEN: 0,4\r\n":"+MIPOPEN: 0,0\r\nOK\r\n");
  else if(strstr(f->cmd,"MIPCLOSE"))queue(f,"OK\r\n+MIPCLOSE: 0\r\n");
  else if(strstr(f->cmd,"MIPSEND")) {assert(strstr(f->cmd,"0,4,\"000D0AFF\""));queue(f,"+MIPURC: \"rtcp\",0,4,4\r\n+MIPSEND: 0,4\r\nOK\r\n");}
  else if(strstr(f->cmd,"MIPRD")) {
   if(f->mode==2)queue(f,"+MIPRD: 0,0,900,00\r\nOK\r\n");
   else if(f->mode==3)queue(f,"+MIPRD: 0,0,4,000D0AXX\r\nOK\r\n");
   else if(f->mode==4)queue(f,"+MIPURC: \"disconn\",0,3\r\nOK\r\n");
   else if(f->mode==5) {for(int i=0;i<1300;i++)queue(f,"A");queue(f,"\r\n");}
   else if(f->mode==6)queue(f,"+MIPRD: 0,0,4,000D");
   else if(f->mode==7)queue(f,"OK\r\n");
   else if(f->mode==9)queue(f,"+MIPURC: \"disconn\",0,1\r\n+MIPRD: 0,0,4,000D0AFF\r\nOK\r\n");
   else queue(f,"+MIPRD: 0,0,4,000D0AFF\r\nOK\r\n");
  } else queue(f,"OK\r\n");
  f->used=0;
 }
 return (int)size;
}
static int rx(void *ctx,void *data,size_t n,unsigned ms){fake_t*f=ctx;(void)n;f->reads++;if(f->pos<f->len){*(char*)data=f->rx[f->pos++];f->now++;return 1;}f->now+=ms;return 0;}
static int64_t now(void *ctx){return ((fake_t*)ctx)->now;}
static bool valid(void *ctx){return ((fake_t*)ctx)->valid;}
static void setup(fake_t*f,ml307_socket_t*s,int mode){memset(f,0,sizeof*f);f->valid=true;f->mode=mode;ml307_socket_io_t io={.ctx=f,.write=tx,.read=rx,.now=now,.valid=valid};ml307_socket_init(s,&io);}
int main(void)
{
 fake_t f;ml307_socket_t s;unsigned char p[4]={0,13,10,255},out[4];
 assert(ml307_at_validate_apn("")==ESP_OK);
 assert(ml307_at_validate_apn("private.apn")==ESP_ERR_NOT_SUPPORTED);
 assert(ml307_at_validate_apn("cmnet")==ESP_ERR_NOT_SUPPORTED);
 assert(ml307_at_validate_apn(NULL)==ESP_ERR_INVALID_ARG);
 setup(&f,&s,0);assert(!ml307_socket_open(&s,"example.com",443));assert(ml307_socket_write(&s,p,4)==4);assert(ml307_socket_read(&s,out,4)==4);assert(!memcmp(out,p,4));assert(!ml307_socket_close(&s));assert(!ml307_socket_open(&s,"example.com",443));
 for(int mode=1;mode<=7;mode++){setup(&f,&s,mode);int e=ml307_socket_open(&s,"example.com",443);if(mode==1)assert(e<0);else{assert(!e);assert(ml307_socket_read(&s,out,4)<0);}assert(s.broken);}
 setup(&f,&s,0);assert(ml307_socket_open(&s,"a\"\r\nAT",443)<0);assert(!f.len);
 setup(&f,&s,0);assert(!ml307_socket_open(&s,"example.com",443));f.valid=false;assert(ml307_socket_write(&s,p,4)<0);
 setup(&f,&s,0);assert(!ml307_socket_sync_clock(&s));setup(&f,&s,8);assert(ml307_socket_sync_clock(&s)<0&&s.broken);
 setup(&f,&s,9);assert(!ml307_socket_open(&s,"example.com",443));assert(ml307_socket_read(&s,out,4)==4&&s.peer_closed);assert(!ml307_socket_close(&s));
 int64_t utc=0;assert(ml307_at_parse_clock("+CCLK: \"26/12/03,12:00:00+32\"",&utc));assert(utc==1796299200LL);
 assert(ml307_at_parse_clock("+CCLK: \"26/12/03,12:00:00-04\"",&utc));assert(utc==1796299200LL);
 assert(ml307_at_parse_clock("+CCLK: \"28/02/29,12:00:00-04\"",&utc));
 const char *bad[]={"+CCLK: \"26/02/29,12:00:00+32\"","+CCLK: \"00/01/01,00:00:00+00\"","+CCLK: \"26/12/03,24:00:00+00\"","+CCLK: \"26/12/03,12:00:00\"","+CCLK: \"38/01/01,00:00:00+00\"","+CCLK: \"26/12/03,12:00:00+99\""};
 for(unsigned i=0;i<sizeof bad/sizeof bad[0];i++)assert(!ml307_at_parse_clock(bad[i],&utc));
 puts("ML307 production C transcript: byte fragmentation, HEX binary, async ordering, close/reopen, errors, overflow, truncation, empty timeout, cancellation, CCLK PASS");
}
