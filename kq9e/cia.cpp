#include "cia.hpp"

#include <algorithm>
#include <array>
#include <limits>

namespace kq9e {
namespace {
constexpr size_t kHeaderSize = 0x2020;

bool span(size_t total, size_t off, size_t len) { return off <= total && len <= total - off; }
bool align64(size_t n, size_t& out) {
    if (n > std::numeric_limits<size_t>::max() - 63) return false;
    out = (n + 63) & ~size_t(63);
    return true;
}
uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint64_t le64(const uint8_t* p) { return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32; }
uint16_t be16(const uint8_t* p) { return uint16_t(p[0]) << 8 | p[1]; }
uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint64_t be64(const uint8_t* p) { return uint64_t(be32(p)) << 32 | be32(p + 4); }

// Small SHA-256 implementation dedicated to the public domain (CC0 1.0).
std::array<uint8_t, 32> sha256(const uint8_t* data, size_t size) {
    static constexpr uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    const uint64_t bitlen = uint64_t(size) * 8;
    const size_t padded = ((size + 9 + 63) / 64) * 64;
    for (size_t base = 0; base < padded; base += 64) {
        uint32_t w[64]{};
        for (size_t i = 0; i < 64; ++i) {
            const size_t pos = base + i;
            uint8_t b = pos < size ? data[pos] : pos == size ? 0x80 : (pos >= padded - 8 ? uint8_t(bitlen >> ((padded - 1 - pos) * 8)) : 0);
            w[i / 4] |= uint32_t(b) << (24 - (i % 4) * 8);
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t a=w[i-15], b=w[i-2];
            uint32_t s0=(a>>7|a<<25)^(a>>18|a<<14)^(a>>3), s1=(b>>17|b<<15)^(b>>19|b<<13)^(b>>10);
            w[i]=w[i-16]+s0+w[i-7]+s1;
        }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],v=h[7];
        for(int i=0;i<64;++i){uint32_t s1=(e>>6|e<<26)^(e>>11|e<<21)^(e>>25|e<<7), ch=(e&f)^(~e&g);
            uint32_t t1=v+s1+ch+k[i]+w[i],s0=(a>>2|a<<30)^(a>>13|a<<19)^(a>>22|a<<10), maj=(a&b)^(a&c)^(b&c),t2=s0+maj;
            v=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;}
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=v;
    }
    std::array<uint8_t,32> out{};
    for(int i=0;i<8;++i) for(int j=0;j<4;++j) out[i*4+j]=uint8_t(h[i]>>(24-j*8));
    return out;
}
} // namespace

std::string cia_extract_rom(const std::vector<uint8_t>& f, std::vector<uint8_t>& out, size_t min_size, size_t max_size) {
    out.clear();
    if (f.size() < 4 || le32(f.data()) != kHeaderSize) { out = f; return {}; }
    if (f.size() < kHeaderSize) return "This CIA is damaged.";
    const uint32_t cert = le32(f.data()+8), ticket=le32(f.data()+12), tmd=le32(f.data()+16), meta=le32(f.data()+20);
    const uint64_t content64=le64(f.data()+24);
    if (content64 > f.size() || cert > f.size() || ticket > f.size() || tmd > f.size() || meta > f.size()) return "This CIA is damaged.";
    size_t cert_off,ticket_off,tmd_off,content_off,meta_off;
    if (!align64(kHeaderSize,cert_off) || !span(f.size(),cert_off,cert) || !align64(cert_off+cert,ticket_off) ||
        !span(f.size(),ticket_off,ticket) || !align64(ticket_off+ticket,tmd_off) || !span(f.size(),tmd_off,tmd) ||
        !align64(tmd_off+tmd,content_off) || !span(f.size(),content_off,size_t(content64)) ||
        !align64(content_off+size_t(content64),meta_off) || !span(f.size(),meta_off,meta)) return "This CIA is damaged.";
    (void)content_off;
    if (tmd < 4) return "This CIA is damaged.";
    const uint32_t sig=be32(f.data()+tmd_off);
    size_t tmd_head;
    if(sig==0x00010000) tmd_head=0x240;
    else if(sig==0x00010001 || sig==0x00010004) tmd_head=0x140;
    else if(sig==0x00010002) tmd_head=0x80;
    else return "This CIA is damaged.";
    if (!span(tmd,tmd_head,0xc4)) return "This CIA is damaged.";
    const size_t count=be16(f.data()+tmd_off+tmd_head+0x9e);
    const size_t chunks=tmd_head+0xc4+64*0x24;
    if (tmd < chunks) return "This CIA is damaged.";
    if(count > (tmd-chunks)/0x30) return "This CIA is damaged.";
    size_t packed_offset = 0;
    for(size_t i=0;i<count;++i){
        const uint8_t* c=f.data()+tmd_off+chunks+i*0x30;
        const uint16_t index=be16(c+4);
        const uint16_t flags=be16(c+6);
        const uint64_t sz=be64(c+8);
        if (!(f[0x20 + index / 8] & (0x80u >> (index % 8)))) continue;
        if (sz > content64 - packed_offset) return "This CIA is damaged.";
        const size_t off=content_off+packed_offset;
        if (sz >= min_size && sz <= max_size) {
            if(flags & 1) return "This CIA's content is encrypted. Decrypt it with your own tools first, then drop the resulting .cia or .nds here.";
            if(!span(f.size(),off,size_t(sz))) return "This CIA is damaged.";
            const auto digest=sha256(f.data()+off,size_t(sz));
            if(!std::equal(digest.begin(),digest.end(),c+16)) return "This CIA is damaged.";
            out.assign(f.begin()+off,f.begin()+off+size_t(sz));
            return {};
        }
        packed_offset += size_t(sz);
    }
    return "This CIA is damaged.";
}
} // namespace kq9e
