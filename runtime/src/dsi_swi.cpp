// High-level emulation of the DSi BIOS crypto SWIs (0x20-0x28) and the DSi ARM7 GetPitchTable quirk.
// FreeBIOS's DSi images leave 0x20-0x29 unimplemented and index the pitch table the DS way.
// Calling conventions follow libnds' wrappers:
//   0x20 RSA_InitHeap(ctx, heapStart, heapSize)           -> 1
//   0x21 RSA_DecryptRAW(ctx, bufs{dst,sig,key}, *lenDst)  -> 1/0
//   0x22 RSA_Decrypt(ctx, dst, sig, key)  (PKCS#1 type 1 unpad) -> 1/0
//   0x23 RSA_DecryptPGP(ctx, dst, sig, key) (SHA-1 from OpenPGP block) -> 1/0
//   0x24 SHA1_Init(ctx)   0x25 SHA1_Update(ctx, src, len)
//   0x26 SHA1_Final(dst, ctx)   0x27 SHA1_Calc(dst, src, len)
//   0x28 SHA1_Verify(a, b) -> 1 if the 20-byte digests match
// RSA keys are 1024-bit (128-byte big-endian modulus), public exponent 65537.
// The SHA-1 context layout is private to this file (fits the 0x64-byte libnds swiSHA1context).
#include "dsi_swi.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace ntr::dsi {

namespace {

thread_local const Mem* g_mem = nullptr;

uint8_t rd8(int, uint32_t a) { return g_mem->read8(g_mem->ctx, a); }
uint32_t rd32(int cpu, uint32_t a) {
    return uint32_t(rd8(cpu, a)) | uint32_t(rd8(cpu, a + 1)) << 8 |
           uint32_t(rd8(cpu, a + 2)) << 16 | uint32_t(rd8(cpu, a + 3)) << 24;
}
void wr8(int, uint32_t a, uint8_t v) { g_mem->write8(g_mem->ctx, a, v); }
void wr32(int cpu, uint32_t a, uint32_t v) { for (int i = 0; i < 4; ++i) wr8(cpu, a + i, uint8_t(v >> (8 * i))); }
void rdbuf(int cpu, uint32_t a, uint8_t* p, uint32_t n) { for (uint32_t i = 0; i < n; ++i) p[i] = rd8(cpu, a + i); }
void wrbuf(int cpu, uint32_t a, const uint8_t* p, uint32_t n) { for (uint32_t i = 0; i < n; ++i) wr8(cpu, a + i, p[i]); }

// ---- SHA-1 -----------------------------------------------------------------
struct Sha1 {
    uint32_t h[5];
    uint64_t len;
    uint8_t buf[64];
    uint32_t n;
};
uint32_t rol(uint32_t x, int s) { return (x << s) | (x >> (32 - s)); }
void sha1_block(Sha1& c, const uint8_t* p) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i)
        w[i] = uint32_t(p[4 * i]) << 24 | uint32_t(p[4 * i + 1]) << 16 | uint32_t(p[4 * i + 2]) << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = c.h[0], b = c.h[1], d3 = c.h[2], e4 = c.h[3], f5 = c.h[4];
    for (int i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20) { f = (b & d3) | (~b & e4); k = 0x5A827999u; }
        else if (i < 40) { f = b ^ d3 ^ e4; k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b & d3) | (b & e4) | (d3 & e4); k = 0x8F1BBCDCu; }
        else { f = b ^ d3 ^ e4; k = 0xCA62C1D6u; }
        const uint32_t t = rol(a, 5) + f + f5 + k + w[i];
        f5 = e4; e4 = d3; d3 = rol(b, 30); b = a; a = t;
    }
    c.h[0] += a; c.h[1] += b; c.h[2] += d3; c.h[3] += e4; c.h[4] += f5;
}
void sha1_init(Sha1& c) {
    c = {};
    c.h[0] = 0x67452301u; c.h[1] = 0xEFCDAB89u; c.h[2] = 0x98BADCFEu; c.h[3] = 0x10325476u; c.h[4] = 0xC3D2E1F0u;
}
void sha1_update(Sha1& c, const uint8_t* p, uint32_t n) {
    c.len += n;
    while (n) {
        const uint32_t take = std::min<uint32_t>(64 - c.n, n);
        std::memcpy(c.buf + c.n, p, take);
        c.n += take; p += take; n -= take;
        if (c.n == 64) { sha1_block(c, c.buf); c.n = 0; }
    }
}
void sha1_final(Sha1& c, uint8_t out[20]) {
    const uint64_t bits = c.len * 8;
    const uint8_t pad = 0x80, zero = 0;
    sha1_update(c, &pad, 1);
    while (c.n != 56) sha1_update(c, &zero, 1);
    uint8_t lb[8];
    for (int i = 0; i < 8; ++i) lb[i] = uint8_t(bits >> (56 - 8 * i));
    sha1_update(c, lb, 8);
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 4; ++j) out[4 * i + j] = uint8_t(c.h[i] >> (24 - 8 * j));
}
void ctx_load(int cpu, uint32_t a, Sha1& c) {
    for (int i = 0; i < 5; ++i) c.h[i] = rd32(cpu, a + 4 * i);
    c.len = uint64_t(rd32(cpu, a + 0x14)) | uint64_t(rd32(cpu, a + 0x18)) << 32;
    rdbuf(cpu, a + 0x1C, c.buf, 64);
    c.n = rd32(cpu, a + 0x5C) & 63u;
}
void ctx_store(int cpu, uint32_t a, const Sha1& c) {
    for (int i = 0; i < 5; ++i) wr32(cpu, a + 4 * i, c.h[i]);
    wr32(cpu, a + 0x14, uint32_t(c.len));
    wr32(cpu, a + 0x18, uint32_t(c.len >> 32));
    wrbuf(cpu, a + 0x1C, c.buf, 64);
    wr32(cpu, a + 0x5C, c.n);
}

// ---- 1024-bit RSA (public exponent 65537), little-endian 32-bit limbs ------
using Big = std::vector<uint32_t>;  // 32 limbs
constexpr int L = 32;
Big from_be(const uint8_t* p) {
    Big x(L, 0);
    for (int i = 0; i < 128; ++i) x[(127 - i) / 4] |= uint32_t(p[i]) << (8 * ((127 - i) % 4));
    return x;
}
void to_be(const Big& x, uint8_t* p) {
    for (int i = 0; i < 128; ++i) p[i] = uint8_t(x[(127 - i) / 4] >> (8 * ((127 - i) % 4)));
}
// (a*b) mod m via full product then bitwise shift-subtract reduction.
Big mulmod(const Big& a, const Big& b, const Big& m) {
    std::vector<uint32_t> prod(2 * L + 1, 0);
    for (int i = 0; i < L; ++i) {
        uint64_t carry = 0;
        for (int j = 0; j < L; ++j) {
            const uint64_t t = uint64_t(a[i]) * b[j] + prod[i + j] + carry;
            prod[i + j] = uint32_t(t); carry = t >> 32;
        }
        prod[i + L] = uint32_t(carry);
    }
    Big r(L + 1, 0);
    for (int bit = 2 * L * 32 - 1; bit >= 0; --bit) {
        uint32_t c = 0;  // r = r*2 + bit
        for (int i = 0; i <= L; ++i) { const uint32_t nc = r[i] >> 31; r[i] = (r[i] << 1) | c; c = nc; }
        r[0] |= (prod[bit / 32] >> (bit % 32)) & 1u;
        bool ge = r[L] != 0;
        if (!ge) {
            ge = true;
            for (int i = L - 1; i >= 0; --i) { if (r[i] != m[i]) { ge = r[i] > m[i]; break; } }
        }
        if (ge) {
            int64_t borrow = 0;
            for (int i = 0; i <= L; ++i) {
                const int64_t t = int64_t(r[i]) - (i < L ? m[i] : 0) - borrow;
                r[i] = uint32_t(t); borrow = t < 0;
            }
        }
    }
    r.resize(L);
    return r;
}
Big rsa_pub(const Big& s, const Big& n) {  // s^65537 mod n
    Big x = s;
    for (int i = 0; i < 16; ++i) x = mulmod(x, x, n);
    return mulmod(x, s, n);
}
bool rsa_block(int cpu, uint32_t sig, uint32_t key, uint8_t out[128]) {
    uint8_t s[128], k[128];
    rdbuf(cpu, sig, s, 128);
    rdbuf(cpu, key, k, 128);
    to_be(rsa_pub(from_be(s), from_be(k)), out);
    return true;
}

}  // namespace

bool pitch_table_arm7(uint32_t* r) {
    // The DSi ARM7 BIOS GetPitchTable reads from base 0xE0C instead of the real table at 0x538 (+0x46A entries)
    // and sign-extends (LDRSH); TWL SDK code compensates by passing index-0x46A. The table itself is
    // round((2^(i/768) - 1) * 65536) (identical to the DS BIOS table, all 768 entries). Out-of-range reads
    // fail the BIOS range check, which returns -1.
    static const auto pitch = [] {
        std::array<uint16_t, 768> t{};
        for (int i = 0; i < 768; ++i) t[size_t(i)] = uint16_t(std::lround((std::exp2(i / 768.0) - 1.0) * 65536.0));
        return t;
    }();
    const int64_t off = 0xE0C + 2 * int64_t(int32_t(r[0])) - 0x538;
    r[0] = (off >= 0 && off < 0x600) ? uint32_t(int32_t(int16_t(pitch[size_t(off / 2)]))) : 0xFFFFFFFFu;
    return true;
}

bool crypto_swi(const Mem& mem, uint32_t num, uint32_t* r) {
    if (num < 0x20u || num > 0x28u) return false;
    g_mem = &mem;
    const int cpu = 0;
    switch (num) {
        case 0x20: {  // ctx = {heapStart, heapEnd, heapSize} (12 bytes)
            const uint32_t start = (r[1] + 3u) & ~3u, end = (r[1] + r[2]) & ~3u;
            wr32(cpu, r[0], start); wr32(cpu, r[0] + 4, end); wr32(cpu, r[0] + 8, end - start);
            r[0] = 1; return true;
        }
        case 0x21: {  // bufs = {dst, sig, key}; strip leading zeros, store length
            uint8_t out[128];
            const uint32_t dst = rd32(cpu, r[1]), sig = rd32(cpu, r[1] + 4), key = rd32(cpu, r[1] + 8);
            rsa_block(cpu, sig, key, out);
            uint32_t i = 0;
            while (i < 128 && out[i] == 0) ++i;
            wrbuf(cpu, dst, out + i, 128 - i);
            if (r[2]) wr32(cpu, r[2], 128 - i);
            r[0] = 1; return true;
        }
        case 0x22: {  // PKCS#1 v1.5 type 1: 00 01 FF.. 00 payload
            uint8_t out[128];
            rsa_block(cpu, r[2], r[3], out);
            uint32_t i = 0;
            if (out[0] == 0) ++i;
            if (out[i] != 0x01) { r[0] = 0; return true; }
            ++i;
            while (i < 128 && out[i] == 0xFF) ++i;
            if (i >= 128 || out[i] != 0x00) { r[0] = 0; return true; }
            ++i;
            wrbuf(cpu, r[1], out + i, 128 - i);
            r[0] = 1; return true;
        }
        case 0x23: {  // OpenPGP-style: SHA-1 digest is the trailing 20 bytes
            uint8_t out[128];
            rsa_block(cpu, r[2], r[3], out);
            wrbuf(cpu, r[1], out + 108, 20);
            r[0] = 1; return true;
        }
        case 0x24: { Sha1 c; sha1_init(c); ctx_store(cpu, r[0], c); return true; }
        case 0x25: {
            Sha1 c; ctx_load(cpu, r[0], c);
            std::vector<uint8_t> tmp(r[2]);
            rdbuf(cpu, r[1], tmp.data(), r[2]);
            sha1_update(c, tmp.data(), r[2]);
            ctx_store(cpu, r[0], c);
            return true;
        }
        case 0x26: {
            Sha1 c; ctx_load(cpu, r[1], c);
            uint8_t d[20]; sha1_final(c, d);
            wrbuf(cpu, r[0], d, 20);
            return true;
        }
        case 0x27: {
            Sha1 c; sha1_init(c);
            std::vector<uint8_t> tmp(r[2]);
            rdbuf(cpu, r[1], tmp.data(), r[2]);
            sha1_update(c, tmp.data(), r[2]);
            uint8_t d[20]; sha1_final(c, d);
            wrbuf(cpu, r[0], d, 20);
            return true;
        }
        case 0x28: {
            uint8_t a[20], b[20];
            rdbuf(cpu, r[0], a, 20); rdbuf(cpu, r[1], b, 20);
            r[0] = std::memcmp(a, b, 20) == 0 ? 1u : 0u;
            return true;
        }
        default:
            r[0] = 0;
            return true;
    }
}

void sha1(const uint8_t* p, uint32_t n, uint8_t out[20]) {
    Sha1 c; sha1_init(c); sha1_update(c, p, n); sha1_final(c, out);
}

}  // namespace ntr::dsi
