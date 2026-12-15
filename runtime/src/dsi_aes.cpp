#include "dsi_aes.hpp"

#include <cstring>

namespace ntr {

namespace {

constexpr uint64_t kFnvOffset = 14695981039346656037ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;

inline void fnv_byte(uint64_t& h, uint8_t b) noexcept {
    h ^= b;
    h *= kFnvPrime;
}

void rol16_bits(uint8_t val[16], uint32_t n) noexcept {
    const uint32_t n_coarse = n >> 3;
    const uint32_t n_fine = n & 7;
    uint8_t tmp[16];
    for (uint32_t i = 0; i < 16; ++i) tmp[i] = val[(i - n_coarse) & 0xFu];
    for (uint32_t i = 0; i < 16; ++i)
        val[i] = uint8_t((tmp[i] << n_fine) | (tmp[(i - 1) & 0xFu] >> (8 - n_fine)));
}

void increment_ctr_be(std::array<uint8_t, 16>& ctr) noexcept {
    for (int i = 15; i >= 0; --i) {
        if (++ctr[size_t(i)] != 0) break;
    }
}

}  // namespace

Aes::Aes() {
    std::array<uint8_t, 16> zero{};
    cipher_ = std::make_unique<Aes128>(zero);
}

void Aes::bswap128(uint8_t out[16], const uint8_t in[16]) noexcept {
    for (int i = 0; i < 16; ++i) out[i] = in[15 - i];
}

void Aes::derive_normal_key(const uint8_t key_x[16], const uint8_t key_y[16], uint8_t out[16]) noexcept {
    static constexpr uint8_t kConst[16] = {
        0xFF, 0xFE, 0xFB, 0x4E, 0x29, 0x59, 0x02, 0x58,
        0x2A, 0x68, 0x0F, 0x5F, 0x1A, 0x4F, 0x3E, 0x79
    };
    uint8_t tmp[16];
    for (int i = 0; i < 16; ++i) tmp[i] = uint8_t(key_x[i] ^ key_y[i]);
    uint32_t carry = 0;
    for (int i = 0; i < 16; ++i) {
        const uint32_t res = uint32_t(tmp[i]) + kConst[15 - i] + carry;
        tmp[i] = uint8_t(res & 0xFFu);
        carry = res >> 8;
    }
    rol16_bits(tmp, 42);
    std::memcpy(out, tmp, 16);
}

void Aes::write_masked(uint8_t dst[16], uint32_t offset, uint32_t val, uint32_t mask) noexcept {
    if (offset > 12) return;
    uint32_t old = 0;
    std::memcpy(&old, dst + offset, 4);
    const uint32_t next = (old & ~mask) | (val & mask);
    std::memcpy(dst + offset, &next, 4);
}

void Aes::reset_slots(const uint8_t key_normal[4][16], const uint8_t key_x[4][16],
                      const uint8_t key_y[4][16], const uint8_t cur_key[16]) {
    cnt_ = 0;
    blk_cnt_ = 0;
    rem_blocks_ = 0;
    rem_extra_ = 0;
    aes_mode_ = 0;
    key_slot_ = 0;
    in_dma_size_ = 0;
    out_dma_size_ = 0;
    op_active_ = false;
    std::memset(iv_, 0, sizeof(iv_));
    std::memcpy(key_normal_, key_normal, sizeof(key_normal_));
    std::memcpy(key_x_, key_x, sizeof(key_x_));
    std::memcpy(key_y_, key_y, sizeof(key_y_));
    std::memcpy(cur_key_, cur_key, sizeof(cur_key_));
    ctr_be_.fill(0);
    in_fifo_.clear();
    out_fifo_.clear();
    op_in_bytes_ = 0;
    op_out_bytes_ = 0;
    op_out_hash_ = kFnvOffset;
}

void Aes::write_iv(uint32_t offset, uint32_t val, uint32_t mask) { write_masked(iv_, offset, val, mask); }
void Aes::write_blkcnt(uint32_t val) { blk_cnt_ = val; }

void Aes::write_key_normal(uint32_t slot, uint32_t offset, uint32_t val, uint32_t mask) {
    if (slot < 4) write_masked(key_normal_[slot], offset, val, mask);
}

void Aes::write_key_x(uint32_t slot, uint32_t offset, uint32_t val, uint32_t mask) {
    if (slot < 4) write_masked(key_x_[slot], offset, val, mask);
}

void Aes::write_key_y(uint32_t slot, uint32_t offset, uint32_t val, uint32_t mask) {
    if (slot >= 4) return;
    write_masked(key_y_[slot], offset, val, mask);
    if (offset >= 0xC) derive_normal_key(key_x_[slot], key_y_[slot], key_normal_[slot]);
}

bool Aes::write_cnt(uint32_t val) {
    static constexpr uint32_t kInDma[4] = {0, 4, 8, 12};
    static constexpr uint32_t kOutDma[4] = {4, 8, 12, 16};

    const uint32_t old_cnt = cnt_;
    cnt_ = val & 0xFC1FF000u;
    in_dma_size_ = kInDma[(val >> 12) & 0x3u];
    out_dma_size_ = kOutDma[(val >> 14) & 0x3u];
    aes_mode_ = (val >> 28) & 0x3u;

    if (val & (1u << 24)) {
        key_slot_ = (val >> 26) & 0x3u;
        std::memcpy(cur_key_, key_normal_[key_slot_], 16);
    }

    const bool started = !(old_cnt & (1u << 31)) && (val & (1u << 31));
    if (!started) return false;

    rem_extra_ = (aes_mode_ < 2) ? (blk_cnt_ & 0xFFFFu) : 0;
    rem_blocks_ = blk_cnt_ >> 16;
    op_in_bytes_ = 0;
    op_out_bytes_ = 0;
    op_out_hash_ = kFnvOffset;
    in_fifo_.clear();
    out_fifo_.clear();

    if (rem_blocks_ == 0 && rem_extra_ == 0) {
        cnt_ &= ~(1u << 31);
        op_active_ = false;
        return true;
    }

    op_active_ = true;
    if (aes_mode_ >= 2) {
        std::array<uint8_t, 16> key_be{};
        bswap128(key_be.data(), cur_key_);
        bswap128(ctr_be_.data(), iv_);
        cipher_ = std::make_unique<Aes128>(key_be);
    }
    return true;
}

void Aes::ctr_xcrypt_bytes(const Aes128& cipher, std::array<uint8_t, 16>& ctr_be,
                           const uint8_t* in, uint8_t* out, size_t len) {
    size_t off = 0;
    while (off < len) {
        uint8_t keystream[16];
        cipher.encrypt_block(ctr_be.data(), keystream);
        const size_t chunk = (len - off >= 16) ? 16 : (len - off);
        for (size_t i = 0; i < chunk; ++i) out[off + i] = uint8_t(in[off + i] ^ keystream[i]);
        increment_ctr_be(ctr_be);
        off += chunk;
    }
}

void Aes::hash_output_word(uint32_t w) noexcept {
    fnv_byte(op_out_hash_, uint8_t(w & 0xFFu));
    fnv_byte(op_out_hash_, uint8_t((w >> 8) & 0xFFu));
    fnv_byte(op_out_hash_, uint8_t((w >> 16) & 0xFFu));
    fnv_byte(op_out_hash_, uint8_t((w >> 24) & 0xFFu));
}

void Aes::process_ctr_block() {
    uint8_t data[16];
    for (int i = 0; i < 4; ++i) {
        const uint32_t w = in_fifo_.front();
        in_fifo_.pop_front();
        std::memcpy(data + i * 4, &w, 4);
    }

    uint8_t data_rev[16];
    uint8_t out_rev[16];
    bswap128(data_rev, data);
    ctr_xcrypt_bytes(*cipher_, ctr_be_, data_rev, out_rev, 16);
    bswap128(data, out_rev);

    for (int i = 0; i < 4; ++i) {
        uint32_t w = 0;
        std::memcpy(&w, data + i * 4, 4);
        out_fifo_.push_back(w);
        hash_output_word(w);
        op_out_bytes_ += 4;
    }
    --rem_blocks_;
    if (rem_blocks_ == 0 && rem_extra_ == 0) {
        cnt_ &= ~(1u << 31);
        op_active_ = false;
    }
}

void Aes::write_input_fifo(uint32_t val) {
    in_fifo_.push_back(val);
    if (!op_active_) return;
    op_in_bytes_ += 4;
    if (aes_mode_ >= 2) {
        while (in_fifo_.size() >= 4 && rem_blocks_ > 0) process_ctr_block();
    }
}

bool Aes::read_output_fifo(uint32_t& out) {
    if (out_fifo_.empty()) return false;
    out = out_fifo_.front();
    out_fifo_.pop_front();
    return true;
}

}  // namespace ntr
