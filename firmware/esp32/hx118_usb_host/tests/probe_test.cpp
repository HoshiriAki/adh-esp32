#include "probe.hpp"
#include <cassert>
#include <cstdio>
using namespace probe;
int main() {
    const uint8_t known[] = {1,3,0,0,0,16};
    assert(crc(known, sizeof known) == 0x0644);
    const auto q = request();
    assert(q[0]==1 && q[1]==3 && q[3]==4 && q[5]==13 && crc(q.data(),q.size())==0);
    std::array<uint8_t,response_size> p{};
    p[0]=1; p[1]=3; p[2]=26; p[3]=1; p[4]=5; p[5]=8; p[6]=0x14; p[27]=7; p[28]=0x9f;
    auto seal = [](auto& a){ auto c=crc(a.data(),a.size()-2); a[a.size()-2]=uint8_t(c); a[a.size()-1]=uint8_t(c>>8); };
    seal(p); Identity x;
    assert(decode(p.data(),p.size(),x)==Result::ok && baseline(x));
    assert(decode(p.data(),p.size()-1,x)==Result::bad_length);
    auto bad=p; bad[5]^=1; assert(decode(bad.data(),bad.size(),x)==Result::bad_crc);
    bad=p; bad[0]=2; seal(bad); assert(decode(bad.data(),bad.size(),x)==Result::bad_header);
    bad=p; bad[2]=24; seal(bad); assert(decode(bad.data(),bad.size(),x)==Result::bad_header);
    bad=p; bad[1]=4; seal(bad); assert(decode(bad.data(),bad.size(),x)==Result::bad_header);
    std::array<uint8_t,5> e{1,0x83,2,0,0}; seal(e); assert(decode(e.data(),e.size(),x)==Result::exception);
    bad=p; bad[4]=6; seal(bad); assert(decode(bad.data(),bad.size(),x)==Result::ok && !baseline(x));
    assert(decode(q.data(),q.size(),x)==Result::bad_length);
    puts("11 probe checks PASS");
}
