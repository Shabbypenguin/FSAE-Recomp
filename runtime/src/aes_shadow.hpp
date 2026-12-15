// Shadow comparator for ntr::Aes against melonDS's DSi_AES.
// Compares per-operation mode, key slot, input/output byte counts, and an FNV-1a hash
// of output bytes. NEVER logs, prints, or hashes key material or IVs.
#pragma once

#include <cstdint>

#include "dsi_aes.hpp"

namespace ntr {

class AesShadow {
  public:
    explicit AesShadow(const uint64_t* frame_counter);
    ~AesShadow();

    void reset_slots(const uint8_t key_normal[4][16], const uint8_t key_x[4][16],
                     const uint8_t key_y[4][16], const uint8_t cur_key[16]);
    void write_iv(uint32_t offset, uint32_t val, uint32_t mask);
    void write_blkcnt(uint32_t val);
    void write_key_normal(uint32_t slot, uint32_t offset, uint32_t val, uint32_t mask);
    void write_key_x(uint32_t slot, uint32_t offset, uint32_t val, uint32_t mask);
    void write_key_y(uint32_t slot, uint32_t offset, uint32_t val, uint32_t mask);
    void write_cnt(uint32_t val);
    void write_input_fifo(uint32_t val);
    void melonds_ctr_out_block(const uint32_t words[4]);
    void read_output_fifo(uint32_t val);
    void op_done(uint32_t mode, uint32_t rem_blocks, uint32_t rem_extra);

    // Returns 0 on PASS, nonzero on mismatch or zero comparisons.
    int finish_compare() const;

    uint64_t ops_compared() const noexcept { return ops_compared_; }
    uint64_t mismatches() const noexcept { return mismatches_; }

  private:
    const uint64_t* frame_ = nullptr;
    Aes model_;

    bool op_open_ = false;
    uint64_t op_index_ = 0;
    uint32_t op_mode_ = 0;
    uint32_t op_key_slot_ = 0;
    uint64_t melonds_in_bytes_ = 0;
    uint64_t melonds_out_bytes_ = 0;
    uint64_t melonds_out_hash_ = 14695981039346656037ull;
    uint64_t melonds_fifo_reads_ = 0;

    uint64_t ops_compared_ = 0;
    uint64_t ctr_ops_ = 0;
    uint64_t ccm_skipped_ = 0;
    uint64_t tail_ops_ = 0;
    uint64_t total_in_bytes_ = 0;
    uint64_t total_out_bytes_ = 0;
    uint64_t mismatches_ = 0;
    bool has_first_mismatch_ = false;
    uint64_t first_frame_ = 0;
    uint64_t first_op_index_ = 0;
    uint32_t first_shadow_mode_ = 0;
    uint32_t first_melonds_mode_ = 0;
    uint32_t first_shadow_slot_ = 0;
    uint32_t first_melonds_slot_ = 0;
    uint64_t first_shadow_in_bytes_ = 0;
    uint64_t first_melonds_in_bytes_ = 0;
    uint64_t first_shadow_out_bytes_ = 0;
    uint64_t first_melonds_out_bytes_ = 0;
    uint64_t first_shadow_hash_ = 0;
    uint64_t first_melonds_hash_ = 0;
};

}  // namespace ntr
