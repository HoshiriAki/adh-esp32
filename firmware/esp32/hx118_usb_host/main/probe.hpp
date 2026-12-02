#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace probe {
constexpr uint8_t address = 1;
constexpr uint16_t first = 4, count = 13;
constexpr size_t response_size = 5 + 2 * count;
inline uint16_t crc(const uint8_t* p, size_t n) {
    uint16_t v = 0xffff;
    for (size_t i = 0; i < n; ++i) {
        v ^= p[i];
        for (int b = 0; b < 8; ++b)
            v = (v & 1) ? (v >> 1) ^ 0xa001 : v >> 1;
    }
    return v;
}
inline std::array<uint8_t, 8> request() {
    std::array<uint8_t, 8> q{address, 3, 0, uint8_t(first), 0, uint8_t(count), 0, 0};
    const auto c = crc(q.data(), 6);
    q[6] = uint8_t(c); q[7] = uint8_t(c >> 8);
    return q;
}
struct Identity { uint16_t fw{}, model{}, capability{}; };
enum class Result { ok, bad_length, bad_header, bad_crc, exception };
inline Result decode(const uint8_t* p, size_t n, Identity& out) {
    if (n != response_size && n != 5) return Result::bad_length;
    if (p[0] != address) return Result::bad_header;
    if (crc(p, n - 2) != (uint16_t(p[n-2]) | (uint16_t(p[n-1]) << 8))) return Result::bad_crc;
    if (n == 5 && p[1] == 0x83) return Result::exception;
    if (n != response_size || p[1] != 3 || p[2] != 2 * count) return Result::bad_header;
    auto reg = [p](size_t i) { return uint16_t((uint16_t(p[3+2*i]) << 8) | p[4+2*i]); };
    out = {reg(0), reg(1), reg(12)};
    return Result::ok;
}
inline bool baseline(const Identity& x) {
    return x.fw == 0x0105 && x.model == 0x0814 && x.capability == 0x079f;
}
}
