#include "modbus.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
static void crc(uint8_t *f,size_t len){uint16_t c=mb_crc16(f,len-2);f[len-2]=c;f[len-1]=c>>8;}
int main(void){
    uint8_t tx[8],ex;uint16_t v[3];unsigned passed=0;
#define CHECK(x) do {assert(x);passed++;} while(0)
    const uint8_t req[]={1,3,0,0,0,3,5,0xcb};
    CHECK(mb_read_request(1,0,3,tx)==MB_OK);CHECK(!memcmp(tx,req,8));
    CHECK(mb_read_request(0,0,3,tx)==MB_ARGUMENT);CHECK(mb_read_request(1,0xffff,2,tx)==MB_ARGUMENT);
    uint8_t f[]={1,3,6,0,9,0,1,1,0x91,0x6c,0x88};
    CHECK(mb_read_response(1,3,f,sizeof f,v,&ex)==MB_OK);CHECK(v[0]==9&&v[1]==1&&v[2]==401);
    uint8_t idle[]={1,3,6,0,0,0,1,0,0,0x70,0xb5};
    CHECK(mb_read_response(1,3,idle,sizeof idle,v,&ex)==MB_OK);CHECK(v[0]==0&&v[1]==1&&v[2]==0);
    CHECK(mb_read_response(1,3,f,sizeof f-1,v,&ex)==MB_CRC);
    f[4]^=1;CHECK(mb_read_response(1,3,f,sizeof f,v,&ex)==MB_CRC);f[4]^=1;
    CHECK(mb_read_response(2,3,f,sizeof f,v,&ex)==MB_ADDRESS);
    CHECK(mb_read_response(1,2,f,sizeof f,v,&ex)==MB_LENGTH);
    uint8_t err[]={1,0x83,6,0,0};crc(err,5);
    CHECK(mb_read_response(1,3,err,5,v,&ex)==MB_EXCEPTION&&ex==6);
    err[1]=4;crc(err,5);CHECK(mb_read_response(1,3,err,5,v,&ex)==MB_FUNCTION);
    printf("%u checks passed\n",passed);
}
