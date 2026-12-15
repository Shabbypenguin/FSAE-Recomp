// Host output stage for the native SPU (M9): converts our mixer's stream, produced one stereo
// sample per SPU Mix event (~32728.5 Hz, ~547 per frame), into the host's 48 kHz stream
// (~802 per frame).
//
// The filter is blip-buf (Shay Green, LGPL-2.1-or-later), vendored as our own dependency at
// third_party/blip-buf -- not used out of melonDS's tree, so it outlives melonDS's removal. It is
// band-limited synthesis: each change in the input is laid down as a windowed-sinc step rather than
// a jump between samples, which is what keeps the ~16.4 kHz mixer-rate content from aliasing down
// into the audible band.
//
// WHAT IS OURS AND WHAT IS NOT. The mixer that produces the input is ours and is proven
// sample-for-sample against the reference (NTR_SPU=compare). The 10-bit truncation applied before
// this stage is the DS/DS-Lite DAC's, i.e. hardware. Converting ~32.7 kHz to whatever rate the host
// wants is not a DS behaviour at all -- the console drives a DAC, it does not resample -- so there
// is no hardware truth for this stage to be faithful to, and no reason to write a resampler of our
// own rather than use a good one. The oracle reflects that: identity lives at the mixer tick, and
// this stage is judged at the signal level (docs/TESTING.md).
//
// Continuity across frames is structural: blip-buf's phase accumulator, integrator and the partial
// sinc tails of the last few input samples all persist in the blip_t between calls, so a callback
// boundary is a point inside one continuous synthesis rather than a seam. The test that holds this
// down feeds the same input in irregular chunks and requires byte-identical output.
#pragma once

#include <cstddef>
#include <cstring>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "blip_buf.h"

namespace ntr {

// The SPU is clocked at half the ARM7 clock and melonDS advances the Mix event by `MixInterval >> 1`
// of those cycles, which SPU::SetSampleRate leaves at 1024 >> 1 for the 32 kHz setting every
// commercial game uses. So one mixer tick is 512 cycles of a 16756991 Hz clock, and the tick rate is
// 16756991 / 512. We feed blip-buf the cycle clock rather than the tick rate directly: blip-buf
// places each step at sub-sample resolution derived from the clock, so a clock finer than the output
// rate is what gives it anything to resolve. That this matches melonDS's choice is not a
// transcription -- it is the clock the hardware actually runs on.
inline constexpr double kSpuClockRate = 16756991.0;   // ARM7 clock / 2, in Hz
inline constexpr unsigned kSpuClocksPerTick = 512;    // MixInterval >> 1 at the 32 kHz setting
inline constexpr double kSpuMixRate = kSpuClockRate / double(kSpuClocksPerTick);  // ~32728.498 Hz
inline constexpr double kHostSampleRate = 48000.0;
// The 47 kHz SPU setting (MixInterval 704) is not handled; like interpolation and capture it is
// outside the native SPU's scope (docs/TESTING.md).

class SpuOut {
public:
    using Sample = std::pair<std::int16_t, std::int16_t>;

    explicit SpuOut(double clock_rate = kSpuClockRate, double out_rate = kHostSampleRate,
                    unsigned clocks_per_tick = kSpuClocksPerTick)
        : clock_rate_(clock_rate), out_rate_(out_rate), clocks_per_tick_(clocks_per_tick) {}

    // Emit every output sample that `in` can support, and report via `consumed` how many leading
    // input samples the caller may now drop. `push(l, r)` receives each stereo output sample in
    // order. Chunking is invisible: the blip_t state carries everything needed to continue.
    template <class Push>
    void process(const Sample* in, std::size_t n, std::size_t& consumed, Push&& push) {
        consumed = 0;
        if (n == 0 || !ensure()) return;

        while (consumed < n) {
            // Bounded so `avail` can never exceed the blip buffer: blip_end_frame asserts on that,
            // and with asserts compiled out it would corrupt the heap. A caller handing us a large
            // backlog is split into blocks here rather than being the caller's problem.
            const std::size_t block = (n - consumed < kTickBlock) ? (n - consumed) : kTickBlock;
            unsigned t = 0;
            for (std::size_t i = 0; i < block; i++) {
                const Sample& s = in[consumed + i];
                // blip-buf takes changes, not levels: an unchanged channel costs nothing.
                if (s.first != prev_.first) blip_add_delta(left_.get(), t, int(s.first) - int(prev_.first));
                if (s.second != prev_.second) blip_add_delta(right_.get(), t, int(s.second) - int(prev_.second));
                prev_ = s;
                t += clocks_per_tick_;
            }
            blip_end_frame(left_.get(), t);
            blip_end_frame(right_.get(), t);
            consumed += block;

            const int avail = blip_samples_avail(left_.get());
            if (avail > 0) {
                // Interleaved: blip_read_samples with stereo=1 writes every other element, so the
                // two channels fill one buffer without a second pass.
                scratch_.resize(std::size_t(avail) * 2);
                blip_read_samples(left_.get(), scratch_.data(), avail, 1);
                blip_read_samples(right_.get(), scratch_.data() + 1, avail, 1);
                for (int i = 0; i < avail; i++) push(scratch_[std::size_t(i) * 2], scratch_[std::size_t(i) * 2 + 1]);
            }
        }
    }

    double mix_rate() const { return clock_rate_ / double(clocks_per_tick_); }
    std::vector<std::uint8_t> save_state() const {
        std::vector<std::uint8_t> out(2 * sizeof(blip_state_t) + sizeof(prev_) + 8);
        blip_state_t ls{}, rs{};
        if (left_) blip_save(left_.get(), &ls);
        if (right_) blip_save(right_.get(), &rs);
        std::size_t off = 0;
        std::memcpy(out.data() + off, &ls, sizeof(ls)); off += sizeof(ls);
        std::memcpy(out.data() + off, &rs, sizeof(rs)); off += sizeof(rs);
        std::memcpy(out.data() + off, &prev_, sizeof(prev_)); off += sizeof(prev_);
        // avail is saved inside blip_state; nothing else.
        (void)off;
        return out;
    }
    void load_state(const std::uint8_t* data, std::size_t len) {
        if (!data || len < 2 * sizeof(blip_state_t) + sizeof(prev_)) return;
        if (!ensure()) return;
        blip_state_t ls{}, rs{};
        std::size_t off = 0;
        std::memcpy(&ls, data + off, sizeof(ls)); off += sizeof(ls);
        std::memcpy(&rs, data + off, sizeof(rs)); off += sizeof(rs);
        blip_load(left_.get(), &ls);
        blip_load(right_.get(), &rs);
        std::memcpy(&prev_, data + off, sizeof(prev_));
    }

private:
    struct BlipDeleter {
        void operator()(blip_t* b) const noexcept { blip_delete(b); }
    };
    using BlipPtr = std::unique_ptr<blip_t, BlipDeleter>;

    // Enough output samples for a block of input ticks, with room for the sinc tails blip-buf keeps
    // past `avail`. kTickBlock ticks are at most kTickBlock * clocks_per_tick cycles, which at
    // 48 kHz against a 16.76 MHz clock is ~1500 output samples for 1024 ticks.
    static constexpr std::size_t kTickBlock = 1024;
    static constexpr int kBlipBufferSamples = 4096;

    // Allocated on first use, so melonds mode (where this object exists but is never driven) pays
    // nothing. Returns false if blip-buf could not allocate, in which case we emit no audio rather
    // than dereference null.
    bool ensure() {
        if (left_ && right_) return true;
        left_.reset(blip_new(kBlipBufferSamples));
        right_.reset(blip_new(kBlipBufferSamples));
        if (!left_ || !right_) {
            left_.reset();
            right_.reset();
            return false;
        }
        blip_set_rates(left_.get(), clock_rate_, out_rate_);
        blip_set_rates(right_.get(), clock_rate_, out_rate_);
        blip_clear(left_.get());
        blip_clear(right_.get());
        return true;
    }

    double clock_rate_;
    double out_rate_;
    unsigned clocks_per_tick_;
    BlipPtr left_, right_;
    Sample prev_{0, 0};  // last input level, so the next call emits the right delta
    std::vector<short> scratch_;
};

}  // namespace ntr
