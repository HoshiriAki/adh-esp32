#include "ml307_socket.h"
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#ifdef ESP_PLATFORM
#include "esp_log.h"
#endif
/* TCP_IP user manual V4.8.0 §§3.2-3.6,3.11,3.14. HEX makes every
 * UART response line bounded and prevents TLS bytes spoofing terminal/URC lines. */
#define CHUNK 512
#define COMMAND_MS 8000
static int fail(ml307_socket_t *s) { s->broken = true; s->connected = false; return -1; }
static bool alive(ml307_socket_t *s) { return !s->broken && (!s->io.valid || s->io.valid(s->io.ctx)); }
void ml307_socket_init(ml307_socket_t *s, const ml307_socket_io_t *io)
{ memset(s, 0, sizeof *s); s->io = *io; }
static int send_command(ml307_socket_t *s, const char *cmd)
{
    if (!alive(s) || s->used || s->io.write(s->io.ctx,cmd,strlen(cmd)) != (int)strlen(cmd) ||
        s->io.write(s->io.ctx,"\r\n",2) != 2) return fail(s);
    return 0;
}
static int next_line(ml307_socket_t *s, int64_t end)
{
    while (alive(s) && s->io.now(s->io.ctx) < end) {
        unsigned char c; int n = s->io.read(s->io.ctx,&c,1,50);
        if (n < 0) return fail(s);
        if (!n) continue;
        if (c == '\r') continue;
        if (c == '\n') {
            s->line[s->used] = 0; s->used = 0;
            if (!s->line[0]) continue;
            if (s->io.line) s->io.line(s->io.ctx,s->line);
            if (!strcmp(s->line,"ERROR") || !strncmp(s->line,"+CME ERROR:",11)) return fail(s);
            unsigned id, v, total; int endpos=0;
            if (sscanf(s->line,"+MIPURC: \"disconn\",%u,%u%n",&id,&v,&endpos)==2 && id==0) {
                if(v!=1)return fail(s);
                s->peer_closed=true; /* drain cached TCP bytes after orderly FIN */
            }
            if (sscanf(s->line,"+MIPURC: \"drop\",%u,%u%n",&id,&v,&endpos)==2 && id==0) return fail(s);
            if (sscanf(s->line,"+MIPURC: \"rtcp\",%u,%u,%u%n",&id,&v,&total,&endpos)==3 && !s->line[endpos] && id==0) s->unread=total;
            return 1;
        }
        if (c < 0x20 || c > 0x7e || s->used+1 >= sizeof s->line) return fail(s);
        s->line[s->used++] = (char)c;
    }
    return fail(s); /* partial frame/timeout/cancellation poisons lease */
}
int ml307_socket_command(ml307_socket_t *s, const char *cmd)
{
    if (send_command(s,cmd)) return -1;
    int64_t end=s->io.now(s->io.ctx)+COMMAND_MS;
    while (next_line(s,end)>0) if (!strcmp(s->line,"OK")) return 0;
    return -1;
}
int ml307_socket_functionality(ml307_socket_t *s)
{
    if (s->connected || send_command(s, "AT+CFUN?")) return -1;
    int64_t end = s->io.now(s->io.ctx) + COMMAND_MS;
    int mode = -1;
    while (next_line(s, end) > 0) {
        if (!strcmp(s->line, "OK")) return mode;
        unsigned value; int used = 0;
        if (sscanf(s->line, "+CFUN: %u%n", &value, &used) == 1 &&
            !s->line[used] && value <= 127) mode = (int)value;
    }
    return -1;
}
int ml307_socket_reboot(ml307_socket_t *s)
{
    if (s->connected || send_command(s, "AT+MREBOOT")) return -1;
    int64_t end = s->io.now(s->io.ctx) + COMMAND_MS;
    while (next_line(s, end) > 0) {
        if (!strcmp(s->line, "REBOOTING")) {
            s->broken = true; /* Poller must resynchronize the new UART session. */
            return 0;
        }
    }
    return fail(s);
}
int ml307_socket_sync_clock(ml307_socket_t *s)
{
    if(send_command(s,"AT+MNTP=\"ntp1.aliyun.com\",123,1,10"))return -1;
    bool ok=false,got=false;int64_t end=s->io.now(s->io.ctx)+15000;
    while(next_line(s,end)>0) {
        if(!strcmp(s->line,"OK"))ok=true;
        if(!strncmp(s->line,"+MNTP: ",7)) {
            if(strncmp(s->line,"+MNTP: 0,\"",10))return fail(s);
            got=true;
        }
        if(ok&&got)return 0;
    }
    return -1;
}
static int event_command(ml307_socket_t *s,const char *cmd,const char *event)
{
    if (send_command(s,cmd)) return -1;
    bool ok=false, got=false; int64_t end=s->io.now(s->io.ctx)+30000;
    while (next_line(s,end)>0) {
        if (!strcmp(s->line,"OK")) ok=true;
        if (!strcmp(s->line,event)) got=true;
        /* Explicit matching event and terminal are both required, any order. */
        if (ok && got) return 0;
        if (!strncmp(s->line,"+MIPOPEN: 0,",12) && strcmp(event,s->line)) return fail(s);
    }
    return -1;
}
int ml307_socket_close(ml307_socket_t *s)
{
    if (s->broken) return -1;
    int r=event_command(s,"AT+MIPCLOSE=0","+MIPCLOSE: 0");
    s->connected=false; s->unread=0; return r;
}
int ml307_socket_open(ml307_socket_t *s,const char *host,unsigned port)
{
    if (!host || !*host || strlen(host)>253 || !port || port>65535) return fail(s);
    for (const unsigned char *p=(const unsigned char *)host;*p;p++)
        if (!isalnum(*p) && *p!='.' && *p!='-') return fail(s);
    /* Close is required when reusing a live instance. A freshly initialized modem
     * can return CME ERROR for nonexistent socket; callers do not ignore errors. */
    if (s->connected && ml307_socket_close(s)) return -1;
    if (ml307_socket_command(s,"AT+MIPCFG=\"encoding\",0,1,1") ||
        ml307_socket_command(s,"AT+MIPCFG=\"ssl\",0,0,0") ||
        ml307_socket_command(s,"AT+MIPCFG=\"autofree\",0,1")) return -1;
    char cmd[320],prefix[300];
    snprintf(cmd,sizeof cmd,"AT+MDNSGIP=\"%s\"",host);
    snprintf(prefix,sizeof prefix,"+MDNSGIP: \"%s\",\"",host);
    if (send_command(s,cmd)) return -1;
    bool ok=false,got=false; char ip[64]={0}; int64_t end=s->io.now(s->io.ctx)+30000;
    while (next_line(s,end)>0) {
        if (!strcmp(s->line,"OK")) ok=true;
        if (!strncmp(s->line,prefix,strlen(prefix))) {
            const char *p=s->line+strlen(prefix),*q=strchr(p,'"');
            if (got || !q || q==p || (size_t)(q-p)>=sizeof ip) return fail(s);
            memcpy(ip,p,(size_t)(q-p));ip[q-p]=0;
            for (char *c=ip;*c;c++) if (!isxdigit((unsigned char)*c) && *c!='.' && *c!=':') return fail(s);
            got=true;
        }
        if (ok && got) break;
    }
    if (!ok || !got || s->broken) {
#ifdef ESP_PLATFORM
        ESP_LOGW("ml307_socket","DNS failed ok=%d address=%d",ok,got);
#endif
        return fail(s);
    }
    snprintf(cmd,sizeof cmd,"AT+MIPOPEN=0,\"TCP\",\"%s\",%u,25,2",ip,port);
    if (event_command(s,cmd,"+MIPOPEN: 0,0")) {
#ifdef ESP_PLATFORM
        ESP_LOGW("ml307_socket","TCP open failed after DNS");
#endif
        return -1;
    }
    s->connected=true;s->peer_closed=false; return 0;
}
int ml307_socket_write(ml307_socket_t *s,const void *data,size_t size)
{
    if (!alive(s) || !s->connected || !data || !size) return -1;
    if (size>CHUNK) size=CHUNK;
    char cmd[1100],event[64]; int n=snprintf(cmd,sizeof cmd,"AT+MIPSEND=0,%u,\"",(unsigned)size);
    static const char hex[]="0123456789ABCDEF"; const unsigned char *p=data;
    for (size_t i=0;i<size;i++) { cmd[n++]=hex[p[i]>>4];cmd[n++]=hex[p[i]&15]; }
    cmd[n++]='"';cmd[n]=0;
    snprintf(event,sizeof event,"+MIPSEND: 0,%u",(unsigned)size);
    return event_command(s,cmd,event) ? -1 : (int)size;
}
static int nibble(char c)
{ if (c>='0'&&c<='9') return c-'0'; if (c>='A'&&c<='F') return c-'A'+10; if(c>='a'&&c<='f') return c-'a'+10;return -1; }
int ml307_socket_read(ml307_socket_t *s,void *data,size_t size)
{
    if (!alive(s) || !s->connected || !data || !size) return -1;
    if (size>CHUNK) size=CHUNK;
    int64_t deadline=s->io.now(s->io.ctx)+COMMAND_MS;
    while (alive(s) && s->io.now(s->io.ctx)<deadline) {
        char cmd[48]; snprintf(cmd,sizeof cmd,"AT+MIPRD=0,%u",(unsigned)size);
        if (send_command(s,cmd)) return -1;
        unsigned count=0; bool got=false;
        while (next_line(s,deadline)>0) {
            if (!strncmp(s->line,"+MIPRD:",7)) {
                unsigned id,unread; int offset=0;
                if (got || sscanf(s->line,"+MIPRD: %u,%u,%u,%n",&id,&unread,&count,&offset)!=3 ||
                    offset<=0 || id!=0 || count>size || strlen(s->line+offset)!=2*count) return fail(s);
                for (unsigned i=0;i<count;i++) {
                    int a=nibble(s->line[offset+2*i]),b=nibble(s->line[offset+2*i+1]);
                    if (a<0 || b<0) return fail(s);
                    ((unsigned char *)data)[i]=(unsigned char)((a<<4)|b);
                }
                got=true; s->unread=unread;
            }
            if (!strcmp(s->line,"OK")) break;
        }
        if (s->broken) return -1;
        if (count) return (int)count;
        if (s->peer_closed)return fail(s);
        /* Poll even if receive indication was lost, with bounded 50ms IO wait. */
        unsigned char c; int n=s->io.read(s->io.ctx,&c,1,50);
        if (n<0) return fail(s);
        if (n==1) { if(c!='\r' && c!='\n') { s->line[0]=(char)c; s->used=1; }
            if (s->used && next_line(s,deadline)<0) return -1; }
    }
    return fail(s);
}

static void diagnostic_operator(const char *p, ml307_diag_t *d)
{
    unsigned mode, format, rat;
    int used = 0;
    if (sscanf(p, " %1u%n", &mode, &used) != 1 || mode > 4 || (p[used] && p[used] != ',')) return;
    d->selection = (int)mode;
    char name[40];
    used = -1;
    if (sscanf(p, " %1u,%1u,\"%39[^\"]\"%n", &mode, &format, name, &used) != 3 || used < 0 ||
        (p[used] && p[used] != ',')) return;
    if (p[used] && sscanf(p + used, ",%2u", &rat) == 1 && rat <= 15) d->rat = (int)rat;
    size_t len = strlen(name);
    if (format == 2 && (len == 5 || len == 6) && strspn(name,"0123456789") == len) {
        memcpy(d->carrier, name, len + 1); /* public PLMN code, never subscriber ID */
    } else if (format <= 1) {
        for (size_t i = 0; i < len; ++i) name[i] = (char)tolower((unsigned char)name[i]);
        const char *known = NULL;
        if (!strcmp(name,"china mobile") || !strcmp(name,"cmcc")) known = "china_mobile";
        if (!strcmp(name,"china unicom") || !strcmp(name,"chn-unicom")) known = "china_unicom";
        if (!strcmp(name,"china telecom") || !strcmp(name,"chn-ct")) known = "china_telecom";
        if (known) strcpy(d->carrier,known);
    }
}

static void diagnostic_cause(char *p, ml307_diag_t *d)
{
    while (*p == ' ') ++p;
    size_t n = strlen(p);
    if (n && n <= 3 && strspn(p,"0123456789") == n) {
        unsigned code;
        if (sscanf(p,"%3u",&code) == 1 && code <= 255) {
            d->cause_code = (int)code; strcpy(d->cause,"vendor_code"); return;
        }
    }
    for (size_t i = 0; i < n; ++i) p[i] = (char)tolower((unsigned char)p[i]);
    const char *group = "unclassified";
    if (strstr(p,"not allowed") || strstr(p,"forbidden")) group = "not_allowed";
    else if (strstr(p,"authentication")) group = "authentication";
    else if (strstr(p,"not subscribed")) group = "not_subscribed";
    else if (strstr(p,"congestion")) group = "congestion";
    else if (strstr(p,"no suitable cell")) group = "no_suitable_cell";
    else if (strstr(p,"no cause") || strstr(p,"no error")) group = "none_reported";
    strcpy(d->cause,group);
}

enum diag_field { DIAG_CFUN, DIAG_OPERATOR, DIAG_CAUSE, DIAG_SIGNAL, REG_URC, REG_AUTO };

static void diagnostic_field(enum diag_field field, char *line, ml307_diag_t *d)
{
    if (field == DIAG_CFUN && !strncmp(line,"+CFUN:",6)) {
        unsigned v; int end = 0;
        if (sscanf(line + 6," %3u%n",&v,&end)==1 && !line[6+end] && v<=127) d->cfun=(int)v;
    } else if (field == DIAG_OPERATOR && !strncmp(line,"+COPS:",6)) {
        diagnostic_operator(line+6,d);
    } else if (field == DIAG_CAUSE && !strncmp(line,"+CEER:",6)) {
        diagnostic_cause(line+6,d);
    } else if (field == DIAG_SIGNAL && !strncmp(line,"+CESQ:",6)) {
        unsigned q,p; int end=0;
        if (sscanf(line+6," %*3u,%*3u,%*3u,%*3u,%3u,%3u%n",&q,&p,&end)==2 && !line[6+end]) {
            if (q<=34) d->rsrq=(int)q;
            if (p<=97) d->rsrp=(int)p;
        }
    }
}

/* CEER reports can reach 2041 bytes, larger than the normal TCP hex parser.
 * Drain complete lines and the terminal; never forward this diagnostic UART
 * stream to io.line/logs. Timeout/missing terminal forces resync before reuse. */
static int diagnostic_query(ml307_socket_t *s, enum diag_field field, ml307_diag_t *d, int *cme)
{
    static const char *const commands[] = {"AT+CFUN?", "AT+COPS?", "AT+CEER", "AT+CESQ",
                                          "AT+CEREG=1", "AT+COPS=0"};
    if (cme) *cme=-1;
    if (s->connected || send_command(s,commands[field])) return -1;
    int64_t until=s->io.now(s->io.ctx)+(field==REG_AUTO ? 180000 : 2500);
    char line[128]; size_t used=0;
    bool overflow=false;
    unsigned consumed=0;
    while (alive(s) && s->io.now(s->io.ctx)<until && consumed<8192) {
        unsigned char ch; int n=s->io.read(s->io.ctx,&ch,1,50);
        if (n<0) break;
        if (!n) continue;
        ++consumed;
        if (ch=='\r') continue;
        if (ch!='\n') {
            if (used+1<sizeof line) line[used++]=(ch>=32 && ch<127)?(char)ch:'?';
            else overflow=true;
            continue;
        }
        line[used]=0;
        if (!overflow && !strcmp(line,"OK")) return 0;
        if (!overflow && (!strcmp(line,"ERROR") || !strncmp(line,"+CME ERROR:",11))) {
            unsigned v; int end=0;
            if (cme && sscanf(line,"+CME ERROR: %4u%n",&v,&end)==1 && !line[end] && v<=9999)
                *cme=(int)v;
            return 1;
        }
        if (!overflow && !strncmp(line,"+CEREG:",7) && s->io.line)
            s->io.line(s->io.ctx,line);
        if (!overflow && d) diagnostic_field(field,line,d);
        else if (field==DIAG_CAUSE && !strncmp(line,"+CEER:",6)) strcpy(d->cause,"long_report");
        used=0;overflow=false;
    }
    return fail(s);
}

void ml307_socket_diagnose(ml307_socket_t *s, ml307_diag_t *out)
{
    *out=(ml307_diag_t){.cfun=-1,.selection=-1,.rat=-1,.cause_code=-1,.rsrq=-1,.rsrp=-1,
                        .carrier="unknown",.cause="unavailable"};
    if (s->connected || !alive(s)) return;
    /* CEER first to capture the preceding failure before other diagnostics. */
    const enum diag_field fields[] = {DIAG_CAUSE,DIAG_CFUN,DIAG_OPERATOR,DIAG_SIGNAL};
    for (unsigned i=0;i<sizeof fields/sizeof fields[0];++i) {
        ml307_diag_t parsed=*out;
        int e=diagnostic_query(s,fields[i],&parsed,NULL);
        if (e<0) return;
        if (e==0) *out=parsed;
    }
}

int ml307_socket_enable_reg_urc(ml307_socket_t *s, int *cme)
{
    return diagnostic_query(s,REG_URC,NULL,cme);
}

int ml307_socket_select_auto(ml307_socket_t *s, int *cme)
{
    return diagnostic_query(s,REG_AUTO,NULL,cme);
}

void ml307_socket_read_reject(ml307_socket_t *s, ml307_diag_t *out)
{
    *out=(ml307_diag_t){.cause_code=-1,.cause="unavailable"};
    ml307_diag_t report=*out;
    if (diagnostic_query(s,DIAG_CAUSE,&report,NULL)==0) *out=report;
}
