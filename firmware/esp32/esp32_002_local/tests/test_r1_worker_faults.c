/* Verbatim production delivery/ACK endpoints, with deterministic platform fakes.
 * No cabinet or hardware I/O. Actual wire JSON/C decoder is used for input. */
#include "adh_local.h"
#include "erp_journal.h"
#include "r1_link.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char uuid[]="01234567-89ab-cdef-0123-456789abcdef";
static const char sent_id[]="77777777777777777777777777777777";
static const char wire_id[]="66666666666666666666666666666666";
static const r1_wire_identity_t identity={"device","11111111111111111111111111111111",21,
                                         "22222222222222222222222222222222"};
static const r1_credentials_t creds={.site="shop-1"};
static struct {r1_wire_command_t cmd;uint32_t generation;char delivery[33];bool queued;} command;
static erp_journal_t journal,durable;
static bool failed, ota_committed, gate=true;
static int64_t utc=1764547200000LL, result_next;
static unsigned writes, reject_write, physical_calls, receipt_attempts, acceptance_attempts, sends;
static uint32_t epoch=21;
static char result_ack[33];
static const char *fail_message;
static adh_open_result_t controller_result=ADH_OPEN_ACCEPTED;
static r1_link_t *active;

static bool persist(const erp_journal_t *entry)
{
    if (++writes==reject_write) {failed=true; return false;}
    durable=journal=*entry;
    return true;
}
static bool admitted(void) {return gate && !failed;}
static bool eq(const char *a,const char *b) {return a && b && !strcmp(a,b);}
static const char *name(erp_gateway_outcome_t r)
{return r==ERP_GATEWAY_ACCEPTED?"accepted":r==ERP_GATEWAY_NOT_SENT?"not_sent":"unknown";}
uint32_t r1_link_generation(const r1_link_t *unused) {(void)unused;return epoch;}
int64_t r1_link_utc_ms(void) {return utc;}
bool erp_journal_has_unknown(void) {return durable.id[0] && durable.outcome==ERP_GATEWAY_UNKNOWN;}
bool erp_journal_find(const char *id,erp_journal_t *entry)
{
    if (strcmp(id,durable.id)) return false;
    *entry=durable;return true;
}
void adh_local_status(adh_local_status_t *s)
{*s=(adh_local_status_t){.online=true,.qualified=true};}
adh_open_result_t adh_open_e100_if(uint8_t row,uint8_t col,bool(*guard)(const void*),const void *ctx)
{
    assert(row==10 && col==4 && guard(ctx));
    assert(durable.pending && durable.outcome==ERP_GATEWAY_UNKNOWN && !strcmp(durable.id,uuid));
    ++physical_calls;
    return controller_result;
}
static bool pending_result(void)
{
    if (!journal.pending || command.queued) return true;
    ++sends; memcpy(result_ack,sent_id,sizeof sent_id);
    return true;
}
static bool send_result(const erp_journal_t *entry,char *ack)
{assert(entry->id[0] && ack==NULL);++sends;return true;}
static cJSON *one(const char *key,const char *val)
{cJSON *p=cJSON_CreateObject();assert(p && cJSON_AddStringToObject(p,key,val));return p;}
static bool send_payload(const char *kind,const char *corr,cJSON *p,char *message)
{
    (void)message;
    assert(p && !strcmp(corr,wire_id));
    if (!strcmp(kind,"COMMAND_RECEIVED")) {assert(durable.pending);++receipt_attempts;}
    if (!strcmp(kind,"COMMAND_ACCEPTED")) ++acceptance_attempts;
    cJSON_Delete(p);
    return !eq(fail_message,kind);
}
#include "r1_worker_fault_verbatim.h"

static r1_wire_t fresh(void)
{
    cJSON *p=one("commandId",uuid);
    assert(cJSON_AddStringToObject(p,"idempotencyKey",uuid));
    assert(cJSON_AddStringToObject(p,"siteId",creds.site));
    assert(cJSON_AddStringToObject(p,"mappingVersion","E100"));
    assert(cJSON_AddNumberToObject(p,"row",10)); assert(cJSON_AddNumberToObject(p,"column",4));
    assert(cJSON_AddNumberToObject(p,"holdMs",200)); assert(cJSON_AddNumberToObject(p,"expiresAtMs",utc+16000));
    char wire[512]; size_t n=r1_wire_encode(wire,sizeof wire,&identity,"COMMAND_DELIVERY",wire_id,"",utc,utc+17000,p);
    cJSON_Delete(p); assert(n>0);
    r1_wire_t m={0}; assert(r1_wire_decode(wire,n,utc,&m)); return m;
}
static void ack(const char *corr,const char *outcome)
{
    cJSON *p=one("commandId",uuid);
    assert(cJSON_AddStringToObject(p,"outcome",outcome));
    r1_wire_t m={.payload=p,.correlation=corr};
    assert(match_result_ack(&m)); cJSON_Delete(p);
}
static void reset(void)
{
    memset(&command,0,sizeof command); memset(&journal,0,sizeof journal); memset(&durable,0,sizeof durable);
    failed=false; gate=true; epoch=21; fail_message=NULL; result_ack[0]=0;
    writes=reject_write=physical_calls=receipt_attempts=acceptance_attempts=sends=0;
    controller_result=ADH_OPEN_ACCEPTED;
}
int main(void)
{
    r1_wire_t m=fresh();
    reset(); fail_message="COMMAND_RECEIVED";
    assert(!delivery(&m) && !command.queued && physical_calls==0 && acceptance_attempts==0);
    if (!durable.pending || durable.outcome!=ERP_GATEWAY_NOT_SENT || writes!=2) {
        fprintf(stderr,"RECEIPT_BEFORE_ACTUATION left unresolved despite known no invocation\n");
        return 1;
    }
    fail_message=NULL;
    assert(delivery(&m) && sends==1 && receipt_attempts==1 && physical_calls==0);
    ack("99999999999999999999999999999999","not_sent"); assert(durable.pending);
    ack(sent_id,"accepted"); assert(durable.pending);
    ack(sent_id,"not_sent"); assert(!durable.pending && durable.outcome==ERP_GATEWAY_NOT_SENT);
    assert(delivery(&m) && !command.queued && physical_calls==0 && sends==2);

    reset(); fail_message="COMMAND_RECEIVED"; reject_write=2;
    assert(!delivery(&m) && failed && durable.pending && durable.outcome==ERP_GATEWAY_UNKNOWN);
    assert(!command.queued && physical_calls==0 && acceptance_attempts==0);
    /* A reboot can only use the durable UNKNOWN, not the volatile certainty. */
    journal=durable; failed=false; fail_message=NULL;
    assert(delivery(&m) && sends==1 && durable.outcome==ERP_GATEWAY_UNKNOWN && physical_calls==0);
    ack(sent_id,"unknown"); assert(!durable.pending && erp_journal_has_unknown());

    reset(); reject_write=1;
    assert(!delivery(&m) && failed && !command.queued && receipt_attempts==0 && physical_calls==0);
    reset(); fail_message="COMMAND_ACCEPTED";
    assert(!delivery(&m) && !command.queued && durable.outcome==ERP_GATEWAY_NOT_SENT && physical_calls==0);
    reset(); assert(delivery(&m) && command.queued); epoch=22;
    assert(consume_command() && durable.outcome==ERP_GATEWAY_NOT_SENT && physical_calls==0);
    reset(); assert(delivery(&m) && command.queued);
    cJSON *cancel_body=one("commandId",uuid);r1_wire_t cancel_msg={.payload=cancel_body,.id=wire_id};
    assert(cancel(&cancel_msg));cJSON_Delete(cancel_body);
    assert(consume_command() && durable.outcome==ERP_GATEWAY_NOT_SENT && physical_calls==0);

    reset(); controller_result=ADH_OPEN_UNKNOWN;
    assert(delivery(&m) && command.queued && receipt_attempts==1 && acceptance_attempts==1);
    assert(consume_command() && physical_calls==1 && durable.pending && durable.outcome==ERP_GATEWAY_UNKNOWN);
    assert(delivery(&m) && sends==1 && physical_calls==1 && !command.queued);
    ack(sent_id,"unknown"); assert(!durable.pending && durable.outcome==ERP_GATEWAY_UNKNOWN && erp_journal_has_unknown());
    assert(delivery(&m) && sends==2 && physical_calls==1);
    r1_wire_drop(&m);
    puts("R1 worker: receipt loss before HX118 -> durable NOT_SENT; uncertain write/physical outcome -> UNKNOWN without replay");
    return 0;
}
