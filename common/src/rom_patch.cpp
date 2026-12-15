// [MODS] NitroFS runtime file replacement and TWL HMAC digest recomputation.
#include "ntr/rom_patch.hpp"

#include "ntr/rom.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <optional>
#include <span>
#include <unordered_map>

namespace ntr {
namespace {

uint32_t rd32(const std::vector<uint8_t>& b, size_t o) {
    return uint32_t(b[o]) | uint32_t(b[o + 1]) << 8 | uint32_t(b[o + 2]) << 16 | uint32_t(b[o + 3]) << 24;
}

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

uint32_t align_up(uint32_t v, uint32_t a) {
    return (v + a - 1) & ~(a - 1);
}

std::string normalize_nitro_path(std::string s) {
    for (char& ch : s) {
        if (ch == '\\') ch = '/';
        ch = char(std::tolower(static_cast<unsigned char>(ch)));
    }
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    return s;
}

// Derives the 64-byte TWL digest HMAC key at runtime from the player's ROM without embedding key bytes.
bool find_twl_hmac_key(const std::vector<uint8_t>& rom, uint32_t arm9_off, uint32_t arm9_sz, uint32_t ntr_off,
                       uint32_t sec_off, uint32_t sec_unit, uint32_t blk_off, uint32_t blk_sz,
                       std::array<uint8_t, 64>& key_out) {
    if (blk_off + blk_sz > rom.size() || sec_off + 20 > rom.size() || ntr_off + sec_unit > rom.size() ||
        rom.size() < 0x33C) {
        return false;
    }

    const std::span<const uint8_t> blk_span(rom.data() + blk_off, blk_sz);
    const std::span<const uint8_t> sec0_span(rom.data() + ntr_off, sec_unit);
    Sha1Digest expected_master{};
    Sha1Digest expected_sec0{};
    std::memcpy(expected_master.data(), rom.data() + 0x328, 20);
    std::memcpy(expected_sec0.data(), rom.data() + sec_off, 20);

    auto test_offset = [&](size_t off) -> bool {
        if (off + 64 > rom.size()) return false;
        const std::span<const uint8_t> cand(rom.data() + off, 64);
        if (hmac_sha1(cand, sec0_span) != expected_sec0) return false;
        if (hmac_sha1(cand, blk_span) != expected_master) return false;
        std::memcpy(key_out.data(), cand.data(), 64);
        return true;
    };

    // Fast-path check at known SDK TWL library location before scanning ARM9.
    const size_t hint_offsets[] = {
        0xC8F5C,
        arm9_off >= 0x4000 ? size_t(arm9_off) + (0xC8F5C - 0x4000) : size_t(0xC8F5C),
    };
    for (size_t off : hint_offsets) {
        if (test_offset(off)) return true;
    }

    const size_t scan_start = std::min<size_t>(arm9_off, rom.size());
    const size_t scan_end = std::min<size_t>(size_t(arm9_off) + arm9_sz, rom.size());
    for (size_t off = scan_start; off + 64 <= scan_end; off += 4) {
        if (test_offset(off)) return true;
    }
    return false;
}

}  // namespace

bool patch_nitrofs(std::vector<uint8_t>& rom, const std::vector<NitroOverride>& overrides,
                   NitroPatchResult* result_out) {
    NitroPatchResult local_res;
    NitroPatchResult& res = result_out ? *result_out : local_res;
    res = NitroPatchResult{};

    if (overrides.empty()) return true;
    if (rom.size() < 0x4000) {
        res.error = "ROM image too small";
        return false;
    }

    std::optional<Rom> parsed;
    try {
        parsed = Rom::from_bytes(rom);
    } catch (const std::exception& e) {
        res.error = std::string("failed to parse ROM: ") + e.what();
        return false;
    }

    const RomHeader& hdr = parsed->header();
    if (size_t(hdr.fat_offset) + hdr.fat_size > rom.size()) {
        res.error = "ROM FAT out of bounds";
        return false;
    }

    std::unordered_map<std::string, const NitroFile*> by_path;
    for (const NitroFile& nf : parsed->files()) {
        by_path.emplace(normalize_nitro_path(nf.path), &nf);
    }

    struct PendingWrite {
        const NitroFile* target;
        std::vector<uint8_t> data;
    };
    std::vector<PendingWrite> pending;
    std::unordered_map<uint16_t, size_t> dedup_idx;

    for (const NitroOverride& ov : overrides) {
        const std::string key = normalize_nitro_path(ov.path);
        auto it = by_path.find(key);
        if (it == by_path.end()) {
            res.unmatched_paths.push_back(ov.path);
            continue;
        }
        auto existing = dedup_idx.find(it->second->id);
        if (existing != dedup_idx.end()) {
            pending[existing->second].data = ov.data;
        } else {
            dedup_idx.emplace(it->second->id, pending.size());
            pending.push_back({it->second, ov.data});
        }
    }

    if (pending.empty()) return true;

    const bool is_twl = (hdr.unit_code & 0x02) != 0 && rom.size() >= 0x400;
    const uint32_t ntr_off = is_twl ? rd32(rom, 0x1E0) : 0;
    const uint32_t ntr_sz = is_twl ? rd32(rom, 0x1E4) : 0;
    const uint32_t twl_off = is_twl ? rd32(rom, 0x1E8) : 0;
    const uint32_t twl_sz = is_twl ? rd32(rom, 0x1EC) : 0;
    const uint32_t sec_off = is_twl ? rd32(rom, 0x1F0) : 0;
    const uint32_t sec_sz = is_twl ? rd32(rom, 0x1F4) : 0;
    const uint32_t blk_off = is_twl ? rd32(rom, 0x1F8) : 0;
    const uint32_t blk_sz = is_twl ? rd32(rom, 0x1FC) : 0;
    const uint32_t sec_unit = is_twl ? rd32(rom, 0x200) : 0;
    const uint32_t blk_cnt = is_twl ? rd32(rom, 0x204) : 0;

    const bool has_twl_digests = is_twl && ntr_sz != 0 && sec_sz != 0 && blk_sz != 0 && sec_unit >= 0x200 &&
                                 blk_cnt != 0 && (size_t(ntr_off) + ntr_sz <= rom.size());

    std::array<uint8_t, 64> hmac_key{};
    if (has_twl_digests) {
        if (!find_twl_hmac_key(rom, hdr.arm9_rom_offset, hdr.arm9_size, ntr_off, sec_off, sec_unit, blk_off, blk_sz,
                               hmac_key)) {
            res.error = "could not derive TWL digest HMAC key from ROM";
            return false;
        }
    }

    uint32_t append_cursor = has_twl_digests ? (ntr_off + ntr_sz) : align_up(hdr.rom_used_size, 0x200);
    if (append_cursor > rom.size()) append_cursor = align_up(uint32_t(rom.size()), 0x200);

    bool grew = false;
    for (const PendingWrite& pw : pending) {
        const uint32_t old_off = pw.target->offset;
        const uint32_t old_sz = pw.target->size;
        const uint32_t fat_entry = hdr.fat_offset + uint32_t(pw.target->id) * 8u;
        const uint32_t new_sz = uint32_t(pw.data.size());

        if (new_sz <= old_sz && size_t(old_off) + old_sz <= rom.size()) {
            if (new_sz > 0) std::memcpy(rom.data() + old_off, pw.data.data(), new_sz);
            if (new_sz < old_sz) std::memset(rom.data() + old_off + new_sz, 0xFF, old_sz - new_sz);
            wr32(rom, fat_entry, old_off);
            wr32(rom, fat_entry + 4, old_off + new_sz);
        } else {
            grew = true;
            res.relocated++;
        }
        res.matched++;
        res.applied_paths.push_back(pw.target->path);
    }

    if (grew) {
        // Relocate any files larger than their original FAT slot after the NTR area, then
        // shift the TWL digest tables and TWL region (arm9i/arm7i) below the expanded NTR area.
        std::vector<uint8_t> twl_blob;
        uint32_t arm9i_off = 0, arm7i_off = 0, mc1_off = 0, mc2_off = 0;
        if (has_twl_digests && twl_sz > 0 && size_t(twl_off) + twl_sz <= rom.size()) {
            twl_blob.assign(rom.begin() + twl_off, rom.begin() + twl_off + twl_sz);
            arm9i_off = rd32(rom, 0x1C0);
            arm7i_off = rd32(rom, 0x1D0);
            mc1_off = rd32(rom, 0x220);
            mc2_off = rd32(rom, 0x228);
        }

        uint32_t write_cursor = append_cursor;
        std::vector<std::pair<uint32_t, std::vector<uint8_t>>> relocated_blobs;
        for (const PendingWrite& pw : pending) {
            if (pw.data.size() <= pw.target->size) continue;
            if (size_t(pw.target->offset) + pw.target->size <= rom.size()) {
                std::memset(rom.data() + pw.target->offset, 0xFF, pw.target->size);
            }
            const uint32_t new_off = align_up(write_cursor, 0x200);
            const uint32_t new_sz = uint32_t(pw.data.size());
            const uint32_t fat_entry = hdr.fat_offset + uint32_t(pw.target->id) * 8u;
            wr32(rom, fat_entry, new_off);
            wr32(rom, fat_entry + 4, new_off + new_sz);
            relocated_blobs.push_back({new_off, pw.data});
            write_cursor = new_off + new_sz;
        }

        if (has_twl_digests) {
            const uint32_t new_ntr_end = align_up(write_cursor, sec_unit);
            const uint32_t new_ntr_sz = new_ntr_end - ntr_off;
            const uint32_t n_ntr_sec = new_ntr_sz / sec_unit;
            const uint32_t n_twl_sec = align_up(twl_sz, sec_unit) / sec_unit;
            const uint32_t n_sec = align_up(n_ntr_sec + n_twl_sec, blk_cnt);
            const uint32_t n_blk = n_sec / blk_cnt;
            const uint32_t new_sec_off = new_ntr_end;
            const uint32_t new_sec_sz = n_sec * 20u;
            const uint32_t new_blk_off = align_up(new_sec_off + new_sec_sz, 0x100);
            const uint32_t new_blk_sz = n_blk * 20u;
            const uint32_t new_twl_off = align_up(new_blk_off + new_blk_sz, sec_unit);
            const uint32_t new_total = new_twl_off + twl_sz;

            rom.resize(new_total, 0);
            if (new_ntr_end > append_cursor) {
                std::memset(rom.data() + append_cursor, 0, new_ntr_end - append_cursor);
            }
            for (const auto& [off, blob] : relocated_blobs) {
                if (!blob.empty()) std::memcpy(rom.data() + off, blob.data(), blob.size());
            }
            if (!twl_blob.empty()) {
                std::memcpy(rom.data() + new_twl_off, twl_blob.data(), twl_blob.size());
                const int32_t delta = int32_t(new_twl_off) - int32_t(twl_off);
                wr32(rom, 0x1C0, uint32_t(int32_t(arm9i_off) + delta));
                wr32(rom, 0x1D0, uint32_t(int32_t(arm7i_off) + delta));
                if (mc1_off) wr32(rom, 0x220, uint32_t(int32_t(mc1_off) + delta));
                if (mc2_off) wr32(rom, 0x228, uint32_t(int32_t(mc2_off) + delta));
            }

            wr32(rom, 0x1E4, new_ntr_sz);
            wr32(rom, 0x1E8, new_twl_off);
            wr32(rom, 0x1F0, new_sec_off);
            wr32(rom, 0x1F4, new_sec_sz);
            wr32(rom, 0x1F8, new_blk_off);
            wr32(rom, 0x1FC, new_blk_sz);
            wr32(rom, 0x080, align_up(new_blk_off + new_blk_sz, sec_unit));
            wr32(rom, 0x210, new_total);
        } else {
            const uint32_t new_end = align_up(write_cursor, 0x200);
            if (rom.size() < new_end) rom.resize(new_end, 0xFF);
            for (const auto& [off, blob] : relocated_blobs) {
                if (!blob.empty()) std::memcpy(rom.data() + off, blob.data(), blob.size());
            }
            wr32(rom, 0x080, new_end);
        }
    }

    if (has_twl_digests) {
        const uint32_t cur_ntr_off = rd32(rom, 0x1E0);
        const uint32_t cur_ntr_sz = rd32(rom, 0x1E4);
        const uint32_t cur_twl_off = rd32(rom, 0x1E8);
        const uint32_t cur_twl_sz = rd32(rom, 0x1EC);
        const uint32_t cur_sec_off = rd32(rom, 0x1F0);
        const uint32_t cur_sec_sz = rd32(rom, 0x1F4);
        const uint32_t cur_blk_off = rd32(rom, 0x1F8);
        const uint32_t cur_blk_sz = rd32(rom, 0x1FC);

        std::memset(rom.data() + cur_sec_off, 0, cur_sec_sz);
        std::memset(rom.data() + cur_blk_off, 0, cur_blk_sz);

        const uint32_t n_ntr_sec = cur_ntr_sz / sec_unit;
        const uint32_t n_twl_sec = align_up(cur_twl_sz, sec_unit) / sec_unit;
        const std::span<const uint8_t> key_span(hmac_key.data(), hmac_key.size());

        for (uint32_t i = 0; i < n_ntr_sec; i++) {
            const uint32_t o = cur_ntr_off + i * sec_unit;
            const Sha1Digest d = hmac_sha1(key_span, std::span<const uint8_t>(rom.data() + o, sec_unit));
            std::memcpy(rom.data() + cur_sec_off + i * 20u, d.data(), 20);
        }
        for (uint32_t i = 0; i < n_twl_sec; i++) {
            const uint32_t o = cur_twl_off + i * sec_unit;
            const size_t avail = std::min<size_t>(sec_unit, rom.size() - o);
            Sha1Digest d{};
            if (avail == sec_unit) {
                d = hmac_sha1(key_span, std::span<const uint8_t>(rom.data() + o, sec_unit));
            } else {
                std::vector<uint8_t> padded(sec_unit, 0);
                std::memcpy(padded.data(), rom.data() + o, avail);
                d = hmac_sha1(key_span, padded);
            }
            std::memcpy(rom.data() + cur_sec_off + (n_ntr_sec + i) * 20u, d.data(), 20);
        }

        const uint32_t n_blk = cur_blk_sz / 20u;
        for (uint32_t b = 0; b < n_blk; b++) {
            const uint32_t so = cur_sec_off + b * blk_cnt * 20u;
            const Sha1Digest d = hmac_sha1(key_span, std::span<const uint8_t>(rom.data() + so, blk_cnt * 20u));
            std::memcpy(rom.data() + cur_blk_off + b * 20u, d.data(), 20);
        }

        const Sha1Digest master = hmac_sha1(key_span, std::span<const uint8_t>(rom.data() + cur_blk_off, cur_blk_sz));
        std::memcpy(rom.data() + 0x328, master.data(), 20);
    }

    wr16(rom, 0x15E, crc16_modbus(std::span<const uint8_t>(rom.data(), 0x15E)));
    return true;
}

}  // namespace ntr
