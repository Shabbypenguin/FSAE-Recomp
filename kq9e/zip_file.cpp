#include "zip_file.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// ---- vendored inflate (Mark Adler, puff.c/puff.h, zlib licence) -----------
// Inlined here so this single translation unit compiles on every target
// (Windows CMake, Linux CMake, PS5 build) without an extra source file.
// Original: https://github.com/madler/zlib/blob/master/contrib/puff/puff.c
// Licence text: see third_party/puff/puff.h and NOTICE.md.
extern "C" {
#include <setjmp.h>
#define local static
#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define MAXCODES (MAXLCODES + MAXDCODES)
#define FIXLCODES 288
struct puff_state {
    unsigned char* out;
    unsigned long outlen;
    unsigned long outcnt;
    const unsigned char* in;
    unsigned long inlen;
    unsigned long incnt;
    int bitbuf;
    int bitcnt;
    jmp_buf env;
};
static int puff_bits(struct puff_state* s, int need) {
    long val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->incnt == s->inlen) longjmp(s->env, 1);
        val |= (long)(s->in[s->incnt++]) << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = (int)(val >> need);
    s->bitcnt -= need;
    return (int)(val & ((1L << need) - 1));
}
static int puff_stored(struct puff_state* s) {
    unsigned len;
    s->bitbuf = 0; s->bitcnt = 0;
    if (s->incnt + 4 > s->inlen) return 2;
    len = s->in[s->incnt++];
    len |= s->in[s->incnt++] << 8;
    if (s->in[s->incnt++] != (~len & 0xff) || s->in[s->incnt++] != ((~len >> 8) & 0xff)) return -2;
    if (s->incnt + len > s->inlen) return 2;
    if (s->out) {
        if (s->outcnt + len > s->outlen) return 1;
        while (len--) s->out[s->outcnt++] = s->in[s->incnt++];
    } else {
        s->outcnt += len; s->incnt += len;
    }
    return 0;
}
struct puff_huff { short* count; short* symbol; };
static int puff_decode(struct puff_state* s, const struct puff_huff* h) {
    int len, code, first, count, index, bitbuf, left;
    short* next;
    bitbuf = s->bitbuf; left = s->bitcnt; code = first = index = 0; len = 1;
    next = h->count + 1;
    while (1) {
        while (left--) {
            code |= bitbuf & 1; bitbuf >>= 1;
            count = *next++;
            if (code - count < first) {
                s->bitbuf = bitbuf; s->bitcnt = (s->bitcnt - len) & 7;
                return h->symbol[index + (code - first)];
            }
            index += count; first += count; first <<= 1; code <<= 1; len++;
        }
        left = (MAXBITS + 1) - len;
        if (left == 0) break;
        if (s->incnt == s->inlen) longjmp(s->env, 1);
        bitbuf = s->in[s->incnt++];
        if (left > 8) left = 8;
    }
    return -10;
}
static int puff_construct(struct puff_huff* h, const short* length, int n) {
    int symbol, len, left; short offs[MAXBITS + 1];
    for (len = 0; len <= MAXBITS; len++) h->count[len] = 0;
    for (symbol = 0; symbol < n; symbol++) (h->count[length[symbol]])++;
    if (h->count[0] == n) return 0;
    left = 1;
    for (len = 1; len <= MAXBITS; len++) {
        left <<= 1; left -= h->count[len];
        if (left < 0) return left;
    }
    offs[1] = 0;
    for (len = 1; len < MAXBITS; len++) offs[len + 1] = offs[len] + h->count[len];
    for (symbol = 0; symbol < n; symbol++)
        if (length[symbol] != 0) h->symbol[offs[length[symbol]]++] = symbol;
    return left;
}
static int puff_codes(struct puff_state* s, const struct puff_huff* lencode, const struct puff_huff* distcode) {
    int symbol, len; unsigned dist;
    static const short lens[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const short lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const short dists[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static const short dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
    do {
        symbol = puff_decode(s, lencode);
        if (symbol < 0) return symbol;
        if (symbol < 256) {
            if (s->out) {
                if (s->outcnt == s->outlen) return 1;
                s->out[s->outcnt] = (unsigned char)symbol;
            }
            s->outcnt++;
        } else if (symbol > 256) {
            symbol -= 257;
            if (symbol >= 29) return -10;
            len = lens[symbol] + puff_bits(s, lext[symbol]);
            symbol = puff_decode(s, distcode);
            if (symbol < 0) return symbol;
            dist = (unsigned)(dists[symbol] + puff_bits(s, dext[symbol]));
            if (dist > s->outcnt) return -11;
            if (s->out) {
                if (s->outcnt + (unsigned)len > s->outlen) return 1;
                while (len--) { s->out[s->outcnt] = s->out[s->outcnt - dist]; s->outcnt++; }
            } else {
                s->outcnt += len;
            }
        }
    } while (symbol != 256);
    return 0;
}
static int puff_fixed(struct puff_state* s) {
    static int virgin = 1;
    static short lencnt[MAXBITS + 1], lensym[FIXLCODES];
    static short distcnt[MAXBITS + 1], distsym[MAXDCODES];
    static struct puff_huff lencode, distcode;
    if (virgin) {
        int symbol; short lengths[FIXLCODES];
        lencode.count = lencnt; lencode.symbol = lensym;
        distcode.count = distcnt; distcode.symbol = distsym;
        for (symbol = 0; symbol < 144; symbol++) lengths[symbol] = 8;
        for (; symbol < 256; symbol++) lengths[symbol] = 9;
        for (; symbol < 280; symbol++) lengths[symbol] = 7;
        for (; symbol < FIXLCODES; symbol++) lengths[symbol] = 8;
        puff_construct(&lencode, lengths, FIXLCODES);
        for (symbol = 0; symbol < MAXDCODES; symbol++) lengths[symbol] = 5;
        puff_construct(&distcode, lengths, MAXDCODES);
        virgin = 0;
    }
    return puff_codes(s, &lencode, &distcode);
}
static int puff_dynamic(struct puff_state* s) {
    int nlen, ndist, ncode, index, err;
    short lengths[MAXCODES];
    short lencnt[MAXBITS + 1], lensym[MAXLCODES];
    short distcnt[MAXBITS + 1], distsym[MAXDCODES];
    struct puff_huff lencode, distcode;
    static const short order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    lencode.count = lencnt; lencode.symbol = lensym;
    distcode.count = distcnt; distcode.symbol = distsym;
    nlen = puff_bits(s, 5) + 257;
    ndist = puff_bits(s, 5) + 1;
    ncode = puff_bits(s, 4) + 4;
    if (nlen > MAXLCODES || ndist > MAXDCODES) return -3;
    for (index = 0; index < ncode; index++) lengths[order[index]] = (short)puff_bits(s, 3);
    for (; index < 19; index++) lengths[order[index]] = 0;
    err = puff_construct(&lencode, lengths, 19);
    if (err != 0) return -4;
    index = 0;
    while (index < nlen + ndist) {
        int sym = puff_decode(s, &lencode);
        int len2 = 0, run;
        if (sym < 0) return sym;
        if (sym < 16) {
            lengths[index++] = (short)sym;
        } else {
            if (sym == 16) {
                if (index == 0) return -5;
                len2 = lengths[index - 1];
                run = 3 + puff_bits(s, 2);
            } else if (sym == 17) {
                run = 3 + puff_bits(s, 3);
            } else {
                run = 11 + puff_bits(s, 7);
            }
            if (index + run > nlen + ndist) return -6;
            while (run--) lengths[index++] = (short)len2;
        }
    }
    if (lengths[256] == 0) return -9;
    err = puff_construct(&lencode, lengths, nlen);
    if (err && (err < 0 || nlen != lencode.count[0] + lencode.count[1])) return -7;
    err = puff_construct(&distcode, lengths + nlen, ndist);
    if (err && (err < 0 || ndist != distcode.count[0] + distcode.count[1])) return -8;
    return puff_codes(s, &lencode, &distcode);
}
static int puff_inflate(unsigned char* dest, unsigned long* destlen, const unsigned char* source, unsigned long* sourcelen) {
    struct puff_state s; int last, type, err;
    s.out = dest; s.outlen = *destlen; s.outcnt = 0;
    s.in = source; s.inlen = *sourcelen; s.incnt = 0; s.bitbuf = 0; s.bitcnt = 0;
    if (setjmp(s.env) != 0) err = 2;
    else {
        do {
            last = puff_bits(&s, 1);
            type = puff_bits(&s, 2);
            err = type == 0 ? puff_stored(&s) : (type == 1 ? puff_fixed(&s) : (type == 2 ? puff_dynamic(&s) : -1));
            if (err != 0) break;
        } while (!last);
    }
    if (err <= 0) { *destlen = s.outcnt; *sourcelen = s.incnt; }
    return err;
}
}  // extern "C"

namespace kq9e {

namespace {
uint16_t le16(const uint8_t* p) { return uint16_t(p[0]) | uint16_t(p[1]) << 8; }
uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

uint32_t crc32_calc(const uint8_t* data, size_t size) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (-(int)(crc & 1)));
    }
    return crc ^ 0xFFFFFFFFu;
}

constexpr size_t kMaxEntryBytes = 32u * 1024u * 1024u;
constexpr size_t kMaxTotalBytes = 64u * 1024u * 1024u;
constexpr size_t kMaxEntries = 10000;
}  // namespace

std::string zip_extract_all(const std::vector<uint8_t>& archive, std::vector<ZipEntry>& out) {
    out.clear();
    if (archive.size() < 22) return "Not a ZIP archive.";

    // Find End of Central Directory record.
    size_t eocd = (size_t)-1;
    size_t lo = (archive.size() >= 22 + 65535) ? (archive.size() - 22 - 65535) : 0;
    for (size_t i = archive.size() - 22; ; --i) {
        if (le32(archive.data() + i) == 0x06054b50u) {
            const uint16_t clen = le16(archive.data() + i + 20);
            if ((size_t)i + 22 + clen <= archive.size()) { eocd = i; break; }
        }
        if (i == lo) break;
    }
    if (eocd == (size_t)-1) return "Not a ZIP archive.";

    const uint16_t disk_num = le16(archive.data() + eocd + 4);
    const uint16_t cd_disk = le16(archive.data() + eocd + 6);
    const uint16_t entries_on_disk = le16(archive.data() + eocd + 8);
    const uint16_t num_entries = le16(archive.data() + eocd + 10);
    const uint32_t cd_size = le32(archive.data() + eocd + 12);
    const uint32_t cd_off = le32(archive.data() + eocd + 16);
    const uint16_t comment_len = le16(archive.data() + eocd + 20);
    if (disk_num != 0 || cd_disk != 0) return "ZIP multi-disk archives are not supported.";
    if (entries_on_disk != num_entries) return "ZIP central directory is damaged.";
    if (num_entries == 0xFFFFu || cd_off == 0xFFFFFFFFu || cd_size == 0xFFFFFFFFu) return "ZIP64 is not supported.";
    if (num_entries > kMaxEntries) return "Too many entries in ZIP archive.";
    if ((size_t)cd_off + cd_size > archive.size()) return "ZIP central directory is damaged.";
    if ((size_t)cd_off + cd_size > eocd) return "ZIP central directory is damaged.";
    if ((size_t)eocd + 22 + comment_len > archive.size()) return "ZIP central directory is damaged.";

    struct Meta { std::string name; uint16_t method; uint32_t crc; uint64_t csize; uint64_t usize; uint32_t local_off; bool is_dir; };
    std::vector<Meta> metas;
    metas.reserve(num_entries);
    size_t pos = cd_off;
    uint64_t total_declared = 0;
    for (uint16_t i = 0; i < num_entries; ++i) {
        if (pos + 46 > cd_off + cd_size) return "ZIP central directory is damaged.";
        if (pos + 46 > archive.size()) return "ZIP central directory is damaged.";
        if (le32(archive.data() + pos) != 0x02014b50u) return "ZIP central directory is damaged.";
        const uint16_t flags = le16(archive.data() + pos + 8);
        const uint16_t method = le16(archive.data() + pos + 10);
        const uint32_t crc = le32(archive.data() + pos + 16);
        const uint32_t csize = le32(archive.data() + pos + 20);
        const uint32_t usize = le32(archive.data() + pos + 24);
        const uint16_t name_len = le16(archive.data() + pos + 28);
        const uint16_t extra_len = le16(archive.data() + pos + 30);
        const uint16_t comment_len = le16(archive.data() + pos + 32);
        const uint32_t local_off = le32(archive.data() + pos + 42);
        if (flags & 0x1u) return "Encrypted ZIP entries are not supported.";
        if (name_len == 0) return "ZIP entry has no name.";
        if (pos + 46 + name_len + extra_len + comment_len > cd_off + cd_size) return "ZIP central directory is damaged.";
        if (pos + 46 + name_len + extra_len + comment_len > archive.size()) return "ZIP central directory is damaged.";
        std::string name(reinterpret_cast<const char*>(archive.data() + pos + 46), name_len);
        if (name.find('\0') != std::string::npos) return "ZIP entry name is invalid.";
        bool is_dir = (!name.empty() && name.back() == '/');
        if (method != 0 && method != 8) return "Unsupported ZIP compression method.";
        if (usize > kMaxEntryBytes) return "ZIP entry too large.";
        if (method == 0 && (uint64_t)csize != (uint64_t)usize) return "ZIP entry size mismatch.";
        if (!is_dir) {
            if (total_declared + usize > kMaxTotalBytes) return "ZIP archive too large.";
            total_declared += usize;
        }
        if (local_off >= (uint32_t)archive.size()) return "ZIP local header is damaged.";
        // reject local_off pointing into central directory
        if ((size_t)local_off >= cd_off && (size_t)local_off < cd_off + cd_size) return "ZIP local header is damaged.";
        Meta m{name, method, crc, csize, usize, local_off, is_dir};
        metas.push_back(m);
        pos += 46 + name_len + extra_len + comment_len;
        if (pos > cd_off + cd_size) return "ZIP central directory is damaged.";
    }

    size_t cumulative = 0;
    for (const auto& m : metas) {
        // read local header
        if ((size_t)m.local_off + 30 > archive.size()) return "ZIP local header is damaged.";
        if (le32(archive.data() + m.local_off) != 0x04034b50u) return "ZIP local header is damaged.";
        const uint16_t lflags = le16(archive.data() + m.local_off + 6);
        const uint16_t lmethod = le16(archive.data() + m.local_off + 8);
        const uint16_t lname_len = le16(archive.data() + m.local_off + 26);
        const uint16_t lextra_len = le16(archive.data() + m.local_off + 28);
        if (lflags & 0x1u) return "Encrypted ZIP entries are not supported.";
        if (lmethod != m.method) return "ZIP entry method mismatch.";
        size_t data_off = (size_t)m.local_off + 30 + lname_len + lextra_len;
        if (data_off > archive.size()) return "ZIP entry data is damaged.";
        if (m.csize > archive.size() - data_off) return "ZIP entry data is damaged.";
        if (data_off + m.csize > archive.size()) return "ZIP entry data is damaged.";

        ZipEntry e;
        e.name = m.name;
        e.is_dir = m.is_dir;
        if (m.is_dir) { out.push_back(e); continue; }

        if (cumulative + (size_t)m.usize > kMaxTotalBytes) return "ZIP archive too large.";
        cumulative += (size_t)m.usize;

        if (m.method == 0) {
            if (m.csize != m.usize) return "ZIP entry size mismatch.";
            if (m.usize > kMaxEntryBytes) return "ZIP entry too large.";
            e.data.assign(archive.data() + data_off, archive.data() + data_off + m.csize);
        } else if (m.method == 8) {
            if (m.usize > kMaxEntryBytes) return "ZIP entry too large.";
            e.data.resize((size_t)m.usize);
            unsigned long destlen = (unsigned long)m.usize;
            unsigned long sourcelen = (unsigned long)m.csize;
            const unsigned char* src = archive.data() + data_off;
            unsigned char* dst = m.usize == 0 ? nullptr : e.data.data();
            int rc = puff_inflate(dst, &destlen, src, &sourcelen);
            if (rc != 0) return "ZIP entry decompression failed.";
            if (destlen != m.usize) return "ZIP entry size mismatch.";
        } else {
            return "Unsupported ZIP compression method.";
        }

        uint32_t c = crc32_calc(e.data.data(), e.data.size());
        if (c != m.crc) return "ZIP entry CRC mismatch.";
        out.push_back(std::move(e));
    }
    return {};
}

}  // namespace kq9e