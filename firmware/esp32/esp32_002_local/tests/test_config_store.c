/* Real config_store.c with only the ESP NVS boundary mocked. No hardware writes. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../main/config_store.c"

typedef struct { char ns[20], key[20]; unsigned char data[8192]; size_t size; int type; } item_t;
static item_t disk[48]; static unsigned used;
static char handles[32][20];static unsigned handle_count;
static unsigned char staged[8192];static size_t staged_size;
static int fault, writes;
static item_t *find(const char *ns,const char *key)
{for(unsigned i=0;i<used;i++)if(!strcmp(disk[i].ns,ns)&&!strcmp(disk[i].key,key))return &disk[i];return NULL;}
static void put(const char *ns,const char *key,int type,const void *p,size_t n)
{item_t *v=find(ns,key);if(!v){assert(used<48);v=&disk[used++];strcpy(v->ns,ns);strcpy(v->key,key);}v->type=type;v->size=n;memcpy(v->data,p,n);}
esp_err_t nvs_open_from_partition(const char *partition,const char *ns,int mode,nvs_handle_t *h)
{assert(!strcmp(partition,"gateway_cfg"));bool found=false;for(unsigned i=0;i<used;i++)if(!strcmp(disk[i].ns,ns))found=true;
 if(!found && mode==NVS_READONLY)return ESP_ERR_NVS_NOT_FOUND;
 assert(handle_count<32);*h=++handle_count;strcpy(handles[*h-1],ns);return ESP_OK;}
void nvs_close(nvs_handle_t h){(void)h;handle_count=0;}
static esp_err_t get(nvs_handle_t h,const char *key,int type,void *out,size_t *n)
{item_t *v=find(handles[h-1],key);if(!v)return ESP_ERR_NVS_NOT_FOUND;if(v->type!=type)return ESP_ERR_NVS_TYPE_MISMATCH;
 if(*n<v->size){*n=v->size;return ESP_ERR_NVS_INVALID_LENGTH;}memcpy(out,v->data,v->size);*n=v->size;return ESP_OK;}
esp_err_t nvs_get_blob(nvs_handle_t h,const char *k,void *p,size_t *n){return get(h,k,0,p,n);}
esp_err_t nvs_get_str(nvs_handle_t h,const char *k,char *p,size_t *n){return get(h,k,1,p,n);}
#define MOCK_GET(name,type,tag) esp_err_t nvs_get_##name(nvs_handle_t h,const char *k,type *p){size_t n=sizeof *p;return get(h,k,tag,p,&n);}
MOCK_GET(u8,uint8_t,U8)
MOCK_GET(u16,uint16_t,U16)
MOCK_GET(u32,uint32_t,U32)
MOCK_GET(i32,int32_t,I32)
esp_err_t nvs_set_blob(nvs_handle_t h,const char *k,const void *p,size_t n)
{assert(!strcmp(handles[h-1],"cfg_store")&&!strcmp(k,"state"));writes++;if(fault==1)return ESP_FAIL;memcpy(staged,p,n);staged_size=n;return ESP_OK;}
esp_err_t nvs_commit(nvs_handle_t h)
{(void)h;if(fault==2)return ESP_FAIL;put("cfg_store","state",0,staged,staged_size);if(fault==3)return ESP_FAIL;return ESP_OK;}
static const char token[]="aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
static void reboot(void){memset(&current,0,sizeof current);ready=false;uncertain=false;handle_count=0;fault=0;}
static void fresh(void)
{memset(disk,0,sizeof disk);used=0;writes=0;reboot();uint32_t schema=1;put("config_meta","schema",U32,&schema,4);
 put("wifi_cfg","ssid",STR,"old-ssid",9);put("wifi_cfg","password",STR,"old-password",13);
 put("local_cfg","token",STR,token,sizeof token);put("erp_cfg","base_url",STR,"https://erp.example",20);
 put("erp_cfg","site_id",STR,"site-1",7);put("erp_cfg","token",STR,"BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB",33);
 put("vendor_unknown","secret",STR,"must-survive",13);}
static void text_is(const char *ns,const char *key,const char *expected)
{char out[193];size_t n=sizeof out;assert(config_store_get_str(ns,key,out,&n)==ESP_OK);assert(!strcmp(out,expected));}
static size_t make_patch(uint8_t *out,unsigned id,unsigned type,const void *data,unsigned n)
{memcpy(out,"CFG2",4);out[4]=1;out[5]=id;out[6]=type;out[7]=n&255;out[8]=n>>8;memcpy(out+9,data,n);return 9+n;}
int main(void)
{
 fresh();assert(config_store_init()==ESP_OK);assert(config_store_revision()==1);assert(!config_store_private_lab_enabled());
 uint8_t proto=0;assert(config_store_get_u8("device_cfg","protocol",&proto)==ESP_OK&&proto==1);
 assert(find("vendor_unknown","secret")&&!strcmp((char *)find("vendor_unknown","secret")->data,"must-survive"));
 assert(!strcmp((char *)find("wifi_cfg","password")->data,"old-password"));
 text_is("erp_cfg","token","BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB");reboot();assert(config_store_init()==ESP_OK&&writes==1);
 uint8_t p[512];uint32_t next=0;size_t n=make_patch(p,0,STR,"new-ssid",9);
 assert(config_store_apply_patch("bad",1,p,n,&next)!=ESP_OK&&writes==1);
 assert(config_store_apply_patch(token,2,p,n,&next)!=ESP_OK&&writes==1);
 assert(config_store_apply_patch(token,1,p,n-1,&next)!=ESP_OK&&writes==1);
 p[4]=2;assert(config_store_apply_patch(token,1,p,n,&next)!=ESP_OK&&writes==1);p[4]=1;
 assert(config_store_apply_patch(token,1,p,n,&next)==ESP_OK&&next==2&&writes==2);
 text_is("wifi_cfg","ssid","new-ssid");assert(!strcmp((char *)find("wifi_cfg","ssid")->data,"old-ssid"));
 assert(config_store_apply_patch(token,1,p,n,&next)!=ESP_OK);reboot();assert(config_store_init()==ESP_OK);text_is("wifi_cfg","ssid","new-ssid");
 n=make_patch(p,8,STR,"http://insecure",16);assert(config_store_apply_patch(token,2,p,n,&next)!=ESP_OK);
 uint8_t one=1;n=make_patch(p,3,U8,&one,1);assert(config_store_apply_patch(token,2,p,n,&next)==ESP_OK&&config_store_private_lab_enabled());
 n=make_patch(p,15,U8,&one,1);assert(config_store_apply_patch(token,3,p,n,&next)==ESP_OK&&!config_store_private_lab_enabled());
 puts("PASS migration preserves legacy/unknown credentials; safe protocol/private_lab defaults; CAS/auth/malformed validation; cell HTTP exclusion");
 /* A later invalid field must not partially apply an earlier valid one. */
 fresh();assert(config_store_init()==ESP_OK);n=make_patch(p,0,STR,"must-not-apply",15);p[4]=2;
 p[n++]=3;p[n++]=U8;p[n++]=1;p[n++]=0;p[n++]=2;
 assert(config_store_apply_patch(token,1,p,n,&next)!=ESP_OK&&writes==1);text_is("wifi_cfg","ssid","old-ssid");
 n=make_patch(p,0,STR,"new-ssid",9);size_t first=n;p[4]=2;memcpy(p+n,p+5,first-5);n+=first-5;
 assert(config_store_apply_patch(token,1,p,n,&next)!=ESP_OK&&writes==1); /* duplicate field */
 const char new_token[]="cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
 n=make_patch(p,2,STR,new_token,sizeof new_token);assert(config_store_apply_patch(token,1,p,n,&next)==ESP_OK);
 n=make_patch(p,0,STR,"rotated",8);assert(config_store_apply_patch(token,2,p,n,&next)!=ESP_OK);
 assert(config_store_apply_patch(new_token,2,p,n,&next)==ESP_OK);reboot();assert(config_store_init()==ESP_OK);text_is("wifi_cfg","ssid","rotated");
 puts("PASS multi-field validation is all-or-nothing; duplicate fields rejected; local token rotation invalidates old identity");
 for(int f=1;f<=3;f++) {
   fresh();assert(config_store_init()==ESP_OK);fault=f;n=make_patch(p,0,STR,"after-cut",10);
   assert(config_store_apply_patch(token,1,p,n,&next)!=ESP_OK);assert(config_store_revision()==0);
   char out[33];size_t z=sizeof out;assert(config_store_get_str("wifi_cfg","ssid",out,&z)==ESP_ERR_INVALID_STATE);
   reboot();assert(config_store_init()==ESP_OK);text_is("wifi_cfg","ssid",f==3?"after-cut":"old-ssid");
   assert(config_store_revision()==(f==3?2u:1u));
 }
 puts("PASS write/commit pre-failure and durable-commit-lost-ACK: old OR new complete snapshot only; no false success");
 fresh();assert(config_store_init()==ESP_OK);item_t *s=find("cfg_store","state");s->data[30]^=1;reboot();assert(config_store_init()!=ESP_OK);
 fresh();uint32_t future=99;put("config_meta","schema",U32,&future,4);assert(config_store_init()==ESP_ERR_NOT_SUPPORTED&&writes==0);
 fresh();assert(config_store_init()==ESP_OK);snapshot_t *on_disk=(snapshot_t *)find("cfg_store","state")->data;on_disk->schema=99;on_disk->crc=crc32(on_disk,offsetof(snapshot_t,crc));reboot();assert(config_store_init()!=ESP_OK);
 puts("PASS corrupt/future schema fail closed, no legacy fallback or destructive erase");
 return 0;
}
