#include "aes_shadow.hpp"

#include "runtime_internal.hpp"
#include "DSi_AES.h"

namespace ntr {

namespace {

constexpr uint64_t kFnvOffset = 14695981039346656037ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;

void fnv_word(uint64_t& h, uint32_t w) noexcept {
    h ^= uint8_t(w & 0xFFu);
    h *= kFnvPrime;
    h ^= uint8_t((w >> 8) & 0xFFu);
    h *= kFnvPrime;
    h ^= uint8_t((w >> 16) & 0xFFu);
    h *= kFnvPrime;
    h ^= uint8_t((w >> 24) & 0xFFu);
    h *= kFnvPrime;
}

}  // namespace

AesShadow::AesShadow(const uint64_t* frame_counter) : frame_(frame_counter) {}

AesShadow::~AesShadow() {
    if (melonDS::NtrAes.ctx == this) melonDS::NtrAes = {};
}

void AesShadow::reset_slots(const uint8_t key_normal[4][16], const uint8_t key_x[4][16],
                            const uint8_t key_y[4][16], const uint8_t cur_key[16]) {
    model_.reset_slots(key_normal, key_x, key_y, cur_key);
    op_open_ = false;
    melonds_in_bytes_ = 0;
    melonds_out_bytes_ = 0;
    melonds_out_hash_ = kFnvOffset;
    melonds_fifo_reads_ = 0;
}

void AesShadow::write_iv(uint32_t offset, uint32_t val, uint32_t mask) { model_.write_iv(offset, val, mask); }
void AesShadow::write_blkcnt(uint32_t val) { model_.write_blkcnt(val); }
void AesShadow::write_key_normal(uint32_t slot, uint32_t offset, uint32_t val, uint32_t mask) {
    model_.write_key_normal(slot, offset, val, mask);
}
void AesShadow::write_key_x(uint32_t slot, uint32_t offset, uint32_t val, uint32_t mask) {
    model_.write_key_x(slot, offset, val, mask);
}
void AesShadow::write_key_y(uint32_t slot, uint32_t offset, uint32_t val, uint32_t mask) {
    model_.write_key_y(slot, offset, val, mask);
}

void AesShadow::write_cnt(uint32_t val) {
    const bool started = model_.write_cnt(val);
    if (started) {
        op_open_ = true;
        op_mode_ = (val >> 28) & 0x3u;
        op_key_slot_ = model_.key_slot();
        melonds_in_bytes_ = 0;
        melonds_out_bytes_ = 0;
        melonds_out_hash_ = kFnvOffset;
        melonds_fifo_reads_ = 0;
    }
}

void AesShadow::write_input_fifo(uint32_t val) {
    if (op_open_) melonds_in_bytes_ += 4;
    model_.write_input_fifo(val);
}

void AesShadow::melonds_ctr_out_block(const uint32_t words[4]) {
    if (!op_open_) return;
    for (int i = 0; i < 4; ++i) {
        fnv_word(melonds_out_hash_, words[i]);
        melonds_out_bytes_ += 4;
    }
}

void AesShadow::read_output_fifo(uint32_t /*val*/) {
    if (op_open_) ++melonds_fifo_reads_;
}

void AesShadow::op_done(uint32_t mode, uint32_t rem_blocks, uint32_t rem_extra) {
    if (!op_open_) return;
    op_open_ = false;
    const uint64_t idx = op_index_++;
    const uint64_t frame = frame_ ? *frame_ : 0;

    if (mode < 2) {
        ++ccm_skipped_;
        return;
    }

    ++ops_compared_;
    ++ctr_ops_;

    const uint32_t s_mode = model_.mode();
    const uint32_t s_slot = model_.key_slot();
    const uint64_t s_in = model_.op_in_bytes();
    const uint64_t s_out = model_.op_out_bytes();
    const uint64_t s_hash = model_.op_out_hash();

    if ((s_in % 16) != 0 || (s_out % 16) != 0) ++tail_ops_;

    const bool mismatch = (s_mode != mode) || (s_slot != op_key_slot_) || (s_in != melonds_in_bytes_) ||
                          (s_out != melonds_out_bytes_) || (s_hash != melonds_out_hash_) ||
                          (rem_blocks != 0) || (rem_extra != 0);
    total_in_bytes_ += s_in;
    total_out_bytes_ += s_out;
    if (mismatch) {
        ++mismatches_;
        if (!has_first_mismatch_) {
            has_first_mismatch_ = true;
            first_frame_ = frame;
            first_op_index_ = idx;
            first_shadow_mode_ = s_mode;
            first_melonds_mode_ = mode;
            first_shadow_slot_ = s_slot;
            first_melonds_slot_ = op_key_slot_;
            first_shadow_in_bytes_ = s_in;
            first_melonds_in_bytes_ = melonds_in_bytes_;
            first_shadow_out_bytes_ = s_out;
            first_melonds_out_bytes_ = melonds_out_bytes_;
            first_shadow_hash_ = s_hash;
            first_melonds_hash_ = melonds_out_hash_;
        }
    }
}

int AesShadow::finish_compare() const {
    if (ops_compared_ == 0) {
        ntr::log("AES shadow finish_compare: FAIL (zero comparisons)\n");
        return 1;
    }
    if (mismatches_ != 0) {
        ntr::log("AES shadow first mismatch: frame=%llu op=%llu mode=%u/%u slot=%u/%u "
                 "in_bytes=%llu/%llu out_bytes=%llu/%llu shadow_hash=%016llx melonds_hash=%016llx\n",
                 (unsigned long long)first_frame_, (unsigned long long)first_op_index_,
                 first_shadow_mode_, first_melonds_mode_, first_shadow_slot_, first_melonds_slot_,
                 (unsigned long long)first_shadow_in_bytes_, (unsigned long long)first_melonds_in_bytes_,
                 (unsigned long long)first_shadow_out_bytes_, (unsigned long long)first_melonds_out_bytes_,
                 (unsigned long long)first_shadow_hash_, (unsigned long long)first_melonds_hash_);
        ntr::log("AES shadow finish_compare: FAIL (mismatches=%llu ops=%llu in_bytes=%llu out_bytes=%llu)\n",
                 (unsigned long long)mismatches_, (unsigned long long)ops_compared_,
                 (unsigned long long)total_in_bytes_, (unsigned long long)total_out_bytes_);
        return 1;
    }
    ntr::log("AES shadow finish_compare: PASS: ops=%llu ctr_ops=%llu ccm_skipped=%llu tail_ops=%llu "
             "in_bytes=%llu out_bytes=%llu mismatches=0\n",
             (unsigned long long)ops_compared_, (unsigned long long)ctr_ops_,
             (unsigned long long)ccm_skipped_, (unsigned long long)tail_ops_,
             (unsigned long long)total_in_bytes_, (unsigned long long)total_out_bytes_);
    return 0;
}

}  // namespace ntr
