/* Standalone bridge for cross-checking the actual ESP32 wire parser and encoder. */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "r1_wire.h"

int main(void) {
    static const int64_t now = INT64_C(1924992000000);
    static const char site[] = "site-1";
    static const char client_nonce[] = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    static const char server_nonce[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    static const char result_id[] = "cccccccccccccccccccccccccccccccc";
    char input[R1_WIRE_MAX+1];
    size_t bytes=fread(input,1,sizeof input,stdin);
    r1_wire_t message;
    if (!r1_wire_decode(input,bytes,now,&message)) return 7;
    r1_wire_command_t cmd;
    if (!r1_wire_command(&message,site,now,&cmd) || cmd.row!=10 || cmd.column!=4) {
        r1_wire_drop(&message); return 8;
    }
    char transcript[384], output[R1_WIRE_MAX+1];
    size_t transcript_len=r1_wire_transcript(transcript,sizeof transcript,&message.identity,site,client_nonce,server_nonce);
    cJSON *payload=cJSON_CreateObject();
    size_t reply_len=0;
    if (payload && cJSON_AddStringToObject(payload,"commandId",cmd.id)) {
        reply_len=r1_wire_encode(output,sizeof output,&message.identity,"COMMAND_RECEIVED",result_id,message.id,now,now+2000,payload);
    }
    cJSON_Delete(payload);
    r1_wire_drop(&message);
    if (!transcript_len || !reply_len) return 9;
    if (fwrite(transcript,1,transcript_len,stdout)!=transcript_len ||
        fwrite(output,1,reply_len,stdout)!=reply_len) return 10;
    return 0;
}
