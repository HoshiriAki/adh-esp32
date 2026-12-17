#include "ml307_socket.h"
#include "ml307_at.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct {char rx[8192],cmd[2048];size_t pos,len,used;long long now;int mode,reads;bool valid;ml307_status_t reg;} fake_t;
static void queue(fake_t *f,const char *s){assert(f->len+strlen(s)<sizeof f->rx);strcpy(f->rx+f->len,s);f->len+=strlen(s);}
static int tx(void *ctx,const void *data,size_t size)
{
 fake_t *f=ctx;memcpy(f->cmd+f->used,data,size);f->used+=size;f->cmd[f->used]=0;
 if(f->used>=2 && !strcmp(f->cmd+f->used-2,"\r\n")){
  if(strstr(f->cmd,"AT+COPS=0")){
   if(f->mode==16){queue(f,"+CEREG: 2\r\n"); f->now+=1001;queue(f,"+CEREG: 1\r\nOK\r\n");}
   else if(f->mode==17)queue(f,"+CEREG: 3\r\n+CME ERROR: 30\r\n");
   else if(f->mode==18){for(int i=0;i<2041;i++)queue(f,"X");queue(f,"\r\nERROR\r\n");}
   else if(f->mode==19)queue(f,"O");
  }
  else if(strstr(f->cmd,"AT+COPS?"))queue(f,f->mode==15?"+COPS: 0,0,\"private_id_1234567890\",7\r\nOK\r\n":"+COPS: 0,2,\"46001\",7\r\nOK\r\n");
  else if(strstr(f->cmd,"AT+CEER")){
   if(f->mode==12){queue(f,"+CEER: ");for(int i=0;i<2041;i++)queue(f,"X");queue(f,"\r\nOK\r\n");}
   else if(f->mode==13)queue(f,"+CME ERROR: 4\r\n");
   else if(f->mode==14)queue(f,"+CEER: 123456789012345678901");
   else if(f->mode==15)queue(f,"+CEER: subscriber-id-123456789012 unknown\r\nOK\r\n");
   else queue(f,"+CEER: PLMN not allowed\r\nOK\r\n");
  } else if(strstr(f->cmd,"AT+CESQ"))queue(f,"+CESQ: 99,99,255,255,17,61\r\nOK\r\n");
  else if(strstr(f->cmd,"CFUN?"))queue(f,f->mode==11?"+CFUN: 1x\r\nOK\r\n":"+CFUN: 4\r\nOK\r\n");
  else if(strstr(f->cmd,"MREBOOT"))queue(f,f->mode==10?"OK\r\n":"REBOOTING\r\n");
  else if(strstr(f->cmd,"MNTP"))queue(f,f->mode==8?"OK\r\n+MNTP: 1\r\n":"+MNTP: 0,\"26/12/03,12:00:00+32\"\r\nOK\r\n");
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
static void reg_line(void *ctx,const char *line){ml307_at_parse_line(&((fake_t*)ctx)->reg,line);}
static void setup(fake_t*f,ml307_socket_t*s,int mode){memset(f,0,sizeof*f);f->valid=true;f->mode=mode;ml307_socket_io_t io={.ctx=f,.write=tx,.read=rx,.now=now,.valid=valid,.line=reg_line};ml307_socket_init(s,&io);}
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
 setup(&f,&s,0);assert(!ml307_socket_reboot(&s)&&s.broken);
 setup(&f,&s,10);assert(ml307_socket_reboot(&s)<0&&s.broken);
 setup(&f,&s,0);s.connected=true;assert(ml307_socket_reboot(&s)<0&&!f.len);
 setup(&f,&s,0);assert(ml307_socket_functionality(&s)==4);
 setup(&f,&s,11);assert(ml307_socket_functionality(&s)<0);
 ml307_status_t st={0};
 ml307_at_parse_line(&st,"+CEREG: 0,0");ml307_at_parse_line(&st,"+CGATT: 0");
 assert(st.registration_idle&&st.attachment_reported&&!st.registered&&!st.attached);
 ml307_at_parse_line(&st,"+CEREG: 0,2");assert(!st.registration_idle);
 ml307_at_parse_line(&st,"+CEREG: 0,3");assert(!st.registration_idle);
 ml307_at_parse_line(&st,"+CEREG: 3,2");assert(st.reg_status_plus_one==3);
 ml307_at_parse_line(&st,"+CEREG: 3");assert(st.reg_status_plus_one==4);
 ml307_at_parse_line(&st,"+CEREG: 2,1,\"ABCD\",\"ABCDEF01\",7");assert(st.registered);
 ml307_at_parse_line(&st,"+CEREG: 0,,,7");assert(st.registration_idle);
 ml307_at_parse_line(&st,"+CEREG: 5,\"ABCD\",\"ABCDEF01\",7");assert(st.registered);
 ml307_at_parse_line(&st,"+CEREG: 1,11");assert(st.reg_status_plus_one==6);
 int cme=-1;
 setup(&f,&s,16);assert(ml307_socket_enable_reg_urc(&s,&cme)==0);
 assert(ml307_socket_select_auto(&s,&cme)==0 && cme==-1 && f.reg.registered);
 setup(&f,&s,17);assert(ml307_socket_select_auto(&s,&cme)==1 && cme==30 && f.reg.reg_status_plus_one==4 && !s.broken);
 setup(&f,&s,18);assert(ml307_socket_select_auto(&s,&cme)==1 && cme==-1 && !s.broken);
 setup(&f,&s,19);assert(ml307_socket_select_auto(&s,&cme)<0 && cme==-1 && s.broken && f.now>=180000);
 setup(&f,&s,0);s.connected=true;assert(ml307_socket_select_auto(&s,&cme)<0 && !f.len);
 ml307_diag_t diag;
 setup(&f,&s,0);ml307_socket_read_reject(&s,&diag);assert(!strcmp(diag.cause,"not_allowed"));
 setup(&f,&s,13);ml307_socket_read_reject(&s,&diag);assert(!strcmp(diag.cause,"unavailable")&&!s.broken);
 setup(&f,&s,15);ml307_socket_read_reject(&s,&diag);assert(!strcmp(diag.cause,"unclassified"));
 setup(&f,&s,0);ml307_socket_diagnose(&s,&diag);
 assert(!s.broken&&diag.cfun==4&&diag.selection==0&&diag.rat==7&&!strcmp(diag.carrier,"46001"));
 assert(!strcmp(diag.cause,"not_allowed")&&diag.rsrq==17&&diag.rsrp==61);
 setup(&f,&s,12);ml307_socket_diagnose(&s,&diag);assert(!s.broken&&!strcmp(diag.cause,"long_report")&&diag.rsrp==61);
 setup(&f,&s,13);ml307_socket_diagnose(&s,&diag);assert(!s.broken&&!strcmp(diag.cause,"unavailable")&&diag.cfun==4);
 setup(&f,&s,14);ml307_socket_diagnose(&s,&diag);assert(s.broken&&diag.cfun==-1&&!strcmp(diag.cause,"unavailable"));
 setup(&f,&s,15);ml307_socket_diagnose(&s,&diag);assert(!s.broken&&!strcmp(diag.cause,"unclassified")&&!strcmp(diag.carrier,"unknown"));
 setup(&f,&s,0);s.connected=true;ml307_socket_diagnose(&s,&diag);assert(!f.len&&diag.cfun==-1);
 int64_t utc=0;assert(ml307_at_parse_clock("+CCLK: \"26/12/03,12:00:00+32\"",&utc));assert(utc==1796299200LL);
 assert(ml307_at_parse_clock("+CCLK: \"26/12/03,12:00:00-04\"",&utc));assert(utc==1796299200LL);
 assert(ml307_at_parse_clock("+CCLK: \"28/02/29,12:00:00-04\"",&utc));
 const char *bad[]={"+CCLK: \"26/02/29,12:00:00+32\"","+CCLK: \"00/01/01,00:00:00+00\"","+CCLK: \"26/12/03,24:00:00+00\"","+CCLK: \"26/12/03,12:00:00\"","+CCLK: \"38/01/01,00:00:00+00\"","+CCLK: \"26/12/03,12:00:00+99\""};
 for(unsigned i=0;i<sizeof bad/sizeof bad[0];i++)assert(!ml307_at_parse_clock(bad[i],&utc));
 puts("ML307 production C transcript: byte fragmentation, HEX binary, async ordering, close/reopen, errors, overflow, truncation, empty timeout, cancellation, CCLK PASS");
}
