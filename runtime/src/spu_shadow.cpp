#include "spu_shadow.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "SPU.h"
#include "runtime_internal.hpp"

namespace ntr {

namespace {
// Standard IMA ADPCM tables (owned here; do not reference melonDS's).
const std::uint16_t kAdpcmTable[89] = {
    0x0007, 0x0008, 0x0009, 0x000A, 0x000B, 0x000C, 0x000D, 0x000E, 0x0010, 0x0011, 0x0013, 0x0015, 0x0017,
    0x0019, 0x001C, 0x001F, 0x0022, 0x0025, 0x0029, 0x002D, 0x0032, 0x0037, 0x003C, 0x0042, 0x0049, 0x0050,
    0x0058, 0x0061, 0x006B, 0x0076, 0x0082, 0x008F, 0x009D, 0x00AD, 0x00BE, 0x00D1, 0x00E6, 0x00FD, 0x0117,
    0x0133, 0x0151, 0x0173, 0x0198, 0x01C1, 0x01EE, 0x0220, 0x0256, 0x0292, 0x02D4, 0x031C, 0x036C, 0x03C3,
    0x0424, 0x048E, 0x0502, 0x0583, 0x0610, 0x06AB, 0x0756, 0x0812, 0x08E0, 0x09C3, 0x0ABD, 0x0BD0, 0x0CFF,
    0x0E4C, 0x0FBA, 0x114C, 0x1307, 0x14EE, 0x1706, 0x1954, 0x1BDC, 0x1EA5, 0x21B6, 0x2515, 0x28CA, 0x2CDF,
    0x315B, 0x364B, 0x3BB9, 0x41B2, 0x4844, 0x4F7E, 0x5771, 0x602F, 0x69CE, 0x7462, 0x7FFF};

const signed char kAdpcmIndexTable[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

const std::int16_t kPsgTable[8][8] = {
    {-0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF,  0x7FFF},
    {-0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF,  0x7FFF,  0x7FFF},
    {-0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF},
    {-0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF},
    {-0x7FFF, -0x7FFF, -0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF},
    {-0x7FFF, -0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF},
    {-0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF,  0x7FFF},
    {-0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF}};

std::uint32_t ndsMemRead(void* ctx, std::uint32_t addr, bool* ok) {
    auto* n = static_cast<RecompNDS*>(ctx);
    if ((addr >= 0x02000000u && addr < 0x03000000u) ||
        (addr >= 0x037C0000u && addr < 0x03810000u)) {
        *ok = true;
        melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_SpuFetch);
        return n->ARM7Read32(addr);
    }
    *ok = false;
    return 0;
}
}  // namespace

SpuShadow::SpuShadow(RecompNDS* nds, std::uint64_t* frames, int channel)
    : SpuShadow(&ndsMemRead, nds, frames, channel) {}

SpuShadow::SpuShadow(MemReadFn memRead, void* memCtx, std::uint64_t* frames, int channel)
    : mem_read_(memRead), mem_ctx_(memCtx), frames_(frames), channel_(channel) {
    for (int i = 0; i < 16; i++) gen_valid_[i] = false;
}

SpuShadow::~SpuShadow() {
    if (melonDS::NtrSpu.ctx == this) {
        melonDS::NtrSpu.ctx = nullptr;
        melonDS::NtrSpu.pre_run = nullptr;
        melonDS::NtrSpu.post_run = nullptr;
        melonDS::NtrSpu.post_mix = nullptr;
        melonDS::NtrSpu.channel = -1;
    }
    ntr::log("SPU shadow (ch %d): supported=%d comparisons=%llu mismatches=%llu nonzero_ref=%llu max_abs_err=%d "
              "loops=%llu frame_boundaries=%llu matching_after_loop_frame=%llu mixer_ticks=%llu%s\n",
              channel_, supported_ ? 1 : 0, (unsigned long long)total_, (unsigned long long)mismatches_,
              (unsigned long long)nonzero_ref_ticks_, (int)max_abs_, (unsigned long long)loops_,
              (unsigned long long)frame_boundaries_, (unsigned long long)matching_after_loop_frame_,
              (unsigned long long)mixer_tick_, had_ ? "" : " (no comparisons)");
    if (have_first_)
        ntr::log("  first mismatch at mixer tick %llu err %d\n", (unsigned long long)first_tick_, (int)first_err_);
    if (channel_ == -1) {
        ntr::log("  MIX: total=%llu mismatches=%llu nonzero_ref=%llu max_abs_err=%d\n",
                  (unsigned long long)mix_total_, (unsigned long long)mix_mismatches_,
                  (unsigned long long)mix_nonzero_ref_, (int)mix_max_abs_);
        ntr::log("  per-channel coverage:");
        for (int i = 0; i < 16; i++) {
            ntr::log("    ch%02d: comparisons=%llu mismatches=%llu\n", i,
                      (unsigned long long)channel_comparisons_[i], (unsigned long long)channel_mismatches_[i]);
        }
        if (mix_have_first_)
            ntr::log("  first mix mismatch at tick %llu errL=%d errR=%d\n",
                      (unsigned long long)mix_first_tick_, (int)mix_first_err_l_, (int)mix_first_err_r_);
    }
    if (!supported_) ntr::log("  UNSUPPORTED\n");
}

bool SpuShadow::pre_run(void* ctx, std::uint32_t channel, std::uint32_t cycles, std::uint32_t cnt, std::uint32_t srcAddr,
                        std::uint16_t timerReload, std::uint32_t loopPos, std::uint32_t length, std::uint8_t volume,
                        std::uint8_t volumeShift, bool keyOn, std::int32_t* outShadow) {
    return static_cast<SpuShadow*>(ctx)->run(channel, cycles, cnt, srcAddr, timerReload, loopPos, length, volume,
                                            volumeShift, keyOn, outShadow);
}

void SpuShadow::post_run(void* ctx, std::uint32_t channel, std::uint32_t cycles, std::int32_t shadowResult,
                         std::int32_t refResult) {
    auto* self = static_cast<SpuShadow*>(ctx);
    if (self->channel_ == -1) {
        self->shadow_result_[channel] = shadowResult;
        self->channel_comparisons_[channel]++;
        if (shadowResult != refResult) self->channel_mismatches_[channel]++;
        if (refResult != 0) {
            self->channel_nonzero_ref_[channel]++;
            self->tick_channel_nonzero_[channel] = true;
        }
        return;
    }
    // single-channel mode: only the selected channel is compared
    if ((int)channel != self->channel_) return;
    self->compare(shadowResult, refResult);
}

void SpuShadow::channel_control(void* ctx, std::uint32_t channel, std::uint32_t cnt, std::uint32_t srcAddr) {
    auto* self = static_cast<SpuShadow*>(ctx);
    if (channel >= 16) return;
    if (!(cnt & (1u << 31))) {
        self->sound_group_[channel] = SoundGroup::Unknown;
        self->sound_source_[channel] = 0;
        return;
    }

    const SoundOwner owner = resolve_sound_owner(self->mem_read_, self->mem_ctx_, channel);
    if (owner.bank && owner.player >= 0 && owner.player <= 10) {
        auto& bank = owner.player == 0 ? self->bgm_bank_ : self->sfx_bank_;
        const auto other = owner.player == 0 ? self->sfx_bank_ : self->bgm_bank_;
        // A shared player can also play the other known bank; don't relabel it.
        if (owner.bank != other && owner.bank != bank) {
            if (bank) {
                self->source_groups_.clear();
                self->sound_source_.fill(0);
            }
            bank = owner.bank;
        }
    }
    SoundGroup group =
        is_low_health_beep_sequence(self->mem_read_, self->mem_ctx_, owner.bank, owner.current_sequence)
            ? SoundGroup::LowHealthBeep
            : classify_sound_group(owner.player, owner.bank, self->bgm_bank_, self->sfx_bank_);
    if (group == SoundGroup::LowHealthBeep) {
        // This owner is latched at key-on, even if the game frees its sequence track before the sample tail ends.
    } else if (group != SoundGroup::Unknown) {
        self->source_groups_.observe(srcAddr, group);
        for (unsigned i = 0; i < self->sound_group_.size(); ++i) {
            if (self->sound_group_[i] == SoundGroup::Unknown && self->sound_source_[i] == srcAddr) {
                self->sound_group_[i] = self->source_groups_.find(srcAddr);
                if (std::getenv("KQ9E_AUDIO_GROUP_TRACE"))
                    ntr::log("SPU group backfill: frame=%llu ch=%u src=%08x group=%u\n",
                             (unsigned long long)(self->frames_ ? *self->frames_ : 0), i, srcAddr,
                             unsigned(self->sound_group_[i]));
            }
        }
    } else if (!owner.bank) {
        group = self->source_groups_.find(srcAddr);
        const auto bank = group == SoundGroup::Music ? self->bgm_bank_ : self->sfx_bank_;
        if (group != SoundGroup::Unknown && !sound_bank_active(self->mem_read_, self->mem_ctx_, bank)) {
            self->source_groups_.clear();
            group = SoundGroup::Unknown;
        }
    }
    const bool observed_source = !owner.bank && group != SoundGroup::Unknown;
    self->sound_group_[channel] = group;
    self->sound_source_[channel] = srcAddr;
    if (std::getenv("KQ9E_AUDIO_GROUP_TRACE"))
        ntr::log("SPU group key-on: frame=%llu ch=%u player=%d track=%d trackptr=%08x cur=%08x bank=%08x src=%08x group=%u%s\n",
                 (unsigned long long)(self->frames_ ? *self->frames_ : 0), channel, owner.player, owner.track,
                 owner.track_ptr, owner.current_sequence, owner.bank, srcAddr, unsigned(group),
                 observed_source ? " observed-source" : "");
    if (group == SoundGroup::Unknown && !self->sound_owner_warning_logged_) {
        self->sound_owner_warning_logged_ = true;
        ntr::log("SPU audio gain: channel %u ownership unresolved at key-on; applying master gain only\n", channel);
    }
}

void SpuShadow::post_mix(void* ctx, std::uint16_t mixerCnt, std::uint8_t masterVolume, std::uint16_t bias,
                         bool applyBias, bool mute, bool degrade10Bit, std::int32_t refLeft, std::int32_t refRight) {
    auto* self = static_cast<SpuShadow*>(ctx);
    if (self->channel_ != -1) return;  // only mixer mode
    self->mix_total_++;
    self->mixer_tick_++;
    self->had_ = true;
    // count channels with nonzero reference this tick
    int nz_this_tick = 0;
    for (int i = 0; i < 16; i++) if (self->tick_channel_nonzero_[i]) nz_this_tick++;
    if (nz_this_tick >= 2) self->mix_simultaneous_nonzero_ticks_++;
    for (int i = 0; i < 16; i++) self->tick_channel_nonzero_[i] = false;
    // compute shadow mix from stored per-channel results
    // pan is stored per channel from cnt during pre_run
    // First, compute per-channel shadow outputs already in shadow_result_ (volume applied).
    // Apply pan to sum.
    self->music_gain_.set_target(self->music_gain_target_.load(std::memory_order_relaxed));
    self->sfx_gain_.set_target(self->sfx_gain_target_.load(std::memory_order_relaxed));
    self->low_health_gain_.set_target(self->low_health_gain_target_.load(std::memory_order_relaxed));
    const std::uint32_t music_gain = self->music_gain_.advance();
    const std::uint32_t sfx_gain = self->sfx_gain_.advance();
    const std::uint32_t low_health_gain = self->low_health_gain_.advance();
    std::int64_t left = 0, right = 0;
    const unsigned direct_left = (mixerCnt >> 8) & 3;
    const unsigned direct_right = (mixerCnt >> 10) & 3;
    for (int i = 0; i < 16; i++) {
        std::int32_t ch = self->shadow_result_[i];
        if (self->sound_group_[i] == SoundGroup::Music)
            ch = scale_audio_sample(ch, music_gain);
        else if (self->sound_group_[i] == SoundGroup::LowHealthBeep) {
            const std::uint32_t combined_gain = combined_audio_gain(sfx_gain, low_health_gain);
            ch = scale_audio_sample(ch, combined_gain);
        } else if (self->sound_group_[i] == SoundGroup::SoundEffects)
            ch = scale_audio_sample(ch, sfx_gain);
        std::uint8_t pan = self->pan_[i];
        // Bits 12/13 exclude channels 1/3 only from the main mixer, not direct outputs.
        const unsigned route = i == 1 ? 1 : i == 3 ? 2 : 0;
        const bool mixed = !(route & (mixerCnt >> 12));
        if (direct_left ? (direct_left & route) != 0 : mixed)
            left += ((std::int64_t)ch * (128 - pan)) >> 10;
        if (direct_right ? (direct_right & route) != 0 : mixed)
            right += ((std::int64_t)ch * pan) >> 10;
    }

    // output select based on mixer Cnt
    std::int32_t leftoutput = 0, rightoutput = 0;
    if (mixerCnt & (1 << 15)) {
        leftoutput = (std::int32_t)left;
        rightoutput = (std::int32_t)right;
    }

    leftoutput = (std::int32_t)(((std::int64_t)leftoutput * masterVolume) >> 7);
    rightoutput = (std::int32_t)(((std::int64_t)rightoutput * masterVolume) >> 7);

    leftoutput >>= 8;
    rightoutput >>= 8;

    if (applyBias) {
        leftoutput += (bias << 6) - 0x8000;
        rightoutput += (bias << 6) - 0x8000;
    }

    std::int16_t outL = 0, outR = 0;
    if (mute) {
        outL = 0; outR = 0;
    } else {
        auto clamp16 = [](std::int32_t v) -> std::int16_t {
            if (v < -0x8000) return (std::int16_t)-0x8000;
            if (v > 0x7FFF) return (std::int16_t)0x7FFF;
            return (std::int16_t)v;
        };
        outL = clamp16(leftoutput);
        outR = clamp16(rightoutput);
    }

    // The comparison below stays pre-degrade, where melonDS's post_mix tap sits (docs/TESTING.md):
    // `compare` must keep measuring exactly what it measured before this slice. The host stream is
    // a separate copy, and it does get the 10-bit truncation, because that is the DS/DS-Lite DAC's
    // behaviour and not melonDS's invention -- omitting it would make our output less like the
    // hardware, not more independent of melonDS.
    if (self->collect_output_) {
        std::int16_t dl = outL, dr = outR;
        if (degrade10Bit) {
            dl = (std::int16_t)(((std::uint16_t)dl) & 0xFFC0u);
            dr = (std::int16_t)(((std::uint16_t)dr) & 0xFFC0u);
        }
        // Bounded: the runtime drains this every frame. The cap only matters if a host stops
        // consuming audio entirely, and dropping the oldest is better than growing without limit.
        if (self->out_fifo_.size() >= kOutFifoCap) self->out_fifo_.clear();
        self->out_fifo_.push_back({dl, dr});
    }

    self->last_mix_left_ = outL;
    self->last_mix_right_ = outR;
    std::int32_t errL = (std::int32_t)outL - refLeft;
    std::int32_t errR = (std::int32_t)outR - refRight;
    if (errL != 0 || errR != 0) {
        self->mix_mismatches_++;
        if (!self->mix_have_first_) {
            self->mix_have_first_ = true;
            self->mix_first_tick_ = self->mix_total_;
            self->mix_first_err_l_ = errL;
            self->mix_first_err_r_ = errR;
        }
    }
    int aL = std::abs(errL), aR = std::abs(errR);
    if (aL > self->mix_max_abs_) self->mix_max_abs_ = aL;
    if (aR > self->mix_max_abs_) self->mix_max_abs_ = aR;
    if (refLeft != 0 || refRight != 0) self->mix_nonzero_ref_++;
}

void SpuShadow::start(State& s, int type) {
    s.timer = s.timerReload;
    if (type == 3) s.pos = -1;
    else s.pos = -3;
    s.noiseVal = 0x7FFF;
    s.curSample = 0;
    s.fifoReadPos = 0;
    s.fifoWritePos = 0;
    s.fifoReadOffset = 0;
    s.fifoLevel = 0;
    s.adpcmVal = 0; s.adpcmIndex = 0; s.adpcmValLoop = 0; s.adpcmIndexLoop = 0; s.adpcmCurByte = 0;
    if (type != 3) {
        bool ok = true;
        fifoBufferData(s, ok);
        fifoBufferData(s, ok);
        if (!ok) supported_ = false;
    }
}

void SpuShadow::fifoBufferData(State& s, bool& ok) {
    std::uint32_t totallen = s.loopPos + s.length;
    if (s.length == 0 || totallen < 16) {
        ok = false;
        return;
    }
    if (s.fifoReadOffset > totallen) {
        ok = false;
        return;
    }
    std::uint32_t repeat = (s.cnt >> 27) & 0x3;
    if (s.fifoReadOffset >= totallen) {
        if (repeat & 1) s.fifoReadOffset = s.loopPos;
        else if (repeat & 2) return;  // one-shot done
        else {
            ok = false;
            return;
        }
    }
    if (s.fifoReadOffset > totallen) {
        ok = false;
        return;
    }
    std::uint32_t burstlen = 16;
    if (s.fifoReadOffset + 16 > totallen) burstlen = totallen - s.fifoReadOffset;
    if (burstlen == 0) return;
    burstlen &= ~0x3u;
    if (burstlen == 0) return;

    if (s.srcAddr + s.fifoReadOffset >= 0x00004000u) {
        for (std::uint32_t i = 0; i < burstlen; i += 4) {
            bool rok = true;
            std::uint32_t v = mem_read_(mem_ctx_, s.srcAddr + s.fifoReadOffset, &rok);
            if (!rok) {
                ok = false;
                return;
            }
            s.fifo[s.fifoWritePos] = v;
            s.fifoReadOffset += 4;
            s.fifoWritePos = (s.fifoWritePos + 1) & 0x7;
        }
    } else {
        for (std::uint32_t i = 0; i < burstlen; i += 4) {
            s.fifo[s.fifoWritePos] = 0;
            s.fifoReadOffset += 4;
            s.fifoWritePos = (s.fifoWritePos + 1) & 0x7;
        }
    }
    s.fifoLevel += burstlen;
}

template <typename T>
T SpuShadow::fifoReadData(State& s) {
    T ret = *reinterpret_cast<T*>(&reinterpret_cast<std::uint8_t*>(s.fifo)[s.fifoReadPos]);
    s.fifoReadPos += sizeof(T);
    s.fifoReadPos &= 0x1F;
    s.fifoLevel -= sizeof(T);
    if (s.fifoLevel <= 16) {
        bool ok = true;
        fifoBufferData(s, ok);
        if (!ok) supported_ = false;
    }
    return ret;
}

void SpuShadow::log_unsupported_detail(std::uint32_t idx) {
    if (unsupported_detail_logged_) return;
    unsupported_detail_logged_ = true;
    const State& s = states_[idx];
    ntr::log("spu shadow: unsupported voice detail (ch %u): type=%u repeat=%u cnt=%08x srcAddr=%08x loopPos=%08x length=%08x\n",
             idx, (s.cnt >> 29) & 0x3, (s.cnt >> 27) & 0x3, s.cnt, s.srcAddr, s.loopPos, s.length);
}

bool SpuShadow::run(std::uint32_t idx, std::uint32_t cycles, std::uint32_t cnt, std::uint32_t srcAddr, std::uint16_t timerReload,
                    std::uint32_t loopPos, std::uint32_t length, std::uint8_t volume, std::uint8_t volumeShift,
                    bool keyOn, std::int32_t* outShadow) {
    if (channel_ >= 0) mixer_tick_++;
    if (idx >= 16) { *outShadow = 0; return false; }

    State& s = states_[idx];
    s.cnt = cnt;
    s.srcAddr = srcAddr;
    s.timerReload = timerReload;
    s.loopPos = loopPos;
    s.length = length;
    s.volume = volume;
    s.volumeShift = volumeShift;
    pan_[idx] = (std::uint8_t)((cnt >> 16) & 0x7F);
    if (pan_[idx] == 127) pan_[idx]++;

    std::uint32_t type = (cnt >> 29) & 0x3;
    if (!(cnt & (1u << 31))) sound_group_[idx] = SoundGroup::Unknown;


    // Mirror melonDS SPUChannel::DoRun / Run<type> eligibility:
    //   - disabled channel -> 0
    //   - (type < 3) with (Length+LoopPos) < 16 -> 0
    //   - type 3 on channels < 8 -> 0 (DoRun's default case; still supported)
    bool eligible = true;
    if (!(cnt & (1u << 31))) eligible = false;
    else if (type < 3 && (length + loopPos) < 16) eligible = false;

    if (keyOn) {
        if (idx == (std::uint32_t)channel_ && channel_ >= 0) {
            loop_crossed_ = false;
            have_prev_frames_ = false;
        }
        if (eligible) gen_valid_[idx] = true;
        else gen_valid_[idx] = false;
    } else {
        if (!eligible) gen_valid_[idx] = false;
    }

    if (!eligible || !gen_valid_[idx]) {
        shadow_result_[idx] = 0;
        *outShadow = 0;
        return false;
    }

    if (channel_ >= 0 && idx == (std::uint32_t)channel_ && frames_) {
        if (have_prev_frames_ && *frames_ != prev_frames_) frame_boundaries_++;
        prev_frames_ = *frames_;
        have_prev_frames_ = true;
    }

    if (keyOn) start(states_[idx], type);
    if (!supported_) {
        log_unsupported_detail(idx);
        shadow_result_[idx] = 0;
        *outShadow = 0;
        return false;
    }

    State& st = states_[idx];
    looped_this_run_ = false;

    st.timer += cycles;
    while (st.timer >> 16) {
        st.timer = st.timerReload + (st.timer - 0x10000);

        if (type == 3) {
            if (idx >= 14) {
                // Noise (type 3, channels 14-15)
                if (st.noiseVal & 0x1) {
                    st.noiseVal = (st.noiseVal >> 1) ^ 0x6000;
                    st.curSample = -0x7FFF;
                } else {
                    st.noiseVal >>= 1;
                    st.curSample = 0x7FFF;
                }
            } else if (idx >= 8) {
                // Pulse / PSG (type 3, channels 8-13)
                st.pos++;
                std::uint32_t duty = (st.cnt >> 24) & 0x7;
                st.curSample = kPsgTable[duty][st.pos & 0x7];
            } else {
                // type 3 on channels < 8: DoRun's default case returns 0
                st.curSample = 0;
            }
        } else if (type == 0) {
            // PCM8
            st.pos++;
            if (st.pos >= 0) {
                if (static_cast<std::uint32_t>(st.pos) >= (st.loopPos + st.length)) {
                    std::uint32_t rmode = (st.cnt >> 27) & 0x3;
                    if (rmode & 1) {
                        st.pos = (std::int32_t)st.loopPos;
                        looped_this_run_ = true;
                    } else if (rmode & 2) {
                        st.curSample = 0;
                        st.cnt &= ~(1u << 31);
                        break;
                    }
                    // manual repeat (0): melonDS falls through and reads the next byte
                }
                std::int8_t val = static_cast<std::int8_t>(fifoReadData<std::uint8_t>(st));
                st.curSample = static_cast<std::int16_t>(val << 8);
            }
        } else if (type == 1) {
            // PCM16
            st.pos++;
            if (st.pos >= 0) {
                if (static_cast<std::uint32_t>(st.pos << 1) >= (st.loopPos + st.length)) {
                    std::uint32_t rmode = (st.cnt >> 27) & 0x3;
                    if (rmode & 1) {
                        st.pos = (std::int32_t)(st.loopPos >> 1);
                        looped_this_run_ = true;
                    } else if (rmode & 2) {
                        st.curSample = 0;
                        st.cnt &= ~(1u << 31);
                        break;
                    }
                    // manual repeat (0): melonDS falls through and reads the next sample
                }
                st.curSample = fifoReadData<std::int16_t>(st);
            }
        } else {
            // ADPCM (type 2)
            st.pos++;
            if (st.pos < 8) {
                if (st.pos == 0) {
                    std::uint32_t header = fifoReadData<std::uint32_t>(st);
                    st.adpcmVal = (std::int32_t)(std::int16_t)(header & 0xFFFFu);
                    st.adpcmIndex = (header >> 16) & 0x7F;
                    if (st.adpcmIndex > 88) st.adpcmIndex = 88;
                    st.adpcmValLoop = st.adpcmVal;
                    st.adpcmIndexLoop = st.adpcmIndex;
                }
            } else {
                if (static_cast<std::uint32_t>(st.pos >> 1) >= (st.loopPos + st.length)) {
                    std::uint32_t rmode = (st.cnt >> 27) & 0x3;
                    if (rmode & 1) {
                        st.pos = (std::int32_t)(st.loopPos << 1);
                        st.adpcmVal = st.adpcmValLoop;
                        st.adpcmIndex = st.adpcmIndexLoop;
                        st.adpcmCurByte = fifoReadData<std::uint8_t>(st);
                        looped_this_run_ = true;
                    } else if (rmode & 2) {
                        st.curSample = 0;
                        st.cnt &= ~(1u << 31);
                        break;
                    }
                    // manual repeat (0): melonDS falls through keeping the last ADPCMVal
                } else {
                    if (!(st.pos & 0x1)) st.adpcmCurByte = fifoReadData<std::uint8_t>(st);
                    else st.adpcmCurByte >>= 4;

                    std::uint16_t val = kAdpcmTable[st.adpcmIndex];
                    std::uint16_t diff = val >> 3;
                    if (st.adpcmCurByte & 0x1) diff += (val >> 2);
                    if (st.adpcmCurByte & 0x2) diff += (val >> 1);
                    if (st.adpcmCurByte & 0x4) diff += val;

                    if (st.adpcmCurByte & 0x8) {
                        st.adpcmVal -= diff;
                        if (st.adpcmVal < -0x7FFF) st.adpcmVal = -0x7FFF;
                    } else {
                        st.adpcmVal += diff;
                        if (st.adpcmVal > 0x7FFF) st.adpcmVal = 0x7FFF;
                    }

                    st.adpcmIndex += kAdpcmIndexTable[st.adpcmCurByte & 0x7];
                    if (st.adpcmIndex < 0) st.adpcmIndex = 0;
                    else if (st.adpcmIndex > 88) st.adpcmIndex = 88;

                    if (st.pos == (std::int32_t)(st.loopPos << 1)) {
                        st.adpcmValLoop = st.adpcmVal;
                        st.adpcmIndexLoop = st.adpcmIndex;
                    }
                }
                st.curSample = (std::int16_t)st.adpcmVal;
            }
        }

        if (!(st.cnt & (1u << 31))) break;
        if (!supported_) {
            log_unsupported_detail(idx);
            shadow_result_[idx] = 0;
            *outShadow = 0;
            return false;
        }
    }

    if (!supported_) {
        log_unsupported_detail(idx);
        shadow_result_[idx] = 0;
        *outShadow = 0;
        return false;
    }

    std::int32_t val = st.curSample;
    val <<= st.volumeShift;
    val *= st.volume;

    if (looped_this_run_ && channel_ >= 0 && idx == (std::uint32_t)channel_) {
        loops_++;
        if (!loop_crossed_ && frames_) loop_cross_frame_ = *frames_;
        loop_crossed_ = true;
    }

    shadow_result_[idx] = val;
    *outShadow = val;
    return true;
}

void SpuShadow::compare(std::int32_t shadow, std::int32_t ref) {
    total_++;
    had_ = true;
    if (ref != 0) nonzero_ref_ticks_++;
    std::int32_t err = shadow - ref;
    if (err != 0) {
        mismatches_++;
        if (!have_first_) {
            have_first_ = true;
            first_tick_ = mixer_tick_;
            first_err_ = err;
        }
    }
    if (std::abs(err) > max_abs_) max_abs_ = std::abs(err);
    if (loop_crossed_ && gen_valid_[channel_ >= 0 ? channel_ : 0] && frames_ && *frames_ > loop_cross_frame_ && err == 0)
        matching_after_loop_frame_++;
}

std::uint32_t SpuShadow::memRead(std::uint32_t addr, bool* ok) {
    return mem_read_(mem_ctx_, addr, ok);
}

int SpuShadow::finish_compare() const {
    if (channel_ == -1) {
        // mixer mode
        const char* reason = nullptr;
        int contributing = 0;
        for (int i = 0; i < 16; i++) if (channel_comparisons_[i] > 0) contributing++;
        int nonzero_channels = 0;
        for (int i = 0; i < 16; i++) if (channel_nonzero_ref_[i] > 0) nonzero_channels++;
        std::uint64_t per_channel_mm = 0;
        for (int i = 0; i < 16; i++) per_channel_mm += channel_mismatches_[i];
        if (!supported_) reason = "unsupported key-on or format (sample-memory read failure)";
        else if (mix_total_ == 0) reason = "no mix comparisons (zero coverage)";
        else if (mix_nonzero_ref_ == 0) reason = "no nonzero reference mix ticks";
        else if (nonzero_channels < 2) reason = "fewer than 2 channels with nonzero reference output";
        else if (mix_simultaneous_nonzero_ticks_ == 0) reason = "no tick with two simultaneously nonzero channels";
        else if (contributing < 2) reason = "degenerate coverage (fewer than 2 channels contributed)";
        else if (mix_mismatches_ != 0) reason = "mix mismatches";
        else if (per_channel_mm != 0) reason = "per-channel mismatches";
        if (reason) {
            ntr::log("SPU shadow finish_compare (mix): FAIL (%s): supported=%d total=%llu nonzero_ref=%llu "
                      "mix_mismatches=%llu per_channel_mismatches=%llu contributing=%d\n",
                      reason, supported_ ? 1 : 0, (unsigned long long)mix_total_,
                      (unsigned long long)mix_nonzero_ref_, (unsigned long long)mix_mismatches_,
                      (unsigned long long)per_channel_mm, contributing);
            return 1;
        }
        return 0;
    }
    const char* reason = nullptr;
    if (!supported_) reason = "unsupported key-on or format (sample-memory read failure)";
    else if (total_ == 0) reason = "no comparisons (zero coverage)";
    else if (nonzero_ref_ticks_ == 0) reason = "no nonzero reference ticks";
    else if (mismatches_ != 0) reason = "mismatches";
    if (reason) {
        ntr::log("SPU shadow finish_compare: FAIL (%s): supported=%d total=%llu nonzero_ref=%llu mismatches=%llu\n",
                  reason, supported_ ? 1 : 0, (unsigned long long)total_, (unsigned long long)nonzero_ref_ticks_,
                  (unsigned long long)mismatches_);
        return 1;
    }
    return 0;
}


std::vector<std::uint8_t> SpuShadow::save_state() const {
    std::vector<std::uint8_t> out;
    const std::size_t base = sizeof(states_) + sizeof(gen_valid_) + 1 + 1 + 4;
    out.resize(base + sizeof(sound_group_) + sizeof(sound_source_) + sizeof(bgm_bank_) + sizeof(sfx_bank_) +
               out_fifo_.size() * sizeof(OutSample));
    std::size_t off = 0;
    std::memcpy(out.data() + off, states_.data(), sizeof(states_)); off += sizeof(states_);
    std::memcpy(out.data() + off, gen_valid_.data(), sizeof(gen_valid_)); off += sizeof(gen_valid_);
    out[off++] = supported_ ? 1 : 0;
    out[off++] = collect_output_ ? 1 : 0;
    std::uint32_t n = (std::uint32_t)out_fifo_.size();
    std::memcpy(out.data() + off, &n, 4); off += 4;
    std::memcpy(out.data() + off, sound_group_.data(), sizeof(sound_group_)); off += sizeof(sound_group_);
    std::memcpy(out.data() + off, sound_source_.data(), sizeof(sound_source_)); off += sizeof(sound_source_);
    std::memcpy(out.data() + off, &bgm_bank_, sizeof(bgm_bank_)); off += sizeof(bgm_bank_);
    std::memcpy(out.data() + off, &sfx_bank_, sizeof(sfx_bank_)); off += sizeof(sfx_bank_);
    if (n) std::memcpy(out.data() + off, out_fifo_.data(), n * sizeof(OutSample));
    return out;
}

void SpuShadow::load_state(const std::uint8_t* data, std::size_t len) {
    if (!data) return;
    const std::size_t minsz = sizeof(states_) + sizeof(gen_valid_) + 1 + 1 + 4;
    if (len < minsz) return;
    std::size_t off = 0;
    std::memcpy(states_.data(), data + off, sizeof(states_)); off += sizeof(states_);
    std::memcpy(gen_valid_.data(), data + off, sizeof(gen_valid_)); off += sizeof(gen_valid_);
    supported_ = (data[off++] != 0);
    collect_output_ = (data[off++] != 0);
    std::uint32_t n = 0;
    std::memcpy(&n, data + off, 4); off += 4;
    const std::size_t extended =
        minsz + sizeof(sound_group_) + sizeof(sound_source_) + sizeof(bgm_bank_) + sizeof(sfx_bank_);
    if (len >= extended) {
        std::memcpy(sound_group_.data(), data + off, sizeof(sound_group_)); off += sizeof(sound_group_);
        std::memcpy(sound_source_.data(), data + off, sizeof(sound_source_)); off += sizeof(sound_source_);
        std::memcpy(&bgm_bank_, data + off, sizeof(bgm_bank_)); off += sizeof(bgm_bank_);
        std::memcpy(&sfx_bank_, data + off, sizeof(sfx_bank_)); off += sizeof(sfx_bank_);
    } else {
        sound_group_.fill(SoundGroup::Unknown);
        sound_source_.fill(0);
        bgm_bank_ = sfx_bank_ = 0;
    }
    // The source-owner lookup is ephemeral host-side evidence. Rebuild it from subsequent key-ons,
    // while preserving each active channel's latched group above.
    source_groups_.clear();
    out_fifo_.clear();
    if (n && off + n * sizeof(OutSample) <= len) {
        out_fifo_.resize(n);
        std::memcpy(out_fifo_.data(), data + off, n * sizeof(OutSample));
    }
}

}  // namespace ntr
