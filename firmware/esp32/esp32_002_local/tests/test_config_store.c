/* Real config_store.c with only the ESP NVS boundary mocked. No hardware writes. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned lock_entries,lock_depth;
static void test_lock(void){assert(!lock_depth);lock_depth++;lock_entries++;}
static void test_unlock(void){assert(lock_depth==1);lock_depth--;}
#define LOCK() test_lock()
#define UNLOCK() test_unlock()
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
{assert(!strcmp(partition,"gateway_cfg"));if(fault==4)return ESP_FAIL;bool found=false;for(unsigned i=0;i<used;i++)if(!strcmp(disk[i].ns,ns))found=true;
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
static void reboot(void){memset(&current,0,sizeof current);ready=false;uncertain=false;setup_lease=false;handle_count=0;fault=0;}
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
static void remove_item(const char *ns,const char *key)
{
 item_t *v=find(ns,key);if(!v)return;
 unsigned i=(unsigned)(v-disk);memmove(&disk[i],&disk[i+1],(--used-i)*sizeof disk[0]);
}
static void fresh_identity(void)
{
 fresh();put("device_cfg","device_id",STR,"device-001",11);
 put("device_cfg","model",STR,"esp32s3",8);put("device_cfg","hw_rev",STR,"rev_A",6);
}
static config_setup_candidate_t candidate(void)
{
 config_setup_candidate_t c={.ssid="setup-ssid",.password="setup-password",
   .origin="https://setup.example",.site="site-2",.access_key="0123456789abcdefghijklmnopqrstuv"};
 return c;
}
static void assert_snapshot_error(void)
{
 config_setup_snapshot_t s;memset(&s,0xa5,sizeof s);config_setup_snapshot_t before=s;
 assert(config_store_setup_snapshot(&s)!=ESP_OK);assert(!memcmp(&s,&before,sizeof s));
}
static void setup_tests(void)
{
 /* NVS layout/field count remain schema2: only validation limits expand. */
 assert(VALUE_MAX==193 && COUNT==20 && sizeof(value_t)==198 && sizeof(snapshot_t)==3976);
 config_setup_snapshot_t s;config_setup_candidate_t c=candidate();uint32_t next=0;
 assert(config_store_setup_snapshot(NULL)==ESP_ERR_INVALID_ARG);
 assert(config_store_setup_validate(NULL)==ESP_ERR_INVALID_ARG);
 assert(config_store_setup_commit(1,NULL,&next)==ESP_ERR_INVALID_ARG);
 fresh_identity();assert_snapshot_error();assert(config_store_init()==ESP_OK);
 unsigned prior_locks=lock_entries;
 assert(config_store_setup_snapshot(&s)==ESP_OK && s.wifi_state==CONFIG_WIFI_CONFIGURED && s.identity_ready && s.protocol==1);
 assert(lock_entries==prior_locks+1 && !lock_depth); /* coherent single lock */
 assert(!strcmp(s.device_id,"device-001")&&!strcmp(s.model,"esp32s3")&&!strcmp(s.hw_rev,"rev_A"));
 assert(!strcmp(s.values.ssid,"old-ssid")&&!strcmp(s.values.access_key,"BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB"));
 assert(config_store_setup_validate(&c)==ESP_OK);
 assert(config_store_setup_begin(1)==ESP_OK);
 snapshot_t before=current;int old_writes=writes;next=0xabcdef;
 assert(config_store_setup_commit(2,&c,&next)==ESP_ERR_INVALID_STATE && writes==old_writes);
 assert(!memcmp(&before,&current,sizeof before) && next==0xabcdef);
 /* Every visible ASCII byte incl quotes, slash, backslash and punctuation. */
 for(unsigned i=0;i<192;i++){c.access_key[i]=(char)(0x21+i%94);}c.access_key[192]=0;
 assert(config_store_setup_validate(&c)==ESP_OK);
 assert(config_store_setup_commit(1,&c,&next)==ESP_OK && next==2 && writes==old_writes+1);
 for(unsigned i=0;i<COUNT;i++)if(i!=0&&i!=1&&i!=8&&i!=9&&i!=10)
   assert(!memcmp(&before.values[i],&current.values[i],sizeof(value_t)));
 assert(config_store_setup_snapshot(&s)==ESP_OK && s.revision==2 && strlen(s.values.access_key)==192);
 assert(!strcmp(s.values.access_key,c.access_key));
 reboot();assert(config_store_init()==ESP_OK);assert(config_store_setup_snapshot(&s)==ESP_OK && s.revision==2 && s.identity_ready);
 assert(!strcmp(s.values.access_key,c.access_key));
 /* 193 bytes cannot fit a terminator: reject, never truncate; patch also rejects. */
 memset(c.access_key,'X',sizeof c.access_key);assert(config_store_setup_validate(&c)==ESP_ERR_INVALID_ARG);
 assert(config_store_setup_begin(2)==ESP_OK);
 before=current;old_writes=writes;assert(config_store_setup_commit(2,&c,&next)==ESP_ERR_INVALID_ARG);
 assert(!memcmp(&before,&current,sizeof before)&&writes==old_writes);
 config_store_setup_end(); /* Permit UART parser test after invalid candidate. */
 uint8_t p[512];char over[194];memset(over,'X',193);over[193]=0;
 size_t n=make_patch(p,10,STR,over,sizeof over);assert(config_store_apply_patch(token,2,p,n,&next)!=ESP_OK);
 c=candidate();memset(c.access_key,'X',31);c.access_key[31]=0;assert(config_store_setup_validate(&c)!=ESP_OK);
 const unsigned invalid[]={0x20,0x7f,0x80,0xff};
 for(unsigned i=0;i<sizeof invalid/sizeof invalid[0];i++){c=candidate();c.access_key[0]=(char)invalid[i];assert(config_store_setup_validate(&c)!=ESP_OK);}
 const char *bad_origins[]={"http://a.example","https://127.0.0.1","https://[::1]","https://host:443","https://host/",
   "https://user@host","https://host?x","https://host#x","https://a..b","https://-host","https://host-","https://host.","https://.","https://"};
 for(unsigned i=0;i<sizeof bad_origins/sizeof bad_origins[0];i++){c=candidate();strcpy(c.origin,bad_origins[i]);assert(config_store_setup_validate(&c)!=ESP_OK);}
 c=candidate();memcpy(c.origin,"https://",8);memset(c.origin+8,'a',63);c.origin[71]='.';memset(c.origin+72,'b',55);c.origin[127]=0;
 assert(config_store_setup_validate(&c)==ESP_OK);memset(c.origin,'a',sizeof c.origin);assert(config_store_setup_validate(&c)!=ESP_OK);
 c=candidate();memset(c.site,'s',32);c.site[32]=0;assert(config_store_setup_validate(&c)==ESP_OK);
 memset(c.site,'s',sizeof c.site);assert(config_store_setup_validate(&c)!=ESP_OK);
 puts("PASS setup 192-byte visible ASCII token durable, 193/31/control/nonASCII rejected without truncation; strict DNS origin127/site32; CAS preserves entire old config; identity unchanged");
 /* Expanded token limit works through legacy migration and UART CFG2 as well. */
 fresh_identity();c=candidate();for(unsigned i=0;i<192;i++){c.access_key[i]=(char)(0x21+i%94);}c.access_key[192]=0;
 put("erp_cfg","token",STR,c.access_key,sizeof c.access_key);assert(config_store_init()==ESP_OK);
 assert(config_store_setup_snapshot(&s)==ESP_OK&&!strcmp(s.values.access_key,c.access_key));
 c.access_key[0]='~';n=make_patch(p,10,STR,c.access_key,sizeof c.access_key);
 assert(config_store_apply_patch(token,1,p,n,&next)==ESP_OK && next==2);
 reboot();assert(config_store_init()==ESP_OK);assert(config_store_setup_snapshot(&s)==ESP_OK&&!strcmp(s.values.access_key,c.access_key));
 /* Both absent is ABSENT; exactly one is PARTIAL, never first-setup. */
 for(int state=0;state<3;state++) {
   fresh_identity();if(state!=2)remove_item("wifi_cfg","ssid");if(state!=1)remove_item("wifi_cfg","password");
   assert(config_store_init()==ESP_OK);assert(config_store_setup_snapshot(&s)==ESP_OK);
   assert(s.wifi_state==(state==0?CONFIG_WIFI_ABSENT:CONFIG_WIFI_PARTIAL));
   c=candidate();assert(config_store_setup_begin(1)==ESP_OK);assert(config_store_setup_commit(1,&c,&next)==ESP_OK);
 }
 /* No maintenance token needed by this physically authorized INTERNAL API. */
 fresh_identity();remove_item("local_cfg","token");assert(config_store_init()==ESP_OK);c=candidate();
 assert(config_store_setup_begin(1)==ESP_OK);
 assert(config_store_setup_commit(1,&c,&next)==ESP_OK);
 for(unsigned missing=11;missing<=14;missing++) {
   fresh_identity();remove_item(fields[missing].ns,fields[missing].key);
   if(missing==14){uint8_t zero=0;put("device_cfg","protocol",U8,&zero,1);}
   assert(config_store_init()==ESP_OK);assert(config_store_setup_snapshot(&s)==ESP_OK&&!s.identity_ready);
   assert(config_store_setup_begin(1)==ESP_OK);
   old_writes=writes;before=current;assert(config_store_setup_commit(1,&c,&next)==ESP_ERR_INVALID_STATE);
   assert(!memcmp(&before,&current,sizeof before)&&writes==old_writes);
 }
 fresh_identity();put("device_cfg","device_id",STR,"bad/id",7);assert(config_store_init()!=ESP_OK);assert_snapshot_error();
 puts("PASS credential absent vs either partial; missing/invalid identity or protocol0 fail closed; trusted API does not expose/require maintenance token");
 for(int f=1;f<=3;f++) {
   fresh_identity();assert(config_store_init()==ESP_OK);assert(config_store_setup_begin(1)==ESP_OK);fault=f;c=candidate();next=0xabcdef;
   assert(config_store_setup_commit(1,&c,&next)!=ESP_OK && next==0xabcdef);
   assert(config_store_revision()==0);assert_snapshot_error();assert(config_store_init()==ESP_ERR_INVALID_STATE);
   assert(config_store_setup_commit(1,&c,&next)==ESP_ERR_INVALID_STATE);
   fault=0;assert_snapshot_error(); /* clearing transient fault does not reopen */
   reboot();assert(config_store_init()==ESP_OK);assert(config_store_setup_snapshot(&s)==ESP_OK);
   assert(s.revision==(f==3?2u:1u));assert(!strcmp(s.values.ssid,f==3?"setup-ssid":"old-ssid"));
   assert(!strcmp(s.device_id,"device-001")&&s.identity_ready);
 }
 fresh_identity();assert(config_store_init()==ESP_OK);find("cfg_store","state")->data[30]^=1;reboot();assert(config_store_init()!=ESP_OK);assert_snapshot_error();
 fresh_identity();uint32_t future=99;put("config_meta","schema",U32,&future,4);assert(config_store_init()!=ESP_OK);assert_snapshot_error();
 fresh_identity();assert(config_store_init()==ESP_OK);snapshot_t *raw=(snapshot_t *)find("cfg_store","state")->data;
 raw->schema=99;raw->crc=crc32(raw,offsetof(snapshot_t,crc));reboot();assert(config_store_init()!=ESP_OK);assert_snapshot_error();
 fresh_identity();put("wifi_cfg","password",U8,"x",1);assert(config_store_init()!=ESP_OK);assert_snapshot_error();
 fresh_identity();fault=4;assert(config_store_init()==ESP_FAIL && writes==0);assert_snapshot_error();
 for(int f=1;f<=3;f++) {
   fresh_identity();fault=f;assert(config_store_init()!=ESP_OK);assert_snapshot_error();
   fault=0;assert(config_store_init()==ESP_ERR_INVALID_STATE);assert_snapshot_error();
   reboot();assert(config_store_init()==ESP_OK);assert(config_store_setup_snapshot(&s)==ESP_OK && s.identity_ready);
 }
 puts("PASS single-lock setup snapshot; setup/init write/commit/lostACK uncertain until reboot, recovered old/new atomic config; CRC/future/type/open errors never masquerade as ABSENT");
}
static void setup_lease_tests(void)
{
 config_setup_candidate_t c=candidate();config_setup_snapshot_t s;
 uint8_t p[512];size_t n=make_patch(p,0,STR,"console-ssid",13);uint32_t next=0xabcdef;
 fresh_identity();assert(config_store_setup_begin(1)==ESP_ERR_INVALID_STATE);
 config_store_setup_end();config_store_setup_end();assert(!setup_lease && !lock_depth);
 setup_lease=true; /* Init clears process-only state; never loaded from NVS. */
 assert(config_store_init()==ESP_OK && !setup_lease);
 int old_writes=writes;snapshot_t before=current;
 assert(config_store_setup_commit(1,&c,&next)==ESP_ERR_INVALID_STATE);
 assert(!memcmp(&before,&current,sizeof before) && writes==old_writes && next==0xabcdef);
 const uint32_t wrong[]={0,2,UINT32_MAX};
 for(unsigned i=0;i<sizeof wrong/sizeof wrong[0];i++) {
   assert(config_store_setup_begin(wrong[i])==ESP_ERR_INVALID_STATE && !setup_lease);
   assert(writes==old_writes && !memcmp(&before,&current,sizeof before));
 }
 unsigned prior=lock_entries;
 assert(config_store_setup_begin(1)==ESP_OK && setup_lease);
 assert(lock_entries==prior+1 && !lock_depth);
 assert(config_store_setup_begin(1)==ESP_ERR_INVALID_STATE && setup_lease);
 assert(config_store_setup_begin(0)==ESP_ERR_INVALID_STATE && setup_lease);
 assert(config_store_init()==ESP_ERR_INVALID_STATE && setup_lease);
 assert(config_store_setup_snapshot(&s)==ESP_OK && s.revision==1);
 /* Interleave a console mutation between the two legacy restore reads: rejected
  * under the same lock as lease/CAS, so no mixed SSID/password configuration. */
 text_is("wifi_cfg","ssid","old-ssid");
 assert(config_store_apply_patch(token,1,p,n,&next)==ESP_ERR_INVALID_STATE);
 text_is("wifi_cfg","password","old-password");
 assert(writes==old_writes && next==0xabcdef && !memcmp(&before,&current,sizeof before));
 assert(config_store_setup_commit(1,&c,&next)==ESP_OK && next==2 && setup_lease);
 assert(config_store_setup_snapshot(&s)==ESP_OK && s.revision==2 && !strcmp(s.values.ssid,"setup-ssid"));
 assert(config_store_apply_patch(token,2,p,n,&next)==ESP_ERR_INVALID_STATE && writes==old_writes+1);
 assert(config_store_setup_begin(2)==ESP_ERR_INVALID_STATE && setup_lease);
 prior=lock_entries;config_store_setup_end();assert(lock_entries==prior+1 && !setup_lease && !lock_depth);
 config_store_setup_end();assert(!setup_lease);
 assert(config_store_apply_patch(token,2,p,n,&next)==ESP_OK && next==3);
 text_is("wifi_cfg","ssid","console-ssid");
 /* Opposite ordering: UART won the lock first. Startup revision must not be
  * silently rebased to the newer config (already-running consumers still use A). */
 fresh_identity();assert(config_store_init()==ESP_OK);assert(config_store_apply_patch(token,1,p,n,&next)==ESP_OK);
 before=current;old_writes=writes;
 assert(config_store_setup_begin(1)==ESP_ERR_INVALID_STATE && !setup_lease);
 assert(config_store_setup_commit(2,&c,&next)==ESP_ERR_INVALID_STATE);
 assert(writes==old_writes && !memcmp(&before,&current,sizeof before));
 puts("PASS lease: setup requires begin; zero/future/double/stale begin never writes or clears owner lease; console CAS excluded across restore reads and success; snapshot readable; idempotent end restores ordinary CAS");
 for(int f=1;f<=3;f++) {
   fresh_identity();assert(config_store_init()==ESP_OK);assert(config_store_setup_begin(1)==ESP_OK);
   fault=f;next=0xabcdef;assert(config_store_setup_commit(1,&c,&next)!=ESP_OK && next==0xabcdef && setup_lease);
   assert(config_store_init()==ESP_ERR_INVALID_STATE && setup_lease);
   config_store_setup_end();config_store_setup_end();fault=0;
   assert(!setup_lease && uncertain && ready);assert_snapshot_error();
   old_writes=writes;
   assert(config_store_setup_begin(1)==ESP_ERR_INVALID_STATE);
   assert(config_store_apply_patch(token,1,p,n,&next)==ESP_ERR_INVALID_STATE);
   assert(config_store_setup_commit(1,&c,&next)==ESP_ERR_INVALID_STATE && writes==old_writes);
   reboot();assert(config_store_init()==ESP_OK && !setup_lease);
   uint32_t revision=config_store_revision();assert(revision==(f==3?2u:1u));
   assert(config_store_apply_patch(token,revision,p,n,&next)==ESP_OK);
 }
 fresh_identity();assert(config_store_init()==ESP_OK);find("cfg_store","state")->data[30]^=1;reboot();
 old_writes=writes;assert(config_store_init()!=ESP_OK);assert(config_store_setup_begin(1)==ESP_ERR_INVALID_STATE && !setup_lease && writes==old_writes);
 fresh_identity();uint32_t future=99;put("config_meta","schema",U32,&future,4);
 assert(config_store_init()!=ESP_OK);assert(config_store_setup_begin(1)==ESP_ERR_INVALID_STATE && !setup_lease && writes==0);
 fresh_identity();assert(config_store_init()==ESP_OK);snapshot_t *raw=(snapshot_t *)find("cfg_store","state")->data;
 raw->schema=99;raw->crc=crc32(raw,offsetof(snapshot_t,crc));reboot();old_writes=writes;
 assert(config_store_init()!=ESP_OK);assert(config_store_setup_begin(1)==ESP_ERR_INVALID_STATE && !setup_lease && writes==old_writes);
 puts("PASS lease: success/uncertain do not release; end cannot undo uncertain; reboot clears lease; CRC/future schema cannot acquire lease");
}
/* Invalid persisted values belong at the actual Config Store authority, not in
 * mocks claiming to return a validated identity/origin/site/token. */
static void authority_tests(void)
{
 const struct {unsigned id;const char *bad;} cases[]={
  {2,"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"},
  {2,"gggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggg"},
  {2,"abc"},{2,"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"},
  {8,"http://erp.example"},{8,"https://127.0.0.1"},{8,"https://[::1]"},
  {8,"https://erp.example:443"},{8,"https://erp.example/"},
  {8,"https://erp.example?x"},{8,"https://u@erp.example"},
  {9,""},{9,"bad_site"},{9,"bad/site"},
  {10,"short"},{10,"0123456789012345678901234567890 "},
  {10,"0123456789012345678901234567890\177"},
  {11,""},{11,"bad/id"},{12,"bad model"},{13,"bad:revision"}
 };
 const char lowerhex[]="0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
 fresh_identity();put("local_cfg","token",STR,lowerhex,sizeof lowerhex);assert(config_store_init()==ESP_OK);
 text_is("local_cfg","token",lowerhex);
 uint8_t p[512];uint32_t next;
 for(unsigned i=0;i<sizeof cases/sizeof *cases;i++) {
  unsigned id=cases[i].id;const char *bad=cases[i].bad;size_t size=strlen(bad)+1;
  fresh_identity();put(fields[id].ns,fields[id].key,STR,bad,size);
  assert(config_store_init()==ESP_ERR_INVALID_ARG && writes==0);assert_snapshot_error();
  fresh_identity();assert(config_store_init()==ESP_OK);snapshot_t before=current;int prior=writes;
  size_t n=make_patch(p,id,STR,bad,size);next=0xabcdef;
  assert(config_store_apply_patch(token,1,p,n,&next)==ESP_ERR_INVALID_ARG);
  assert(writes==prior && next==0xabcdef && !memcmp(&before,&current,sizeof before));
  /* A CRC-correct but invalid stored snapshot cannot become ready, either. */
  snapshot_t raw=current;value_t *v=&raw.values[id];memset(v,0,sizeof *v);
  v->present=1;v->size=size;memcpy(v->data,bad,size);raw.crc=crc32(&raw,offsetof(snapshot_t,crc));
  put("cfg_store","state",0,&raw,sizeof raw);reboot();
  assert(config_store_init()==ESP_ERR_INVALID_STATE);assert_snapshot_error();
 }
 /* Generic string bounds/termination and protocol range are also authoritative. */
 for(unsigned id=11;id<=13;id++) {
  fresh_identity();assert(config_store_init()==ESP_OK);snapshot_t s=current;
  value_t *v=&s.values[id];v->data[v->size-1]='x';assert(!valid(&s));
  s=current;v=&s.values[id];v->data[1]=0;assert(!valid(&s));
  s=current;v=&s.values[id];v->size=fields[id].limit+2;assert(!valid(&s));
 }
 fresh_identity();uint8_t invalid_protocol=2;put("device_cfg","protocol",U8,&invalid_protocol,1);
 assert(config_store_init()==ESP_ERR_INVALID_ARG);assert_snapshot_error();
 /* A maximum revision is a valid loaded snapshot, but cannot commit/wrap. */
 fresh_identity();assert(config_store_init()==ESP_OK);snapshot_t raw=current;
 raw.revision=UINT32_MAX;raw.crc=crc32(&raw,offsetof(snapshot_t,crc));
 put("cfg_store","state",0,&raw,sizeof raw);reboot();assert(config_store_init()==ESP_OK);
 assert(config_store_setup_begin(UINT32_MAX)==ESP_OK);snapshot_t before=current;int prior=writes;
 config_setup_candidate_t c=candidate();next=0xabcdef;
 assert(config_store_setup_commit(UINT32_MAX,&c,&next)==ESP_ERR_INVALID_STATE);
 assert(writes==prior && next==0xabcdef && !memcmp(&before,&current,sizeof before));
 /* Commit still validates without trusting that the caller ran preflight. */
 fresh_identity();assert(config_store_init()==ESP_OK);assert(config_store_setup_begin(1)==ESP_OK);
 c=candidate();strcpy(c.origin,"http://invalid");prior=writes;before=current;
 assert(config_store_setup_commit(1,&c,&next)==ESP_ERR_INVALID_ARG);
 assert(writes==prior && !memcmp(&before,&current,sizeof before));
 puts("PASS authority: maintenance lowercase hex only; invalid identity/origin/site/token rejected on legacy load, CFG2 commit and CRC-correct snapshot load; identity bounds/termination/protocol; UINT32_MAX no-wrap and final setup validation");
}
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
 setup_tests();
 setup_lease_tests();
 authority_tests();
 return 0;
}
