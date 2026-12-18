#include "cia.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>
#include <algorithm>
#include "ntr/rom.hpp"

namespace {
void put32(std::vector<uint8_t>& b, size_t o, uint32_t v) { for(int i=0;i<4;++i)b[o+i]=uint8_t(v>>(8*i)); }
void put64(std::vector<uint8_t>& b, size_t o, uint64_t v) { for(int i=0;i<8;++i)b[o+i]=uint8_t(v>>(8*i)); }
void putbe16(std::vector<uint8_t>& b,size_t o,uint16_t v){b[o]=uint8_t(v>>8);b[o+1]=uint8_t(v);}
void putbe32(std::vector<uint8_t>& b,size_t o,uint32_t v){for(int i=0;i<4;++i)b[o+i]=uint8_t(v>>(24-8*i));}
void putbe64(std::vector<uint8_t>& b,size_t o,uint64_t v){for(int i=0;i<8;++i)b[o+i]=uint8_t(v>>(56-8*i));}
std::vector<uint8_t> fixture(bool encrypted=false) {
    constexpr size_t tmd_size=0x140+0xc4+64*0x24+0x30;
    constexpr size_t tmd_off=0x20c0, content_off=(tmd_off+tmd_size+63)&~size_t(63);
    std::vector<uint8_t> b((content_off+3+63)&~size_t(63));
    put32(b,0,0x2020); put32(b,8,1); put32(b,12,3); put32(b,16,tmd_size); put64(b,24,3); b[0x20]=0x80;
    putbe32(b,tmd_off,0x00010004);
    const size_t head=tmd_off+0x140;
    putbe16(b,head+0x9e,1);
    const size_t chunk=head+0xc4+64*0x24;
    putbe16(b,chunk+6,encrypted?1:0); putbe64(b,chunk+8,3);
    const uint8_t digest[32]={0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad};
    for(int i=0;i<32;++i)b[chunk+16+i]=digest[i];
    b[content_off]='a';b[content_off+1]='b';b[content_off+2]='c';
    return b;
}
}

int main(int argc, char** argv) {
    std::vector<uint8_t> out;
    if (argc == 2) {
        std::ifstream in(argv[1], std::ios::binary);
        const std::vector<uint8_t> file{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        const std::string err = kq9e::cia_extract_rom(file, out, 14496768, 14496768);
        if (!err.empty()) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        auto raw = ntr::sha1(out);
        auto normalized = out;
        if (normalized.size() >= 0x4800) std::fill(normalized.begin()+0x4000, normalized.begin()+0x4800, 0);
        auto identity = ntr::sha1(normalized);
        auto print_hash=[](const ntr::Sha1Digest& h) { for(uint8_t b:h) std::printf("%02x",b); std::printf("\n"); };
        std::printf("extracted %zu bytes; raw SHA-1 ", out.size()); print_hash(raw);
        std::printf("secure-area-normalized SHA-1 "); print_hash(identity);
        return 0;
    }
    auto good=fixture();
    const auto good_err=kq9e::cia_extract_rom(good,out,3,3);
    if(!good_err.empty()) std::fprintf(stderr,"%s\n",good_err.c_str());
    if(!good_err.empty()){std::fprintf(stderr,"good_err not empty\n");return 1;}
    if(!(out==std::vector<uint8_t>{'a','b','c'})){std::fprintf(stderr,"out mismatch\n");return 2;}
    auto damaged=good; damaged[damaged.size()-64]^=1;
    if(!(kq9e::cia_extract_rom(damaged,out,3,3)=="This CIA is damaged.")){std::fprintf(stderr,"damaged mismatch\n");return 3;}
    auto encrypted=fixture(true);
    if(!(kq9e::cia_extract_rom(encrypted,out,3,3).find("content is encrypted")!=std::string::npos)){std::fprintf(stderr,"encrypted mismatch\n");return 4;}
    auto truncated=good; truncated.pop_back();
    if(kq9e::cia_extract_rom(truncated,out,3,3).empty()){std::fprintf(stderr,"truncated accepted\n");return 5;}
    auto oversized=good; put32(oversized,8,0xffffffff);
    if(kq9e::cia_extract_rom(oversized,out,3,3).empty()){std::fprintf(stderr,"oversized accepted\n");return 6;}
    auto overflow=good; put64(overflow,24,UINT64_MAX);
    if(kq9e::cia_extract_rom(overflow,out,3,3).empty()){std::fprintf(stderr,"overflow accepted\n");return 7;}
    auto plain=std::vector<uint8_t>{1,2,3};
    if(!(kq9e::cia_extract_rom(plain,out,3,3).empty() && out==plain)){std::fprintf(stderr,"plain mismatch\n");return 8;}
    return 0;
}
