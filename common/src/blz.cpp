// Nintendo backwards-LZ decompression (MI_UncompressBackward / "BLZ").
//
// Footer (last 8 bytes of the compressed region):
//   u32 bits 0-23: length of the compressed part (counted back from the end)
//   u32 bits 24-31: footer length (bytes to skip before the compressed stream)
//   u32: number of extra bytes the decompressed data grows by
#include "ntr/rom.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace ntr {

std::vector<uint8_t> blz_decompress(std::span<const uint8_t> in) {
    if (in.size() < 8) throw RomError("BLZ: input too small");
    uint32_t enc_info, extra;
    std::memcpy(&enc_info, in.data() + in.size() - 8, 4);
    std::memcpy(&extra, in.data() + in.size() - 4, 4);
    uint32_t footer_len = enc_info >> 24;
    uint32_t enc_len = enc_info & 0xFFFFFF;
    if (enc_len > in.size() || footer_len > enc_len) throw RomError("BLZ: bad footer");

    std::vector<uint8_t> out(in.size() + extra);
    std::memcpy(out.data(), in.data(), in.size());

    size_t src = in.size() - footer_len;
    size_t dst = out.size();
    const size_t end = in.size() - enc_len;

    while (src > end) {
        uint8_t flags = out[--src];
        for (int bit = 0; bit < 8 && src > end; bit++, flags <<= 1) {
            if (flags & 0x80) {
                if (src < end + 2) throw RomError("BLZ: truncated reference");
                src -= 2;
                uint16_t v = uint16_t(out[src] | (out[src + 1] << 8));
                size_t disp = (v & 0x0FFF) + 3;
                size_t len = (v >> 12) + 3;
                if (len > dst) throw RomError("BLZ: output underflow");
                for (size_t i = 0; i < len; i++) {
                    --dst;
                    if (dst + disp >= out.size()) throw RomError("BLZ: bad displacement");
                    out[dst] = out[dst + disp];
                }
            } else {
                if (dst == 0) throw RomError("BLZ: output underflow");
                out[--dst] = out[--src];
            }
        }
    }
    return out;
}

// [MODS] Nintendo backwards-LZ compressor (MI_UncompressBackward) and LZ11 codec for Stage C archive patching.
namespace {

inline void push_hash(std::vector<uint32_t>& head, std::vector<uint32_t>& prev, uint32_t pos, const uint8_t* p,
                      size_t n) {
    if (pos + 3 > n) return;
    const uint32_t h = ((uint32_t(p[pos]) << 10) ^ (uint32_t(p[pos + 1]) << 5) ^ uint32_t(p[pos + 2])) & 0x7FFFu;
    prev[pos] = head[h];
    head[h] = pos;
}

}  // namespace

std::vector<uint8_t> blz_compress(std::span<const uint8_t> raw) {
    if (raw.empty()) return std::vector<uint8_t>(8, 0);

    const size_t n = raw.size();
    std::vector<uint8_t> rev(n);
    for (size_t i = 0; i < n; i++) rev[i] = raw[n - 1 - i];

    constexpr uint32_t kNull = 0xFFFFFFFFu;
    std::vector<uint32_t> head(32768, kNull);
    std::vector<uint32_t> prev(n, kNull);

    struct Token {
        bool is_match;
        uint16_t val_or_disp;
        uint8_t len;
    };
    std::vector<Token> tokens;
    tokens.reserve(n / 2);

    size_t pos = 0;
    while (pos < n) {
        size_t best_len = 0;
        size_t best_disp = 0;
        if (pos + 3 <= n) {
            const uint32_t h =
                ((uint32_t(rev[pos]) << 10) ^ (uint32_t(rev[pos + 1]) << 5) ^ uint32_t(rev[pos + 2])) & 0x7FFFu;
            uint32_t cur = head[h];
            int steps = 0;
            const size_t min_off = pos > 4098 ? pos - 4098 : 0;
            while (cur != kNull && cur >= min_off && steps++ < 16) {
                const size_t disp = pos - cur;
                if (disp >= 3) {
                    const size_t max_l = std::min<size_t>(18, n - pos);
                    size_t ln = 0;
                    while (ln < max_l && rev[cur + ln] == rev[pos + ln]) ln++;
                    if (ln >= 3 && ln > best_len) {
                        best_len = ln;
                        best_disp = disp;
                        if (best_len == 18) break;
                    }
                }
                cur = prev[cur];
            }
        }
        if (best_len >= 3) {
            tokens.push_back({true, uint16_t(best_disp), uint8_t(best_len)});
            for (size_t k = 0; k < best_len; k++) push_hash(head, prev, uint32_t(pos + k), rev.data(), n);
            pos += best_len;
        } else {
            tokens.push_back({false, uint16_t(rev[pos]), 0});
            push_hash(head, prev, uint32_t(pos), rev.data(), n);
            pos++;
        }
    }

    std::vector<uint8_t> stream_rev;
    stream_rev.reserve(n);
    struct Rec {
        size_t comp_len;
        size_t raw_len;
    };
    std::vector<Rec> recs;
    recs.reserve((tokens.size() + 7) / 8);

    size_t raw_consumed = 0;
    size_t ti = 0;
    while (ti < tokens.size()) {
        const size_t flag_pos = stream_rev.size();
        stream_rev.push_back(0);
        uint8_t flags = 0;
        for (int bit = 0; bit < 8 && ti < tokens.size(); bit++) {
            const Token& tk = tokens[ti++];
            if (tk.is_match) {
                flags |= uint8_t(0x80u >> bit);
                const uint16_t v = uint16_t(((uint32_t(tk.len) - 3u) << 12) | ((uint32_t(tk.val_or_disp) - 3u) & 0x0FFFu));
                stream_rev.push_back(uint8_t(v >> 8));
                stream_rev.push_back(uint8_t(v & 0xFFu));
                raw_consumed += tk.len;
            } else {
                stream_rev.push_back(uint8_t(tk.val_or_disp));
                raw_consumed += 1;
            }
        }
        stream_rev[flag_pos] = flags;
        recs.push_back({stream_rev.size(), raw_consumed});
    }

    size_t best_idx = recs.size();
    ptrdiff_t best_save = 0;
    for (size_t i = 0; i < recs.size(); i++) {
        const ptrdiff_t save = ptrdiff_t(recs[i].raw_len) - ptrdiff_t(recs[i].comp_len);
        if (save >= best_save) {
            best_save = save;
            best_idx = i;
        }
    }

    if (best_idx == recs.size() || best_save <= 8) {
        std::vector<uint8_t> out(raw.begin(), raw.end());
        while (out.size() % 4 != 0) out.push_back(0xFF);
        const uint32_t pad = uint32_t(out.size() - raw.size());
        const uint32_t footer_len = 8u + pad;
        const uint32_t enc_info = (footer_len << 24) | footer_len;
        const uint32_t extra = 0;
        out.resize(out.size() + 8);
        std::memcpy(out.data() + out.size() - 8, &enc_info, 4);
        std::memcpy(out.data() + out.size() - 4, &extra, 4);
        return out;
    }

    const size_t comp_len = recs[best_idx].comp_len;
    const size_t comp_raw_len = recs[best_idx].raw_len;
    const size_t prefix_len = n - comp_raw_len;

    std::vector<uint8_t> out;
    out.reserve(prefix_len + comp_len + 12);
    out.insert(out.end(), raw.begin(), raw.begin() + prefix_len);
    for (size_t i = 0; i < comp_len; i++) out.push_back(stream_rev[comp_len - 1 - i]);
    const uint32_t pad = uint32_t((4 - ((out.size() + 8) % 4)) % 4);
    for (uint32_t i = 0; i < pad; i++) out.push_back(0xFF);

    const uint32_t footer_len = 8u + pad;
    const uint32_t enc_len = uint32_t(comp_len) + footer_len;
    const uint32_t enc_info = (footer_len << 24) | (enc_len & 0xFFFFFFu);
    const uint32_t extra = uint32_t(n - (out.size() + 8));
    out.resize(out.size() + 8);
    std::memcpy(out.data() + out.size() - 8, &enc_info, 4);
    std::memcpy(out.data() + out.size() - 4, &extra, 4);
    return out;
}

std::vector<uint8_t> lz11_decompress(std::span<const uint8_t> in, size_t max_output) {
    if (in.size() < 4 || in[0] != 0x11) throw RomError("LZ11: bad header");
    uint32_t usz = uint32_t(in[1]) | (uint32_t(in[2]) << 8) | (uint32_t(in[3]) << 16);
    size_t p = 4;
    if (usz == 0) {
        if (in.size() < 8) throw RomError("LZ11: truncated extended header");
        std::memcpy(&usz, in.data() + 4, 4);
        p = 8;
    }
    if (usz > max_output) throw RomError("LZ11: declared output exceeds limit");
    std::vector<uint8_t> out;
    out.reserve(usz);
    while (out.size() < usz && p < in.size()) {
        uint8_t flags = in[p++];
        for (int bit = 0; bit < 8 && out.size() < usz && p < in.size(); bit++, flags <<= 1) {
            if ((flags & 0x80) == 0) {
                out.push_back(in[p++]);
            } else {
                const uint8_t b0 = in[p++];
                const uint8_t top = b0 >> 4;
                size_t ln = 0, disp = 0;
                if (top == 0) {
                    if (p + 2 > in.size()) throw RomError("LZ11: truncated 3B match");
                    const uint8_t b1 = in[p++], b2 = in[p++];
                    ln = (((size_t(b0) & 0x0F) << 4) | (b1 >> 4)) + 0x11;
                    disp = (((size_t(b1) & 0x0F) << 8) | b2) + 1;
                } else if (top == 1) {
                    if (p + 3 > in.size()) throw RomError("LZ11: truncated 4B match");
                    const uint8_t b1 = in[p++], b2 = in[p++], b3 = in[p++];
                    ln = (((size_t(b0) & 0x0F) << 12) | (size_t(b1) << 4) | (b2 >> 4)) + 0x111;
                    disp = (((size_t(b2) & 0x0F) << 8) | b3) + 1;
                } else {
                    if (p + 1 > in.size()) throw RomError("LZ11: truncated 2B match");
                    const uint8_t b1 = in[p++];
                    ln = size_t(top) + 1;
                    disp = (((size_t(b0) & 0x0F) << 8) | b1) + 1;
                }
                if (disp > out.size()) throw RomError("LZ11: bad displacement");
                for (size_t i = 0; i < ln && out.size() < usz; i++) out.push_back(out[out.size() - disp]);
            }
        }
    }
    if (out.size() < usz) throw RomError("LZ11: truncated stream");
    return out;
}

std::vector<uint8_t> lz11_compress(std::span<const uint8_t> raw) {
    const size_t n = raw.size();
    std::vector<uint8_t> out;
    out.reserve(n + 16);
    if (n < 0x1000000u) {
        out.push_back(0x11);
        out.push_back(uint8_t(n & 0xFF));
        out.push_back(uint8_t((n >> 8) & 0xFF));
        out.push_back(uint8_t((n >> 16) & 0xFF));
    } else {
        out.push_back(0x11);
        out.push_back(0);
        out.push_back(0);
        out.push_back(0);
        const uint32_t u = uint32_t(n);
        out.push_back(uint8_t(u & 0xFF));
        out.push_back(uint8_t((u >> 8) & 0xFF));
        out.push_back(uint8_t((u >> 16) & 0xFF));
        out.push_back(uint8_t((u >> 24) & 0xFF));
    }

    constexpr uint32_t kNull = 0xFFFFFFFFu;
    std::vector<uint32_t> head(32768, kNull);
    std::vector<uint32_t> prev(n, kNull);

    size_t pos = 0;
    while (pos < n) {
        const size_t flag_pos = out.size();
        out.push_back(0);
        uint8_t flags = 0;
        for (int bit = 0; bit < 8 && pos < n; bit++) {
            size_t best_len = 0;
            size_t best_disp = 0;
            if (pos + 3 <= n) {
                const uint32_t h =
                    ((uint32_t(raw[pos]) << 10) ^ (uint32_t(raw[pos + 1]) << 5) ^ uint32_t(raw[pos + 2])) & 0x7FFFu;
                uint32_t cur = head[h];
                int steps = 0;
                const size_t min_off = pos > 4096 ? pos - 4096 : 0;
                while (cur != kNull && cur >= min_off && steps++ < 16) {
                    const size_t disp = pos - cur;
                    const size_t max_l = std::min<size_t>(0x10110, n - pos);
                    size_t ln = 0;
                    while (ln < max_l && raw[cur + ln] == raw[pos + ln]) ln++;
                    if (ln >= 3 && ln > best_len) {
                        best_len = ln;
                        best_disp = disp;
                        if (best_len >= 272) break;
                    }
                    cur = prev[cur];
                }
            }
            if (best_len >= 3) {
                flags |= uint8_t(0x80u >> bit);
                const size_t d1 = best_disp - 1;
                if (best_len <= 16) {
                    out.push_back(uint8_t(((best_len - 1) << 4) | (d1 >> 8)));
                    out.push_back(uint8_t(d1 & 0xFF));
                } else if (best_len <= 272) {
                    const size_t l1 = best_len - 0x11;
                    out.push_back(uint8_t(l1 >> 4));
                    out.push_back(uint8_t(((l1 & 0x0F) << 4) | (d1 >> 8)));
                    out.push_back(uint8_t(d1 & 0xFF));
                } else {
                    const size_t l1 = best_len - 0x111;
                    out.push_back(uint8_t(0x10 | (l1 >> 12)));
                    out.push_back(uint8_t((l1 >> 4) & 0xFF));
                    out.push_back(uint8_t(((l1 & 0x0F) << 4) | (d1 >> 8)));
                    out.push_back(uint8_t(d1 & 0xFF));
                }
                for (size_t k = 0; k < best_len; k++) push_hash(head, prev, uint32_t(pos + k), raw.data(), n);
                pos += best_len;
            } else {
                out.push_back(raw[pos]);
                push_hash(head, prev, uint32_t(pos), raw.data(), n);
                pos++;
            }
        }
        out[flag_pos] = flags;
    }
    while (out.size() % 4 != 0) out.push_back(0);
    return out;
}

}  // namespace ntr
