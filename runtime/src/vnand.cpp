// Virtual DSi NAND (eMMC) for DSiWare titles: no NAND dump or console keys.
//
// A real DSi keeps an installed DSiWare title on its eMMC as
//   nand:/title/000300tt/gggggggg/content/00000000.app   (the SRL)
//   nand:/title/000300tt/gggggggg/data/public.sav        (FAT12 save image)
// inside a FAT16 partition, AES-CTR encrypted with a console-unique key. This builds that eMMC on the fly: MBR and
// FAT16 metadata in memory, file contents from the title's ROM image and its save, every sector encrypted as it is
// read with a fixed made-up console ID/CID. melonDS reads it through the no$gba footer like a dumped NAND, and the
// game's ARM7 driver and melonDS's AES engine decrypt it as they would a real one. Writes to public.sav go to the
// save (handed to the host); other writes (directory timestamps) last for the session.
//
// Geometry follows a retail DSi NAND (partition 1 at LBA 0x877, FAT16, 16 KiB clusters, 512 root entries,
// 52-sector FATs). Ported from the ndsrecomp Four Swords runner (dsi_vnand.cpp).
#include "vnand.hpp"

#include "ntr/aes.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

#include "dsi_swi.hpp"

extern "C" {
#include "third_party_aes/aes.h"
}

namespace ntr::vnand {

namespace {

constexpr uint32_t kSector = 512;
constexpr uint32_t kPartLba = 0x877;          // partition 1 start
constexpr uint32_t kPartSectors = 0x66F89;    // partition 1 size
constexpr uint32_t kSpc = 32;                 // sectors per cluster (16 KiB)
constexpr uint32_t kClusterBytes = kSpc * kSector;
constexpr uint32_t kFatSectors = 52;
constexpr uint32_t kRootEntries = 512;
constexpr uint32_t kFatLba = 1, kRootLba = kFatLba + 2 * kFatSectors;            // relative to partition
constexpr uint32_t kDataLba = kRootLba + kRootEntries * 32 / kSector;             // 137
constexpr uint64_t kTotalBytes = 0x0F000000ull;                                   // ~240 MiB device

// Made-up identity (not any real console). The CID layout matches the
// no$gba footer / CMD2 response bytes used for the IV (SHA-1 of CID).
constexpr uint64_t kConsoleId = 0x08A1234500000001ull;
const uint8_t kCid[16] = {0x52, 0x46, 0x53, 0x52, 0x45, 0x43, 0x4F, 0x4D,
                          0x50, 0x00, 0x00, 0x00, 0x01, 0x10, 0x15, 0x00};

struct VNand {
    bool active = false;
    std::vector<uint8_t> app;            // title SRL
    std::vector<uint8_t> save;           // FAT12 save image (public.sav)
    std::vector<uint8_t> fat;            // FAT16, kFatSectors * 512
    std::vector<uint8_t> root;           // root directory, 32 sectors
    std::map<uint32_t, std::vector<uint8_t>> dirs;    // cluster -> 16 KiB directory
    std::map<uint32_t, std::vector<uint8_t>> overlay; // lba -> written sector (metadata, session only)
    uint32_t app_c0 = 0, app_n = 0, save_c0 = 0, save_n = 0;
    uint8_t mbr[kSector] = {}, vbr[kSector] = {};
    uint8_t key[16] = {};   // AES key bytes
    uint8_t iv[16] = {};    // big-endian counter base
    bool dirty = false;
    uint64_t save_gen = 0;
    bool stats_enabled = false;
    Stats stats{};
};
VNand g;

Region classify_lba(uint32_t lba) noexcept {
    if (lba == 0) return Region::Mbr;
    if (lba < kPartLba) return Region::BootGap;
    if (lba >= kPartLba + kPartSectors) return Region::Other;
    const uint32_t rel = lba - kPartLba;
    if (rel == 0) return Region::Vbr;
    if (rel >= kFatLba && rel < kRootLba) return Region::Fat;
    if (rel >= kRootLba && rel < kDataLba) return Region::Root;
    const uint32_t cl = 2 + (rel - kDataLba) / kSpc;
    if (g.dirs.find(cl) != g.dirs.end()) return Region::Dir;
    if (cl >= g.save_c0 && cl < g.save_c0 + g.save_n) return Region::Save;
    if (cl >= g.app_c0 && cl < g.app_c0 + g.app_n) return Region::App;
    return Region::Other;
}

void scramble(const uint8_t kx[16], const uint8_t ky[16], uint8_t out_le[16]) {
    // normal = ROL128((X ^ Y) + C, 42), all little-endian.
    static const uint8_t c[16] = {0x79, 0x3E, 0x4F, 0x1A, 0x5F, 0x0F, 0x68, 0x2A,
                                  0x58, 0x02, 0x59, 0x29, 0x4E, 0xFB, 0xFE, 0xFF};
    uint8_t t[16];
    uint32_t carry = 0;
    for (int i = 0; i < 16; ++i) {
        const uint32_t r = uint32_t(kx[i] ^ ky[i]) + c[i] + carry;
        t[i] = uint8_t(r); carry = r >> 8;
    }
    for (int i = 0; i < 16; ++i) {   // rotate left by 42 = 5 bytes + 2 bits
        const int src = (i - 5) & 15, src2 = (i - 6) & 15;
        out_le[i] = uint8_t((t[src] << 2) | (t[src2] >> 6));
    }
}

// DSi-style AES-CTR (shared with modcrypt): keystream bytes are applied in reversed order within each 16-byte
// block; the counter is big-endian.
void ctr_xcrypt(const uint8_t key[16], const uint8_t ctr_be[16], uint64_t block_index,
                        uint8_t* data, size_t n) {
    AES_ctx ctx;
    AES_init_ctx(&ctx, key);
    uint8_t ctr[16];
    std::memcpy(ctr, ctr_be, 16);
    // ctr += block_index
    uint64_t add = block_index;
    for (int i = 15; i >= 0 && add; --i) {
        const uint64_t s = uint64_t(ctr[i]) + (add & 0xFF);
        ctr[i] = uint8_t(s);
        add = (add >> 8) + (s >> 8);
    }
    for (size_t off = 0; off + 16 <= n; off += 16) {
        uint8_t ks[16];
        std::memcpy(ks, ctr, 16);
        AES_ECB_encrypt(&ctx, ks);
        for (int i = 0; i < 16; ++i) data[off + i] ^= ks[15 - i];
        for (int i = 15; i >= 0; --i) if (++ctr[i]) break;
    }
}

// Derive a tiny-AES key from DSi KeyX/KeyY (little-endian register order).
void key_from_xy(const uint8_t kx[16], const uint8_t ky[16], uint8_t key[16]) {
    uint8_t le[16];
    scramble(kx, ky, le);
    for (int i = 0; i < 16; ++i) key[i] = le[15 - i];
}

void put16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i)); }

void dirent(uint8_t* e, const char* name83, uint8_t attr, uint32_t cluster, uint32_t size, uint8_t nt_case) {
    std::memcpy(e, name83, 11);
    e[11] = attr;
    e[12] = nt_case;   // 0x08 = lowercase base name, 0x10 = lowercase extension
    put16(e + 14, 0x6000); put16(e + 16, 0x4A8C);  // fixed timestamp
    put16(e + 18, 0x4A8C); put16(e + 22, 0x6000); put16(e + 24, 0x4A8C);
    put16(e + 20, uint16_t(cluster >> 16)); put16(e + 26, uint16_t(cluster));
    put32(e + 28, size);
}

std::vector<uint8_t>& new_dir(uint32_t cluster, uint32_t parent) {
    auto& d = g.dirs[cluster];
    d.assign(kClusterBytes, 0);
    dirent(d.data(), ".          ", 0x10, cluster, 0, 0);
    dirent(d.data() + 32, "..         ", 0x10, parent, 0, 0);
    return d;
}

void fat_set(uint32_t c, uint16_t v) { put16(g.fat.data() + c * 2, v); }
void fat_chain(uint32_t c0, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) fat_set(c0 + i, i + 1 < n ? uint16_t(c0 + i + 1) : 0xFFFF);
}

bool valid_save_size(uint32_t size) noexcept {
    // Needs room for BPB (sector 0), both FAT12 copies (sectors 1..2), and at least one more sector;
    // must be sector-aligned and fit in the 16-bit BPB sector count field (<= 0xFFFF * 512 B).
    constexpr uint32_t kMinSaveBytes = 4u * kSector;
    constexpr uint32_t kMaxSaveBytes = 0xFFFFu * kSector;
    return size >= kMinSaveBytes && size <= kMaxSaveBytes && (size % kSector) == 0;
}

std::vector<uint8_t> blank_save(uint32_t size) {
    if (!valid_save_size(size)) return {};
    // Same BPB a retail installer writes (observed on a real NAND), empty root.
    std::vector<uint8_t> s(size, 0);
    static const uint8_t bpb[0x3E] = {
        0xE9, 0x00, 0x00, 'M', 'S', 'W', 'I', 'N', '4', '.', '1', 0x00, 0x02, 0x01, 0x01, 0x00,
        0x02, 0x20, 0x00, 0x00, 0x00, 0xF8, 0x01, 0x00, 0x03, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x29, 0x78, 0x56, 0x34, 0x12, 'V', 'O', 'L', 'U', 'M',
        'E', 'L', 'A', 'B', 'E', 'L', 'F', 'A', 'T', '1', '2', ' ', ' ', ' '};
    std::memcpy(s.data(), bpb, sizeof bpb);
    const uint32_t sectors = size / kSector;
    put16(s.data() + 0x13, uint16_t(sectors));
    s[0x1FE] = 0x55; s[0x1FF] = 0xAA;
    for (uint32_t f = 0; f < 2; ++f) {   // FAT12 media descriptor entries
        uint8_t* fat = s.data() + (1 + f) * kSector;
        fat[0] = 0xF8; fat[1] = 0xFF; fat[2] = 0xFF;
    }
    return s;
}

// Plaintext of one sector (before encryption).
void plain_sector(uint32_t lba, uint8_t* out) {
    std::memset(out, 0, kSector);
    if (auto it = g.overlay.find(lba); it != g.overlay.end()) { std::memcpy(out, it->second.data(), kSector); return; }
    if (lba == 0) { std::memcpy(out, g.mbr, kSector); return; }
    if (lba < kPartLba || lba >= kPartLba + kPartSectors) return;
    const uint32_t rel = lba - kPartLba;
    if (rel == 0) { std::memcpy(out, g.vbr, kSector); return; }
    if (rel >= kFatLba && rel < kRootLba) {
        const uint32_t s = (rel - kFatLba) % kFatSectors;
        std::memcpy(out, g.fat.data() + s * kSector, kSector);
        return;
    }
    if (rel >= kRootLba && rel < kDataLba) { std::memcpy(out, g.root.data() + (rel - kRootLba) * kSector, kSector); return; }
    const uint32_t cl = 2 + (rel - kDataLba) / kSpc, off = ((rel - kDataLba) % kSpc) * kSector;
    if (auto it = g.dirs.find(cl); it != g.dirs.end()) { std::memcpy(out, it->second.data() + off, kSector); return; }
    if (cl >= g.save_c0 && cl < g.save_c0 + g.save_n) {
        const uint64_t o = uint64_t(cl - g.save_c0) * kClusterBytes + off;
        if (o < g.save.size()) std::memcpy(out, g.save.data() + o, std::min<uint64_t>(kSector, g.save.size() - o));
        return;
    }
    if (cl >= g.app_c0 && cl < g.app_c0 + g.app_n) {
        const uint64_t o = uint64_t(cl - g.app_c0) * kClusterBytes + off;
        if (o < g.app.size()) std::memcpy(out, g.app.data() + o, std::min<uint64_t>(kSector, g.app.size() - o));
    }
}

}  // namespace

bool init(const std::vector<uint8_t>& rom, std::vector<uint8_t> save) {
    if (rom.size() < 0x1000 || !(rom[0x12] & 0x02)) return false;
    auto rd32 = [&](uint32_t o) { return uint32_t(rom[o]) | uint32_t(rom[o + 1]) << 8 | uint32_t(rom[o + 2]) << 16 | uint32_t(rom[o + 3]) << 24; };
    const uint32_t tid_lo = rd32(0x230), tid_hi = rd32(0x234), pub_size = rd32(0x238);
    g.app = rom;

    // Save image: load, or create a formatted blank one.
    g.save.clear();
    if (pub_size) {
        if (!valid_save_size(pub_size)) return false;
        if (save.size() == pub_size) {
            g.save = std::move(save);
        } else {
            g.save = blank_save(pub_size);
            if (g.save.empty()) return false;
            g.dirty = true;  // hand the formatted save to the host
            g.stats.blank_save_created = true;
        }
    }

    // Keys: same derivation the ARM7 uses for a real console (slot 3).
    uint8_t kx[16], ky[16];
    const uint32_t lo = uint32_t(kConsoleId), hi = uint32_t(kConsoleId >> 32);
    put32(kx, lo); put32(kx + 4, lo ^ 0x24EE6906u); put32(kx + 8, hi ^ 0xE65B601Du); put32(kx + 12, hi);
    put32(ky, 0x0AB9DC76u); put32(ky + 4, 0xBD4DC4D3u); put32(ky + 8, 0x202DDD1Du); put32(ky + 12, 0xE1A00005u);
    key_from_xy(kx, ky, g.key);
    uint8_t h[20];
    dsi::sha1(kCid, 16, h);
    for (int i = 0; i < 16; ++i) g.iv[i] = h[15 - i];

    // MBR (partition 1 only; partition 2 "photo" is not provided).
    std::memset(g.mbr, 0, sizeof g.mbr);
    static const uint8_t p1[16] = {0x00, 0x03, 0x18, 0x04, 0x06, 0x0F, 0xE0, 0x3B, 0x77, 0x08, 0x00, 0x00, 0x89, 0x6F, 0x06, 0x00};
    std::memcpy(g.mbr + 0x1BE, p1, 16);
    g.mbr[0x1FE] = 0x55; g.mbr[0x1FF] = 0xAA;
    // VBR (retail parameters).
    static const uint8_t vbr[0x3E] = {
        0xE9, 0x00, 0x00, 'T', 'W', 'L', ' ', ' ', ' ', ' ', ' ', 0x00, 0x02, 0x20, 0x01, 0x00,
        0x02, 0x00, 0x02, 0x00, 0x00, 0xF8, 0x34, 0x00, 0x20, 0x00, 0x10, 0x00, 0x77, 0x08, 0x00, 0x00,
        0x89, 0x6F, 0x06, 0x00, 0x00, 0x00, 0x29, 0x78, 0x56, 0x34, 0x12, ' ', ' ', ' ', ' ', ' ',
        ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
    std::memset(g.vbr, 0, sizeof g.vbr);
    std::memcpy(g.vbr, vbr, sizeof vbr);
    g.vbr[0x1FE] = 0x55; g.vbr[0x1FF] = 0xAA;

    // Directory tree and FAT.
    g.fat.assign(kFatSectors * kSector, 0);
    fat_set(0, 0xFFF8); fat_set(1, 0xFFFF);
    g.root.assign(kRootEntries * 32, 0);
    g.dirs.clear(); g.overlay.clear();
    char hi8[9], lo8[9];
    std::snprintf(hi8, sizeof hi8, "%08X", tid_hi);
    std::snprintf(lo8, sizeof lo8, "%08X", tid_lo);
    auto name83 = [](const char* base, const char* ext) {
        std::string n(base); n.resize(8, ' '); std::string e(ext); e.resize(3, ' '); return n + e;
    };
    const uint32_t c_title = 2, c_type = 3, c_tid = 4, c_content = 5, c_data = 6, c_shared1 = 7;
    g.save_c0 = 8;
    g.save_n = pub_size ? (pub_size + kClusterBytes - 1) / kClusterBytes : 0;
    const uint64_t app_n64 = (uint64_t(g.app.size()) + kClusterBytes - 1) / kClusterBytes;
    const uint64_t total_clusters = uint64_t(g.save_c0) + g.save_n + app_n64;
    if (total_clusters >= kFatSectors * kSector / 2) return false;
    g.app_c0 = g.save_c0 + g.save_n;
    g.app_n = uint32_t(app_n64);
    dirent(g.root.data(), name83("TITLE", "").c_str(), 0x10, c_title, 0, 0x08);
    dirent(g.root.data() + 32, name83("SHARED1", "").c_str(), 0x10, c_shared1, 0, 0x08);
    dirent(new_dir(c_title, 0).data() + 64, name83(hi8, "").c_str(), 0x10, c_type, 0, 0x08);
    dirent(new_dir(c_type, c_title).data() + 64, name83(lo8, "").c_str(), 0x10, c_tid, 0, 0x08);
    auto& tdir = new_dir(c_tid, c_type);
    dirent(tdir.data() + 64, name83("CONTENT", "").c_str(), 0x10, c_content, 0, 0x08);
    dirent(tdir.data() + 96, name83("DATA", "").c_str(), 0x10, c_data, 0, 0x08);
    dirent(new_dir(c_content, c_tid).data() + 64, name83("00000000", "APP").c_str(), 0x20, g.app_c0, uint32_t(g.app.size()), 0x18);
    auto& ddir = new_dir(c_data, c_tid);
    if (pub_size) dirent(ddir.data() + 64, name83("PUBLIC", "SAV").c_str(), 0x20, g.save_c0, pub_size, 0x18);
    new_dir(c_shared1, 0);
    for (uint32_t c : {c_title, c_type, c_tid, c_content, c_data, c_shared1}) fat_set(c, 0xFFFF);
    if (g.save_n) fat_chain(g.save_c0, g.save_n);
    fat_chain(g.app_c0, g.app_n);

    g.active = true;
    g.stats.save_c0 = g.save_c0;
    g.stats.save_n = g.save_n;
    g.stats.app_c0 = g.app_c0;
    g.stats.app_n = g.app_n;
    g.stats.save_size = g.save.size();
    g.stats.app_size = g.app.size();
    std::fprintf(stderr, "[vnand] virtual NAND: title %s/%s, app %zu bytes, save %zu bytes\n", hi8, lo8, g.app.size(), g.save.size());
    return true;
}


namespace {

constexpr uint64_t kFooterSize = 0x40;

void footer(uint8_t out[kFooterSize]) {
    std::memset(out, 0, kFooterSize);
    std::memcpy(out, "DSi eMMC CID/CPU", 16);
    std::memcpy(out + 16, kCid, 16);
    for (int i = 0; i < 8; ++i) out[32 + i] = uint8_t(kConsoleId >> (8 * i));
}

// As on a console, only the MBR and the partitions are encrypted with the NAND key; the boot area between them
// (boot1/boot2, here empty: its header says zero-sized binaries) is stored as it is.
bool encrypted(uint32_t lba) { return lba == 0 || lba >= kPartLba; }

// Whole sector `lba` as the eMMC returns it.
void read_sector(uint32_t lba, uint8_t* out) {
    if (static const bool trace = std::getenv("NTR_VNAND_LOG") != nullptr; trace) {
        static uint32_t run_start = ~0u, run_end = ~0u;
        if (lba != run_end) {
            if (run_start != ~0u) std::fprintf(stderr, "[vnand] read lba %u..%u\n", run_start, run_end - 1);
            run_start = lba;
        }
        run_end = lba + 1;
    }
    if (g.stats_enabled) {
        const bool ov = (g.overlay.find(lba) != g.overlay.end());
        if (ov) ++g.stats.read_overlay_hits;
        ++g.stats.read_sectors[static_cast<unsigned>(ov ? Region::Overlay : classify_lba(lba))];
    }
    plain_sector(lba, out);
    if (encrypted(lba)) ctr_xcrypt(g.key, g.iv, uint64_t(lba) * kSector / 16, out, kSector);
}

void write_sector(uint32_t lba, const uint8_t* in) {
    uint8_t p[kSector];
    std::memcpy(p, in, kSector);
    if (encrypted(lba)) ctr_xcrypt(g.key, g.iv, uint64_t(lba) * kSector / 16, p, kSector);  // decrypt (CTR is symmetric)
    if (lba >= kPartLba + kDataLba && lba < kPartLba + kPartSectors && g.save_n) {
        const uint32_t rel = lba - kPartLba;
        const uint32_t cl = 2 + (rel - kDataLba) / kSpc, off = ((rel - kDataLba) % kSpc) * kSector;
        if (cl >= g.save_c0 && cl < g.save_c0 + g.save_n) {
            if (g.stats_enabled) ++g.stats.write_sectors[static_cast<unsigned>(Region::Save)];
            const uint64_t o = uint64_t(cl - g.save_c0) * kClusterBytes + off;
            if (o < g.save.size()) {
                std::memcpy(g.save.data() + o, p, std::min<uint64_t>(kSector, g.save.size() - o));
                g.dirty = true;
                ++g.save_gen;
            }
            return;
        }
    }
    if (g.stats_enabled) ++g.stats.write_sectors[static_cast<unsigned>(classify_lba(lba))];
    g.overlay[lba].assign(p, p + kSector);
}

}  // namespace

bool modcrypt_decrypt(std::vector<uint8_t>& rom) {
    if (rom.size() < 0x1000 || !(rom[0x1C] & 0x02)) return false;
    if ((rom[0x1C] & 0x10) || (rom[0x1F] & 0x80)) return false;
    auto rd = [&](size_t o) {
        return uint32_t(rom[o]) | uint32_t(rom[o + 1]) << 8 | uint32_t(rom[o + 2]) << 16 | uint32_t(rom[o + 3]) << 24;
    };
    uint8_t kx[16] = {'N', 'i', 'n', 't', 'e', 'n', 'd', 'o', rom[0xC], rom[0xD], rom[0xE], rom[0xF], rom[0xF], rom[0xE], rom[0xD], rom[0xC]};
    uint8_t ky[16], key[16];
    std::memcpy(ky, &rom[0x350], 16);
    {
        // scramble (see common/src/modcrypt.cpp)
        static const uint8_t c[16] = {0x79, 0x3E, 0x4F, 0x1A, 0x5F, 0x0F, 0x68, 0x2A,
                                      0x58, 0x02, 0x59, 0x29, 0x4E, 0xFB, 0xFE, 0xFF};
        uint8_t t[16];
        uint32_t carry = 0;
        for (int i = 0; i < 16; ++i) {
            const uint32_t r = uint32_t(kx[i] ^ ky[i]) + c[i] + carry;
            t[i] = uint8_t(r); carry = r >> 8;
        }
        uint8_t le[16];
        for (int i = 0; i < 16; ++i) {
            const int src = (i - 5) & 15, src2 = (i - 6) & 15;
            le[i] = uint8_t((t[src] << 2) | (t[src2] >> 6));
        }
        for (int i = 0; i < 16; ++i) key[i] = le[15 - i];
    }
    std::array<uint8_t, 16> keyarr{};
    for (int i = 0; i < 16; ++i) keyarr[i] = key[i];
    ntr::Aes128 aes(keyarr);

    const struct {
        size_t area, iv;
    } areas[] = {{0x220, 0x300}, {0x228, 0x314}};
    for (const auto& a : areas) {
        const uint32_t off = rd(a.area);
        const uint32_t size = (rd(a.area + 4) + 15) & ~15u;
        if (!off || !size || uint64_t(off) + size > rom.size()) continue;
        uint8_t iv[16];
        for (int i = 0; i < 16; ++i) iv[i] = rom[a.iv + 15 - i];
        for (size_t b = 0; b + 16 <= size; b += 16) {
            uint8_t ctr[16];
            std::memcpy(ctr, iv, 16);
            uint64_t add = b / 16;
            for (int i = 15; i >= 0 && add; --i) {
                const uint64_t s = uint64_t(ctr[i]) + (add & 0xFF);
                ctr[i] = uint8_t(s);
                add = (add >> 8) + (s >> 8);
            }
            uint8_t ks[16];
            std::memcpy(ks, ctr, 16);
            aes.encrypt_block(ks, ks);
            for (int i = 0; i < 16; ++i) rom[off + b + i] ^= ks[15 - i];
        }
    }
    return true;
}

bool active() { return g.active; }
uint64_t size() { return kTotalBytes + kFooterSize; }

void read(uint64_t offset, uint8_t* out, uint64_t len) {
    if (g.stats_enabled) {
        ++g.stats.read_calls;
        g.stats.read_bytes += len;
    }
    while (len) {
        if (offset >= kTotalBytes) {
            if (g.stats_enabled) ++g.stats.read_sectors[static_cast<unsigned>(Region::Footer)];
            uint8_t f[kFooterSize];
            footer(f);
            const uint64_t o = offset - kTotalBytes;
            const uint64_t n = o < kFooterSize ? std::min(len, kFooterSize - o) : len;
            if (o < kFooterSize) std::memcpy(out, f + o, n);
            else std::memset(out, 0, n);
            out += n, offset += n, len -= n;
            continue;
        }
        uint8_t sec[kSector];
        read_sector(uint32_t(offset / kSector), sec);
        const uint64_t o = offset % kSector, n = std::min<uint64_t>(len, kSector - o);
        std::memcpy(out, sec + o, n);
        out += n, offset += n, len -= n;
    }
}

void write(uint64_t offset, const uint8_t* in, uint64_t len) {
    if (g.stats_enabled) {
        ++g.stats.write_calls;
        g.stats.write_bytes += len;
    }
    while (len && offset < kTotalBytes) {
        const uint32_t lba = uint32_t(offset / kSector);
        const uint64_t o = offset % kSector, n = std::min<uint64_t>(len, kSector - o);
        uint8_t sec[kSector];
        if (o || n < kSector) read_sector(lba, sec);  // partial: read-modify-write
        std::memcpy(sec + o, in, n);
        write_sector(lba, sec);
        in += n, offset += n, len -= n;
    }
}

bool save_dirty() { return g.dirty; }
uint64_t save_generation() { return g.save_gen; }
const std::vector<uint8_t>& save_image() { return g.save; }
void restore_save(const std::vector<uint8_t>& img, bool dirty) {
    g.save = img;
    g.dirty = dirty;
    ++g.save_gen;  // invalidate any in-flight commit_save() from the abandoned timeline
}
std::vector<uint8_t> take_save_pending(uint64_t* out_gen) {
    if (out_gen) *out_gen = g.save_gen;
    if (g.stats_enabled) {
        ++g.stats.save_take_calls;
        g.stats.save_bytes_taken += g.save.size();
    }
    return g.save;
}
bool commit_save(uint64_t gen) {
    if (g.save_gen != gen) return false;
    g.dirty = false;
    return true;
}
std::vector<uint8_t> take_save() {
    uint64_t gen = 0;
    std::vector<uint8_t> img = take_save_pending(&gen);
    commit_save(gen);
    return img;
}
std::map<uint32_t, std::vector<uint8_t>> save_overlay() {
    return g.overlay;
}
void restore_overlay(const std::map<uint32_t, std::vector<uint8_t>>& overlay) {
    g.overlay = overlay;
}

void set_stats_enabled(bool enabled) noexcept { g.stats_enabled = enabled; }
Stats get_stats() noexcept { return g.stats; }

}  // namespace ntr::vnand
