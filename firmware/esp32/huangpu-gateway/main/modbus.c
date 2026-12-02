#include "modbus.h"
uint16_t mb_crc16(const uint8_t *p, size_t n) {
    uint16_t crc = 0xffff;
    while (n--) {
        crc ^= *p++;
        for (unsigned j=0;j<8;j++) crc = (crc & 1) ? (uint16_t)((crc >> 1)^0xa001) : (uint16_t)(crc >> 1);
    }
    return crc;
}
int mb_read_request(uint8_t a, uint16_t start, uint16_t n, uint8_t out[8]) {
    if (!out || a<1 || a>247 || n<1 || n>125 || (uint32_t)start+n>65536u) return MB_ARGUMENT;
    out[0]=a; out[1]=3; out[2]=start>>8; out[3]=(uint8_t)start; out[4]=n>>8; out[5]=(uint8_t)n;
    uint16_t crc=mb_crc16(out,6); out[6]=(uint8_t)crc; out[7]=crc>>8;
    return MB_OK;
}
int mb_read_response(uint8_t a, uint16_t n, const uint8_t *f, size_t len, uint16_t *v, uint8_t *ex) {
    if (!f || !v || !ex || a<1 || a>247 || n<1 || n>125) return MB_ARGUMENT;
    *ex=0;
    if (len<5 || len>255) return MB_LENGTH;
    if (mb_crc16(f,len)!=0) return MB_CRC;
    if (f[0]!=a) return MB_ADDRESS;
    if (f[1]==0x83) { if (len!=5) return MB_LENGTH; *ex=f[2]; return MB_EXCEPTION; }
    if (f[1]!=3) return MB_FUNCTION;
    if (f[2]!=2*n || len!=5u+2u*n) return MB_LENGTH;
    for (unsigned i=0;i<n;i++) v[i]=(uint16_t)((f[3+2*i]<<8)|f[4+2*i]);
    return MB_OK;
}
