// [MODS] Synthetic unit tests for TWL NitroFS patching, BLZ/LZ11 codecs, and Stage A/C mod loading.
// Uses only constructed test fixtures (no game ROM data or console/game keys).
#include "ntr/rom.hpp"
#include "ntr/rom_patch.hpp"
#include "archive_patch.hpp"
#include "mods.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

#define CHECK(cond)                                                                           \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\n", __FILE__, __LINE__, #cond);    \
            std::abort();                                                                     \
        }                                                                                     \
    } while (0)

namespace {

void wr16(std::vector<uint8_t>& b, size_t o, uint16_t v) {
    b[o] = uint8_t(v);
    b[o + 1] = uint8_t(v >> 8);
}

void wr32(std::vector<uint8_t>& b, size_t o, uint32_t v) {
    b[o] = uint8_t(v);
    b[o + 1] = uint8_t(v >> 8);
    b[o + 2] = uint8_t(v >> 16);
    b[o + 3] = uint8_t(v >> 24);
}

uint32_t rd32(const std::vector<uint8_t>& b, size_t o) {
    return uint32_t(b[o]) | (uint32_t(b[o + 1]) << 8) | (uint32_t(b[o + 2]) << 16) | (uint32_t(b[o + 3]) << 24);
}

void test_hmac_sha1_rfc2202() {
    // RFC 2202 Test Case 1: key = 0x0b * 20, data = "Hi There"
    std::vector<uint8_t> key(20, 0x0B);
    const char* msg = "Hi There";
    const auto d = ntr::hmac_sha1(key, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(msg), 8));
    CHECK(ntr::to_hex(d) == "b617318655057264e28bc0b6fb378c8ef146be00");
}

void test_blz_and_lz11_roundtrip() {
    std::vector<uint8_t> sample(2048);
    for (size_t i = 0; i < sample.size(); i++) sample[i] = uint8_t((i * 7 + (i / 32)) & 0x3F);

    const auto blz = ntr::blz_compress(sample);
    CHECK(ntr::blz_decompress(blz) == sample);

    const auto lz11 = ntr::lz11_compress(sample);
    CHECK(ntr::lz11_decompress(lz11) == sample);
}

std::vector<uint8_t> make_synthetic_kmsg() {
    // Minimal synthetic KMSG with 2 entries (id=1, id=2) in slot 1 ("en_us").
    const std::string s1 = "\x7f\x00\x07\x00\x01\x00Hello!\x7f\x00\x00\x00";
    const std::string s2 = "World!\x7f\x00\x00\x00";
    const size_t base = 16 + 2 * 84;
    std::vector<uint8_t> out(base, 0);
    std::memcpy(out.data(), "KMSG", 4);
    wr32(out, 4, 1);
    wr32(out, 8, 2);
    wr32(out, 16, 1);
    wr32(out, 16 + 84, 2);

    const uint32_t o1 = uint32_t(out.size());
    out.insert(out.end(), s1.begin(), s1.end());
    wr32(out, 16 + 4 + 8, o1);
    wr32(out, 16 + 4 + 12, uint32_t(s1.size()));
    while (out.size() % 4 != 0) out.push_back(0);

    const uint32_t o2 = uint32_t(out.size());
    out.insert(out.end(), s2.begin(), s2.end());
    wr32(out, 16 + 84 + 4 + 8, o2);
    wr32(out, 16 + 84 + 4 + 12, uint32_t(s2.size()));
    while (out.size() % 4 != 0) out.push_back(0);
    return out;
}

std::vector<uint8_t> make_synthetic_narc() {
    // NARC with 2 files in BTNF: "alpha.bin", "beta.bin"
    std::vector<uint8_t> btnf = {
        0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,  // root dir: table @ 8, fid 0, 1 dir
        0x09, 'a','l','p','h','a','.','b','i','n',
        0x08, 'b','e','t','a','.','b','i','n',
        0x00, 0x00, 0x00
    };
    std::vector<uint8_t> f0 = {'A', 'A', 'A', 'A'};
    std::vector<uint8_t> f1 = {'B', 'B', 'B', 'B', 'B', 'B', 'B', 'B'};
    std::vector<uint8_t> btaf(4 + 16, 0);
    wr32(btaf, 0, 2);
    wr32(btaf, 4, 0); wr32(btaf, 8, 4);
    wr32(btaf, 12, 4); wr32(btaf, 16, 12);
    std::vector<uint8_t> gmif;
    gmif.insert(gmif.end(), f0.begin(), f0.end());
    gmif.insert(gmif.end(), f1.begin(), f1.end());

    const uint32_t total = uint32_t(16 + (8 + btaf.size()) + (8 + btnf.size()) + (8 + gmif.size()));
    std::vector<uint8_t> narc(16, 0);
    std::memcpy(narc.data(), "NARC", 4);
    wr16(narc, 4, 0xFFFE);
    wr16(narc, 6, 0x0100);
    wr32(narc, 8, total);
    wr16(narc, 12, 16);
    wr16(narc, 14, 3);
    auto app = [&](const char* tag, const std::vector<uint8_t>& body) {
        size_t o = narc.size();
        narc.resize(o + 8);
        std::memcpy(narc.data() + o, tag, 4);
        wr32(narc, o + 4, uint32_t(8 + body.size()));
        narc.insert(narc.end(), body.begin(), body.end());
    };
    app("BTAF", btaf);
    app("BTNF", btnf);
    app("GMIF", gmif);
    return narc;
}

std::vector<uint8_t> make_synthetic_twl_rom() {
    // Construct a minimal valid DSi/TWL NitroFS ROM image with 2 NitroFS files: "msg.kmsg" & "ui.blz".
    const std::vector<uint8_t> kmsg = make_synthetic_kmsg();
    const std::vector<uint8_t> ui_blz = ntr::blz_compress(make_synthetic_narc());

    const uint32_t ntr_off = 0x4000;
    const uint32_t arm9_off = 0x4000;
    const uint32_t arm9_sz = 0x400;
    const uint32_t arm7_off = 0x4400;
    const uint32_t arm7_sz = 0x200;
    const uint32_t fnt_off = 0x4600;
    std::vector<uint8_t> fnt = {
        0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
        0x08, 'm','s','g','.','k','m','s','g',
        0x06, 'u','i','.','b','l','z',
        0x00, 0x00, 0x00, 0x00
    };
    const uint32_t fat_off = 0x4800;
    const uint32_t fat_sz = 16;  // 2 files
    const uint32_t file0_off = 0x4A00;
    const uint32_t file1_off = (file0_off + uint32_t(kmsg.size()) + 0x1FFu) & ~0x1FFu;
    const uint32_t ntr_end = (file1_off + uint32_t(ui_blz.size()) + 0x3FFu) & ~0x3FFu;
    const uint32_t ntr_sz = ntr_end - ntr_off;

    const uint32_t sec_unit = 0x400;
    const uint32_t blk_cnt = 4;
    const uint32_t twl_sz = 0x800;
    const uint32_t n_ntr_sec = ntr_sz / sec_unit;
    const uint32_t n_twl_sec = twl_sz / sec_unit;
    const uint32_t n_sec = ((n_ntr_sec + n_twl_sec + blk_cnt - 1) / blk_cnt) * blk_cnt;
    const uint32_t n_blk = n_sec / blk_cnt;
    const uint32_t sec_off = ntr_end;
    const uint32_t sec_sz = n_sec * 20;
    const uint32_t blk_off = (sec_off + sec_sz + 0xFFu) & ~0xFFu;
    const uint32_t blk_sz = n_blk * 20;
    const uint32_t twl_off = (blk_off + blk_sz + 0x3FFu) & ~0x3FFu;
    const uint32_t total = twl_off + twl_sz;

    std::vector<uint8_t> rom(total, 0);
    std::memcpy(rom.data() + 0x00, "TESTMODS    ", 12);
    std::memcpy(rom.data() + 0x0C, "TEST01", 6);
    rom[0x12] = 0x03;  // TWL flag
    wr32(rom, 0x20, arm9_off); wr32(rom, 0x2C, arm9_sz);
    wr32(rom, 0x30, arm7_off); wr32(rom, 0x3C, arm7_sz);
    wr32(rom, 0x40, fnt_off);  wr32(rom, 0x44, uint32_t(fnt.size()));
    wr32(rom, 0x48, fat_off);  wr32(rom, 0x4C, fat_sz);
    wr32(rom, 0x80, twl_off);
    wr32(rom, 0x84, 0x4000);
    wr32(rom, 0x1C0, twl_off); wr32(rom, 0x1CC, 0x400);
    wr32(rom, 0x1D0, twl_off + 0x400); wr32(rom, 0x1DC, 0x400);
    wr32(rom, 0x1E0, ntr_off); wr32(rom, 0x1E4, ntr_sz);
    wr32(rom, 0x1E8, twl_off); wr32(rom, 0x1EC, twl_sz);
    wr32(rom, 0x1F0, sec_off); wr32(rom, 0x1F4, sec_sz);
    wr32(rom, 0x1F8, blk_off); wr32(rom, 0x1FC, blk_sz);
    wr32(rom, 0x200, sec_unit); wr32(rom, 0x204, blk_cnt);
    wr32(rom, 0x210, total);

    // Plant a synthetic non-Nintendo 64-byte HMAC key inside synthetic ARM9.
    std::vector<uint8_t> syn_key(64);
    for (size_t i = 0; i < 64; i++) syn_key[i] = uint8_t(0xA5u ^ i);
    std::memcpy(rom.data() + arm9_off + 0x100, syn_key.data(), 64);

    std::memcpy(rom.data() + fnt_off, fnt.data(), fnt.size());
    wr32(rom, fat_off, file0_off); wr32(rom, fat_off + 4, file0_off + uint32_t(kmsg.size()));
    wr32(rom, fat_off + 8, file1_off); wr32(rom, fat_off + 12, file1_off + uint32_t(ui_blz.size()));
    std::memcpy(rom.data() + file0_off, kmsg.data(), kmsg.size());
    std::memcpy(rom.data() + file1_off, ui_blz.data(), ui_blz.size());
    for (size_t i = 0; i < twl_sz; i++) rom[twl_off + i] = uint8_t((i * 13) & 0xFF);

    for (uint32_t i = 0; i < n_ntr_sec; i++) {
        auto d = ntr::hmac_sha1(syn_key, std::span<const uint8_t>(rom.data() + ntr_off + i * sec_unit, sec_unit));
        std::memcpy(rom.data() + sec_off + i * 20, d.data(), 20);
    }
    for (uint32_t i = 0; i < n_twl_sec; i++) {
        auto d = ntr::hmac_sha1(syn_key, std::span<const uint8_t>(rom.data() + twl_off + i * sec_unit, sec_unit));
        std::memcpy(rom.data() + sec_off + (n_ntr_sec + i) * 20, d.data(), 20);
    }
    for (uint32_t b = 0; b < n_blk; b++) {
        auto d = ntr::hmac_sha1(syn_key, std::span<const uint8_t>(rom.data() + sec_off + b * blk_cnt * 20, blk_cnt * 20));
        std::memcpy(rom.data() + blk_off + b * 20, d.data(), 20);
    }
    auto master = ntr::hmac_sha1(syn_key, std::span<const uint8_t>(rom.data() + blk_off, blk_sz));
    std::memcpy(rom.data() + 0x328, master.data(), 20);
    wr16(rom, 0x15Cu, 0xCF56u);
    wr16(rom, 0x15Eu, ntr::crc16_modbus(std::span<const uint8_t>(rom.data(), 0x15Eu)));
    return rom;
}

void verify_twl_digests(const std::vector<uint8_t>& rom, const std::vector<uint8_t>& syn_key) {
    const uint32_t ntr_off = rd32(rom, 0x1E0), ntr_sz = rd32(rom, 0x1E4);
    const uint32_t twl_off = rd32(rom, 0x1E8), twl_sz = rd32(rom, 0x1EC);
    const uint32_t sec_off = rd32(rom, 0x1F0), blk_off = rd32(rom, 0x1F8), blk_sz = rd32(rom, 0x1FC);
    const uint32_t sec_unit = rd32(rom, 0x200), blk_cnt = rd32(rom, 0x204);

    const uint32_t n_ntr = ntr_sz / sec_unit;
    const uint32_t n_twl = twl_sz / sec_unit;
    for (uint32_t i = 0; i < n_ntr; i++) {
        auto d = ntr::hmac_sha1(syn_key, std::span<const uint8_t>(rom.data() + ntr_off + i * sec_unit, sec_unit));
        CHECK(std::memcmp(d.data(), rom.data() + sec_off + i * 20, 20) == 0);
    }
    for (uint32_t i = 0; i < n_twl; i++) {
        auto d = ntr::hmac_sha1(syn_key, std::span<const uint8_t>(rom.data() + twl_off + i * sec_unit, sec_unit));
        CHECK(std::memcmp(d.data(), rom.data() + sec_off + (n_ntr + i) * 20, 20) == 0);
    }
    const uint32_t n_blk = blk_sz / 20;
    for (uint32_t b = 0; b < n_blk; b++) {
        auto d = ntr::hmac_sha1(syn_key, std::span<const uint8_t>(rom.data() + sec_off + b * blk_cnt * 20, blk_cnt * 20));
        CHECK(std::memcmp(d.data(), rom.data() + blk_off + b * 20, 20) == 0);
    }
    auto m = ntr::hmac_sha1(syn_key, std::span<const uint8_t>(rom.data() + blk_off, blk_sz));
    CHECK(std::memcmp(m.data(), rom.data() + 0x328, 20) == 0);
    CHECK(ntr::crc16_modbus(std::span<const uint8_t>(rom.data(), 0x15E)) ==
           (uint16_t(rom[0x15E]) | (uint16_t(rom[0x15F]) << 8)));
}

void write_file(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f.write(text.data(), std::streamsize(text.size()));
}

void write_bin(const fs::path& p, const std::vector<uint8_t>& b) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
}

void test_stage_a_and_c_mods() {
    std::vector<uint8_t> rom = make_synthetic_twl_rom();
    std::vector<uint8_t> syn_key(64);
    for (size_t i = 0; i < 64; i++) syn_key[i] = uint8_t(0xA5u ^ i);
    verify_twl_digests(rom, syn_key);

    const fs::path tmp = fs::temp_directory_path() / "kq9e_test_mods_dir";
    std::error_code ec;
    fs::remove_all(tmp, ec);

    // Mod 1 patches message #1 in msg.kmsg AND alpha.bin inside ui.blz.
    write_file(tmp / "01_mod_a" / "entries" / "msg.kmsg" / "patch.json",
               R"({"entries":[{"id":1,"strings":{"en_us":"Modded Hello World!!{nl}Big string to grow!{end}"}}]})");
    write_bin(tmp / "01_mod_a" / "entries" / "ui.blz" / "alpha.bin", std::vector<uint8_t>(600, 0x42));

    // Mod 2 patches message #2 in msg.kmsg AND beta.bin inside ui.blz (should NOT clobber Mod 1!).
    write_file(tmp / "02_mod_b" / "entries" / "msg.kmsg" / "patch.json",
               R"({"2":{"en_us":"Patched World{end}"}})");
    write_bin(tmp / "02_mod_b" / "entries" / "ui.blz" / "beta.bin", std::vector<uint8_t>(300, 0x77));

    kq9e::mods::ModSet set = kq9e::mods::scan_mods(tmp);
    CHECK(set.mods.size() == 2);
    std::string err;
    if (!kq9e::mods::apply_mods(rom, set, &err)) {
        std::fprintf(stderr, "apply_mods error: %s\n", err.c_str());
        CHECK(false);
    }
    CHECK(set.active());
    CHECK(set.applied_paths.size() == 2);

    // Verify rebuilt TWL ROM passes all HMAC sector/block/master & CRC-16 checks!
    verify_twl_digests(rom, syn_key);

    // Verify both Mod 1 & Mod 2 changes landed inside NitroFS!
    ntr::Rom parsed = ntr::Rom::from_bytes(rom);
    auto ui_span = parsed.fat_file(parsed.find_file("ui.blz")->id);
    auto ui_dec = ntr::blz_decompress(ui_span);
    std::string ui_str(ui_dec.begin(), ui_dec.end());
    CHECK(ui_str.find(std::string(600, 0x42)) != std::string::npos);
    CHECK(ui_str.find(std::string(300, 0x77)) != std::string::npos);

    auto msg_span = parsed.fat_file(parsed.find_file("msg.kmsg")->id);
    std::string msg_str(msg_span.begin(), msg_span.end());
    CHECK(msg_str.find("Modded Hello World!!") != std::string::npos);
    CHECK(msg_str.find("Patched World") != std::string::npos);

    kq9e::mods::ModInfo failed_toggle;
    failed_toggle.dir = tmp / "cannot-write";
    failed_toggle.enabled = false;
    fs::create_directories(failed_toggle.dir / "mod.ini");
    CHECK(!kq9e::mods::set_mod_enabled(failed_toggle, true));
    CHECK(!failed_toggle.enabled);

    fs::remove_all(tmp, ec);
}

}  // namespace

int main() {
    std::fprintf(stderr, "1. hmac_sha1\n");
    test_hmac_sha1_rfc2202();
    std::fprintf(stderr, "2. blz/lz11\n");
    test_blz_and_lz11_roundtrip();
    std::fprintf(stderr, "3. stage a & c\n");
    test_stage_a_and_c_mods();
    std::printf("test_mods: all tests passed\n");
    return 0;
}
