// melonDS-free DSi AES-CTR engine model with the 4-slot key model.
//
// Models only what the storage census proved KQ9E uses:
//   - AES-CTR mode (AESMode == 2 or 3)
//   - 4 key slots (KeyNormal, KeyX, KeyY, DeriveNormalKey via ROL128((X ^ Y) + C, 42))
//   - 128-bit big-endian counter increment per 16-byte block and arbitrary byte-length tails
//   - FIFO/NDMA word streaming (4-word blocks -> 4-word output)
//
// Deliberately NOT implemented (0 uses in the 9,000-frame KQ9E census):
//   - CCM decrypt/encrypt (AESMode 0 / 1), RemExtra AAD blocks, MAC verification/output
//   - IRQ2_DSi_AES raising (Cnt bit 30)
//   - Direct NDMA 0x2A/0x2B scheduling
//
// Key material is NEVER logged, printed, or hardcoded in this module.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>

#include "ntr/aes.hpp"

namespace ntr {

class Aes {
  public:
    Aes();

    void reset_slots(const uint8_t key_normal[4][16], const uint8_t key_x[4][16],
                     const uint8_t key_y[4][16], const uint8_t cur_key[16]);

    void write_iv(uint32_t offset, uint32_t val, uint32_t mask);
    void write_blkcnt(uint32_t val);
    void write_key_normal(uint32_t slot, uint32_t offset, uint32_t val, uint32_t mask);
    void write_key_x(uint32_t slot, uint32_t offset, uint32_t val, uint32_t mask);
    void write_key_y(uint32_t slot, uint32_t offset, uint32_t val, uint32_t mask);

    // Returns true if this write started a new AES operation (rising edge of bit 31).
    bool write_cnt(uint32_t val);

    // Feeds one 32-bit word into the input FIFO; processes a CTR block when 4 words accumulate.
    void write_input_fifo(uint32_t val);

    // Pops one 32-bit word from the output FIFO (returns false if empty).
    bool read_output_fifo(uint32_t& out);

    // Standalone CTR transform over arbitrary byte lengths (including non-block-multiple tails).
    // `key_le` and `iv_le` are in DSi MMIO register byte order (little-endian).
    // `ctr_be` is updated to the next counter block so streaming calls match contiguous calls.
    static void ctr_xcrypt_bytes(const Aes128& cipher, std::array<uint8_t, 16>& ctr_be,
                                 const uint8_t* in, uint8_t* out, size_t len);

    // Helper: byte-swap 128-bit value between DSi MMIO register order and AES big-endian order.
    static void bswap128(uint8_t out[16], const uint8_t in[16]) noexcept;

    // Key derivation matching DSi hardware: normal = ROL128((X ^ Y) + C, 42) in register order.
    static void derive_normal_key(const uint8_t key_x[16], const uint8_t key_y[16], uint8_t out[16]) noexcept;

    bool op_active() const noexcept { return op_active_; }
    bool is_ctr() const noexcept { return aes_mode_ >= 2; }
    uint32_t mode() const noexcept { return aes_mode_; }
    uint32_t key_slot() const noexcept { return key_slot_; }
    uint32_t in_dma_size() const noexcept { return in_dma_size_; }
    uint32_t out_dma_size() const noexcept { return out_dma_size_; }
    uint32_t rem_blocks() const noexcept { return rem_blocks_; }
    uint32_t rem_extra() const noexcept { return rem_extra_; }
    size_t output_fifo_level() const noexcept { return out_fifo_.size(); }
    uint64_t op_in_bytes() const noexcept { return op_in_bytes_; }
    uint64_t op_out_bytes() const noexcept { return op_out_bytes_; }
    uint64_t op_out_hash() const noexcept { return op_out_hash_; }

  private:
    static void write_masked(uint8_t dst[16], uint32_t offset, uint32_t val, uint32_t mask) noexcept;
    void process_ctr_block();
    void hash_output_word(uint32_t w) noexcept;

    uint32_t cnt_ = 0;
    uint32_t blk_cnt_ = 0;
    uint32_t rem_blocks_ = 0;
    uint32_t rem_extra_ = 0;
    uint32_t aes_mode_ = 0;
    uint32_t key_slot_ = 0;
    uint32_t in_dma_size_ = 0;
    uint32_t out_dma_size_ = 0;
    bool op_active_ = false;

    uint8_t iv_[16]{};
    uint8_t key_normal_[4][16]{};
    uint8_t key_x_[4][16]{};
    uint8_t key_y_[4][16]{};
    uint8_t cur_key_[16]{};

    std::array<uint8_t, 16> ctr_be_{};
    std::unique_ptr<Aes128> cipher_;

    std::deque<uint32_t> in_fifo_;
    std::deque<uint32_t> out_fifo_;

    uint64_t op_in_bytes_ = 0;
    uint64_t op_out_bytes_ = 0;
    uint64_t op_out_hash_ = 14695981039346656037ull;  // FNV-1a offset basis
};

}  // namespace ntr
