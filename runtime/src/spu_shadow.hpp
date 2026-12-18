// Native SPU shadow comparator (M9): an optional, single-channel shadow that runs in parallel with
// melonDS's SPU and compares its per-channel result against the reference, plus an optional full-mixer
// comparison (all 16 channels -> L/R) when NTR_SPU_CHANNEL=-1 / NTR_SPU_MIX=1. Enabled only by
// NTR_SPU=compare; default authoritative melonDS (no tap work beyond a null check).
//
// Scope: PCM8 (type 0), PCM16 (type 1), ADPCM (type 2), pulse/PSG (type 3, channels 8-13) and noise
// (type 3, channels 14-15), mirroring melonDS's SPUChannel. Type 3 on channels < 8 returns 0 (melonDS
// DoRun's default case). Reverb, capture, microphone and DSP output are out of scope. Pre-pan for
// per-channel; full pan+master volume for mixer mode.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "DSi.h"
#include "audio_gain.hpp"

namespace ntr {

class RecompNDS;

class SpuShadow {
public:
    using MemReadFn = std::uint32_t (*)(void* ctx, std::uint32_t addr, bool* ok);

    SpuShadow(RecompNDS* nds, std::uint64_t* frames, int channel);
    SpuShadow(MemReadFn memRead, void* memCtx, std::uint64_t* frames, int channel);
    ~SpuShadow();

    static bool pre_run(void* ctx, std::uint32_t channel, std::uint32_t cycles, std::uint32_t cnt, std::uint32_t srcAddr,
                        std::uint16_t timerReload, std::uint32_t loopPos, std::uint32_t length, std::uint8_t volume,
                        std::uint8_t volumeShift, bool keyOn, std::int32_t* outShadow);
    static void post_run(void* ctx, std::uint32_t channel, std::uint32_t cycles, std::int32_t shadowResult,
                         std::int32_t refResult);
    static void post_mix(void* ctx, std::uint16_t mixerCnt, std::uint8_t masterVolume, std::uint16_t bias,
                         bool applyBias, bool mute, bool degrade10Bit, std::int32_t refLeft, std::int32_t refRight);
    static void channel_control(void* ctx, std::uint32_t channel, std::uint32_t cnt, std::uint32_t srcAddr);
    void set_audio_gains(int music, int sfx, int low_health = 100) {
        music_gain_target_.store(std::clamp(music, 0, 100), std::memory_order_relaxed);
        sfx_gain_target_.store(std::clamp(sfx, 0, 100), std::memory_order_relaxed);
        low_health_gain_target_.store(std::clamp(low_health, 0, 100), std::memory_order_relaxed);
    }
    int music_gain_target() const { return music_gain_target_.load(std::memory_order_relaxed); }
    int sfx_gain_target() const { return sfx_gain_target_.load(std::memory_order_relaxed); }
    int low_health_gain_target() const { return low_health_gain_target_.load(std::memory_order_relaxed); }
    SoundGroup channel_sound_group(unsigned channel) const {
        return channel < sound_group_.size() ? sound_group_[channel] : SoundGroup::Unknown;
    }
    SoundGroup cached_source_group(std::uint32_t source) const { return source_groups_.find(source); }

    std::uint64_t total() const { return total_; }
    std::uint64_t mismatches() const { return mismatches_; }
    int finish_compare() const;
    std::uint64_t loops() const { return loops_; }
    std::uint64_t matching_after_loop_frame() const { return matching_after_loop_frame_; }
    std::uint64_t frame_boundaries() const { return frame_boundaries_; }
    std::int32_t max_abs() const { return max_abs_; }
    bool supported() const { return supported_; }
    std::int16_t last_mix_left() const { return last_mix_left_; }
    std::int16_t last_mix_right() const { return last_mix_right_; }

    // Host output stream (native mode only). One stereo sample per mixer tick, 10-bit degraded,
    // in production order. The runtime drains it each frame through SpuOut; nothing else reads it.
    using OutSample = std::pair<std::int16_t, std::int16_t>;
    void collect_output(bool on) { collect_output_ = on; }
    const std::vector<OutSample>& out_fifo() const { return out_fifo_; }
    std::vector<std::uint8_t> save_state() const;
    void load_state(const std::uint8_t* data, std::size_t len);
    void out_consume(std::size_t n) {
        out_fifo_.erase(out_fifo_.begin(), out_fifo_.begin() + (n < out_fifo_.size() ? n : out_fifo_.size()));
    }

    std::uint64_t mix_total() const { return mix_total_; }
    std::uint64_t mix_mismatches() const { return mix_mismatches_; }
    std::uint64_t mix_nonzero_ref() const { return mix_nonzero_ref_; }
    std::int32_t mix_max_abs() const { return mix_max_abs_; }

private:
    struct State {
        std::uint32_t cnt = 0, srcAddr = 0, loopPos = 0, length = 0;
        std::uint16_t timerReload = 0;
        std::uint8_t volume = 0, volumeShift = 0;
        std::uint32_t timer = 0;
        std::int32_t pos = 0;
        std::int16_t curSample = 0;
        std::uint16_t noiseVal = 0;
        std::int32_t adpcmVal = 0, adpcmIndex = 0, adpcmValLoop = 0, adpcmIndexLoop = 0;
        std::uint8_t adpcmCurByte = 0;
        std::uint32_t fifo[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        std::uint32_t fifoReadPos = 0, fifoWritePos = 0, fifoReadOffset = 0, fifoLevel = 0;
    };

    bool run(std::uint32_t idx, std::uint32_t cycles, std::uint32_t cnt, std::uint32_t srcAddr, std::uint16_t timerReload,
             std::uint32_t loopPos, std::uint32_t length, std::uint8_t volume, std::uint8_t volumeShift, bool keyOn,
             std::int32_t* outShadow);
    void compare(std::int32_t shadow, std::int32_t ref);
    std::uint32_t memRead(std::uint32_t addr, bool* ok);

    void start(State& s, int type);
    void fifoBufferData(State& s, bool& ok);
    template <typename T> T fifoReadData(State& s);
    void log_unsupported_detail(std::uint32_t idx);

    MemReadFn mem_read_ = nullptr;
    void* mem_ctx_ = nullptr;
    std::uint64_t* frames_ = nullptr;
    int channel_ = 0;
    std::array<State, 16> states_{};
    std::array<bool, 16> gen_valid_{};
    std::array<std::int32_t, 16> shadow_result_{};
    std::array<std::uint8_t, 16> pan_{};
    std::array<SoundGroup, 16> sound_group_{};
    std::array<std::uint32_t, 16> sound_source_{};
    SoundSourceGroups source_groups_{};
    std::uint32_t bgm_bank_ = 0, sfx_bank_ = 0;
    std::atomic<int> music_gain_target_{100}, sfx_gain_target_{100};
    std::atomic<int> low_health_gain_target_{100};
    AudioGainRamp music_gain_, sfx_gain_, low_health_gain_;
    bool sound_owner_warning_logged_ = false;
    std::array<std::uint64_t, 16> channel_comparisons_{};
    std::array<std::uint64_t, 16> channel_mismatches_{};
    std::array<std::uint64_t, 16> channel_nonzero_ref_{};
    std::uint64_t mix_simultaneous_nonzero_ticks_ = 0;
    std::array<bool, 16> tick_channel_nonzero_{};
    bool supported_ = true;
    bool had_ = false;
    bool generation_valid_ = false;
    bool unsupported_detail_logged_ = false;

    std::uint64_t total_ = 0, mismatches_ = 0, nonzero_ref_ticks_ = 0, loops_ = 0, frame_boundaries_ = 0,
                   matching_after_loop_frame_ = 0, mixer_tick_ = 0;
    std::uint64_t tick_ = 0;
    bool have_first_ = false;
    std::uint64_t first_tick_ = 0;
    std::int32_t first_err_ = 0;
    std::int32_t max_abs_ = 0;
    bool looped_this_run_ = false;
    bool loop_crossed_ = false;
    bool have_prev_frames_ = false;
    std::uint64_t loop_cross_frame_ = 0;
    std::uint64_t prev_frames_ = 0;

    // mixer-mode stats
    std::uint64_t mix_total_ = 0, mix_mismatches_ = 0, mix_nonzero_ref_ = 0, mix_max_abs_ = 0;
    bool mix_have_first_ = false;
    std::uint64_t mix_first_tick_ = 0;
    std::int32_t mix_first_err_l_ = 0, mix_first_err_r_ = 0;
    std::int16_t last_mix_left_ = 0, last_mix_right_ = 0;

    // ~3 seconds of mixer ticks: only reached if a host stops consuming audio altogether.
    static constexpr std::size_t kOutFifoCap = 1u << 17;
    bool collect_output_ = false;
    std::vector<OutSample> out_fifo_;
};

}  // namespace ntr
