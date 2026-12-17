// ROM-free regression for the native SPU's host output stage (SpuOut).
//
// These are signal-level checks, not identity checks against melonDS: the mixer tick is where the
// `compare` oracle proves us sample-for-sample, and the output stage is judged on rate, continuity
// and accounting instead (docs/TESTING.md).
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <unordered_map>
#include <vector>

#include "spu_out.hpp"
#include "audio_gain.hpp"
#if defined(NTR_TEST_SPU)
#include "spu_shadow.hpp"
#endif

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

namespace {

using Sample = ntr::SpuOut::Sample;

std::uint32_t audio_memory_read(void* context, std::uint32_t address, bool* ok) {
    constexpr std::uint32_t base = 0x037FCE5Cu;
    auto& bytes = *static_cast<std::vector<std::uint8_t>*>(context);
    if (address < base || address - base + 4 > bytes.size()) {
        *ok = false;
        return 0;
    }
    const std::size_t offset = address - base;
    *ok = true;
    return std::uint32_t(bytes[offset]) | (std::uint32_t(bytes[offset + 1]) << 8) |
           (std::uint32_t(bytes[offset + 2]) << 16) | (std::uint32_t(bytes[offset + 3]) << 24);
}

void audio_memory_write(std::vector<std::uint8_t>& bytes, std::uint32_t address, std::uint32_t value) {
    constexpr std::uint32_t base = 0x037FCE5Cu;
    const std::size_t offset = address - base;
    for (int i = 0; i < 4; ++i) bytes[offset + i] = std::uint8_t(value >> (i * 8));
}

std::uint32_t mapped_audio_read(void* context, std::uint32_t address, bool* ok) {
    const auto& bytes = *static_cast<std::unordered_map<std::uint32_t, std::uint8_t>*>(context);
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const auto it = bytes.find(address + i);
        if (it == bytes.end()) {
            *ok = false;
            return 0;
        }
        value |= std::uint32_t(it->second) << (i * 8);
    }
    *ok = true;
    return value;
}

void mapped_audio_write(std::unordered_map<std::uint32_t, std::uint8_t>& bytes, std::uint32_t address,
                       const std::uint8_t* data, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) bytes[address + static_cast<std::uint32_t>(i)] = data[i];
}

// A 440 Hz tone at the mixer tick rate, with the right channel in antiphase so a channel swap or a
// stride mistake cannot pass.
std::vector<Sample> tone(std::size_t n) {
    std::vector<Sample> v;
    v.reserve(n);
    for (std::size_t i = 0; i < n; i++) {
        const double t = 2.0 * 3.14159265358979323846 * 440.0 * double(i) / ntr::kSpuMixRate;
        v.push_back({std::int16_t(std::lround(20000.0 * std::sin(t))),
                     std::int16_t(std::lround(-20000.0 * std::sin(t)))});
    }
    return v;
}

// Push `in` through one SpuOut in the given chunk sizes, returning the interleaved output and the
// number of input samples the stage reported as consumed.
std::vector<std::int16_t> run_chunked(const std::vector<Sample>& in, const std::vector<std::size_t>& chunks,
                                      std::size_t& total_consumed) {
    ntr::SpuOut out;
    std::vector<std::int16_t> result;
    std::vector<Sample> pending;
    total_consumed = 0;
    std::size_t pos = 0, ci = 0;
    while (pos < in.size()) {
        const std::size_t want = chunks[ci++ % chunks.size()];
        const std::size_t take = (want < in.size() - pos) ? want : in.size() - pos;
        pending.insert(pending.end(), in.begin() + pos, in.begin() + pos + take);
        pos += take;

        std::size_t consumed = 0;
        out.process(pending.data(), pending.size(), consumed,
                    [&](std::int16_t l, std::int16_t r) { result.push_back(l); result.push_back(r); });
        total_consumed += consumed;
        pending.erase(pending.begin(), pending.begin() + consumed);
    }
    return result;
}

}  // namespace

int test_spu_out() {
    int failures = 0;

    // Unity must preserve every input bit; channel ownership is bank-first, not Player-number-first.
    using ntr::SoundGroup;
    CHECK(ntr::classify_sound_group(11, 0x1000, 0x1000, 0x2000) == SoundGroup::Music);
    CHECK(ntr::classify_sound_group(13, 0x2000, 0x1000, 0x2000) == SoundGroup::SoundEffects);
    CHECK(ntr::classify_sound_group(2, 0x3000, 0x1000, 0x2000) == SoundGroup::Unknown);
    ntr::SoundSourceGroups source_groups;
    source_groups.observe(0x0264773Cu, SoundGroup::Music);
    CHECK(source_groups.find(0x0264773Cu) == SoundGroup::Music);
    source_groups.observe(0x0264773Cu, SoundGroup::SoundEffects);
    CHECK(source_groups.contains(0x0264773Cu));
    CHECK(source_groups.find(0x0264773Cu) == SoundGroup::Unknown);
    for (unsigned i = 1; i <= 1025; ++i) source_groups.observe(i, SoundGroup::Music);
    CHECK(source_groups.find(1025) == SoundGroup::Unknown);
#if defined(NTR_TEST_SPU)
    {
        constexpr std::uint32_t base = 0x037FCE5Cu;
        constexpr std::uint32_t source = 0x0264773Cu;
        std::vector<std::uint8_t> memory(0xA000);
        const auto set_owner = [&](unsigned channel, std::uint32_t track_ptr) {
            audio_memory_write(memory, base + channel * 0x54u + 0x30u, track_ptr);
        };
        const auto player = 0x037FD3D4u;
        audio_memory_write(memory, player, 0x00000003u);
        audio_memory_write(memory, player + 0x08u, 0x00000007u);
        audio_memory_write(memory, player + 0x20u, 0x02570D40u);
        set_owner(5, 0x037FD614u + 7 * 0x40u);
        audio_memory_write(memory, 0x037FD614u + 7 * 0x40u + 0x28u, 0x0256BDB8u);

        ntr::SpuShadow shadow(audio_memory_read, &memory, nullptr, 0);
        shadow.set_audio_gains(23, 47, 35);
        ntr::SpuShadow::channel_control(&shadow, 5, 1u << 31, source);
        CHECK(shadow.channel_sound_group(5) == SoundGroup::Music);
        CHECK(shadow.cached_source_group(source) == SoundGroup::Music);
        const auto state = shadow.save_state();
        shadow.set_audio_gains(61, 72, 84);
        shadow.load_state(state.data(), state.size());
        CHECK(shadow.music_gain_target() == 61);
        CHECK(shadow.sfx_gain_target() == 72);
        CHECK(shadow.low_health_gain_target() == 84);
        CHECK(shadow.cached_source_group(source) == SoundGroup::Unknown);

        // Re-observe the bank-owned source after restore; an unresolved channel using the same
        // source may then inherit the classification, without relying on the saved cache.
        ntr::SpuShadow::channel_control(&shadow, 5, 1u << 31, source);
        set_owner(4, 0);
        ntr::SpuShadow::channel_control(&shadow, 4, 1u << 31, source);
        CHECK(shadow.channel_sound_group(4) == SoundGroup::Music);
        audio_memory_write(memory, player + 0x20u, 0x02571000u);
        ntr::SpuShadow::channel_control(&shadow, 4, 1u << 31, source);
        CHECK(shadow.channel_sound_group(4) == SoundGroup::Unknown);
        ntr::SpuShadow::channel_control(&shadow, 5, 1u << 31, source + 4);
        CHECK(shadow.channel_sound_group(5) == SoundGroup::Music);
        CHECK(shadow.cached_source_group(source) == SoundGroup::Unknown);
        ntr::SpuShadow::channel_control(&shadow, 4, 1u << 31, 0x025F656Cu);
        CHECK(shadow.channel_sound_group(4) == SoundGroup::Unknown);

        // Excluded from the main mixer, but routed directly to the left output.
        ntr::SpuShadow mixer(audio_memory_read, &memory, nullptr, -1);
        set_owner(1, 0x037FD614u + 7 * 0x40u);
        ntr::SpuShadow::channel_control(&mixer, 1, 1u << 31, source);
        ntr::SpuShadow::post_run(&mixer, 1, 0, 1 << 20, 1 << 20);
        auto direct = [&] {
            ntr::SpuShadow::post_mix(&mixer, 0x9100, 128, 0, false, false, false, 0, 0);
        };
        direct();
        CHECK(mixer.last_mix_left() == 512);
        mixer.set_audio_gains(0, 100, 100);
        for (int i = 0; i < ntr::AudioGainRamp::kRampTicks; ++i) direct();
        CHECK(mixer.last_mix_left() == 0);
    }
#endif
    {
        constexpr std::uint32_t base = 0x037FCE5Cu;
        std::vector<std::uint8_t> memory(0xA000);
        const auto ex = base + 5 * 0x54u;
        const auto player = 0x037FD3D4u + 3 * 0x24u;
        audio_memory_write(memory, ex + 0x30u, 0x037FD614u + 7 * 0x40u);
        audio_memory_write(memory, 0x037FD614u + 7 * 0x40u + 0x28u, 0x0256BDB8u);
        audio_memory_write(memory, player, 0x00000303u);
        audio_memory_write(memory, player + 0x08u, 0xFFFFFFFFu);
        audio_memory_write(memory, player + 0x0Cu, 0xFFFFFFFFu);
        audio_memory_write(memory, player + 0x10u, 0xFFFFFFFFu);
        audio_memory_write(memory, player + 0x14u, 0xFFFFFFFFu);
        audio_memory_write(memory, player + 0x08u, 0xFFFFFF07u);
        audio_memory_write(memory, player + 0x20u, 0x02570D40u);
        const auto owner = ntr::resolve_sound_owner(audio_memory_read, &memory, 5);
        CHECK(owner.player == 3);
        CHECK(owner.track == 7);
        CHECK(owner.bank == 0x02570D40u);
        CHECK(owner.current_sequence == 0x0256BDB8u);
        CHECK(ntr::resolve_sound_owner(audio_memory_read, &memory, 16).player == -1);
        audio_memory_write(memory, ex + 0x30u, 0x037FD615u);  // malformed, unaligned track pointer
        CHECK(ntr::resolve_sound_owner(audio_memory_read, &memory, 5).player == -1);
    }
    {
        constexpr std::uint32_t bank_us = 0x02570440u;
        constexpr std::uint32_t sequence_us = 0x0256BDB8u;
        constexpr std::uint32_t bank_eu = 0x025836E0u;
        constexpr std::uint32_t sequence_eu = 0x0257F058u;
        constexpr std::uint8_t signature[30] = {
            0xE1, 0x96, 0x00, 0xC1, 0x7F, 0xC3, 0xFF, 0xC4, 0x08, 0x81, 0x7C, 0x48, 0x7F, 0x04, 0x80,
            0x04, 0x54, 0x60, 0x06, 0x80, 0x02, 0x48, 0x7F, 0x04, 0x80, 0x04, 0x54, 0x40, 0x06, 0xFF};
        for (const auto [bank, sequence] :
             {std::pair{bank_us, sequence_us}, std::pair{bank_eu, sequence_eu}}) {
            std::unordered_map<std::uint32_t, std::uint8_t> memory;
            const std::uint8_t ssar[4] = {'S', 'S', 'A', 'R'};
            mapped_audio_write(memory, bank - 0x5C20u, ssar, sizeof(ssar));
            mapped_audio_write(memory, sequence, signature, sizeof(signature));
            memory[sequence + 30] = 0;
            memory[sequence + 31] = 0;
            CHECK(ntr::is_low_health_beep_sequence(mapped_audio_read, &memory, bank, sequence + 29u));
            CHECK(!ntr::is_low_health_beep_sequence(mapped_audio_read, &memory, bank, sequence + 30u));
            memory[bank - 0x5C20u] = 0;
            CHECK(!ntr::is_low_health_beep_sequence(mapped_audio_read, &memory, bank, sequence));
        }
    }
    CHECK(ntr::scale_audio_sample(-1234567, 65536) == -1234567);
    ntr::AudioGainRamp gain;
    CHECK(gain.current_q16() == 65536);
    gain.set_target(0);
    for (int i = 0; i < ntr::AudioGainRamp::kRampTicks; ++i) gain.advance();
    CHECK(gain.current_q16() == 0);
    CHECK(ntr::scale_audio_sample(1234567, gain.current_q16()) == 0);
    CHECK(ntr::combined_audio_gain(65536, 65536) == 65536);
    CHECK(ntr::combined_audio_gain(32768, 0) == 0);
    CHECK(ntr::combined_audio_gain(32768, 32768) == 16384);
    ntr::AudioGainRamp saved_gain;
    saved_gain.set_target(25);
    for (int i = 0; i < 117; ++i) saved_gain.advance();
    const auto saved = saved_gain.snapshot();
    ntr::AudioGainRamp restored_gain;
    restored_gain.restore(saved.current, saved.target, saved.from, saved.position);
    for (int i = 0; i < ntr::AudioGainRamp::kRampTicks; ++i)
        CHECK(saved_gain.advance() == restored_gain.advance());

    const std::size_t kFrames = 120;                                  // two seconds of emulation
    const std::size_t kIn = std::size_t(547.0 * double(kFrames));     // mixer ticks produced
    const std::vector<Sample> in = tone(kIn);

    // 1. Rate. The host gets 48 kHz worth of samples for the mixer time we fed in.
    std::size_t consumed_one = 0;
    const std::vector<std::int16_t> one = run_chunked(in, {kIn}, consumed_one);
    const std::size_t got = one.size() / 2;
    const double expect = double(kIn) * ntr::kHostSampleRate / ntr::kSpuMixRate;
    CHECK(std::fabs(double(got) - expect) <= 2.0);
    if (std::fabs(double(got) - expect) > 2.0)
        std::fprintf(stderr, "  rate: got %zu output samples, expected ~%.1f\n", got, expect);

    // 2. Continuity at buffer joins -- the point of this slice. Feeding the same input in awkward,
    //    irregular chunks (including single samples and chunks far larger than a frame) must produce
    //    byte-identical output to feeding it in one piece. If the cursor or the straddling sample
    //    were reset at a join, or a join dropped or repeated a sample, these would diverge.
    for (const std::vector<std::size_t>& chunks :
         std::vector<std::vector<std::size_t>>{{547}, {1}, {547, 1, 900, 13, 2, 1200}, {802, 547}}) {
        std::size_t consumed = 0;
        const std::vector<std::int16_t> chunked = run_chunked(in, chunks, consumed);
        CHECK(chunked.size() == one.size());
        CHECK(chunked == one);
        if (chunked != one) {
            std::size_t at = 0;
            while (at < chunked.size() && at < one.size() && chunked[at] == one[at]) at++;
            std::fprintf(stderr, "  joins: chunking (first=%zu) diverges at output sample %zu\n", chunks[0], at / 2);
        }
        // Everything but the one sample held back as the next interpolation's left neighbour.
        CHECK(consumed == kIn || consumed == kIn - 1);
    }

    // 3. Step response. This replaced a "a rising ramp comes out monotonically rising" check, which
    //    was a property of linear interpolation rather than of a correct output stage: a
    //    band-limited reconstruction filter overshoots a step by design (windowed-sinc ringing), and
    //    blip-buf additionally high-passes at about 15 Hz (bass_shift 9), so a slow ramp legitimately
    //    droops and a monotonicity check would fail an entirely healthy filter. What is still worth
    //    asserting is that a step arrives, arrives promptly, and does not blow up on the way.
    //    The bounds below are measured from this filter, not assumed; see the printout on failure.
    const std::int16_t kStep = 20000;
    std::vector<Sample> step(kIn, Sample{0, 0});
    for (std::size_t i = kIn / 2; i < kIn; i++) step[i] = {kStep, kStep};
    std::size_t step_consumed = 0;
    const std::vector<std::int16_t> stepped = run_chunked(step, {547, 1, 900, 13, 2, 1200}, step_consumed);
    CHECK(!stepped.empty());
    if (!stepped.empty()) {
        // Where the step should land in the output, and a short window after it: long enough for the
        // sinc to settle, far shorter than the ~512-sample high-pass time constant.
        const std::size_t edge = std::size_t(double(kIn / 2) * ntr::kHostSampleRate / ntr::kSpuMixRate);
        std::int16_t peak = 0;
        bool reached = false;
        for (std::size_t i = edge; i < edge + 64 && 2 * i < stepped.size(); i++) {
            const std::int16_t v = stepped[2 * i];
            if (v > peak) peak = v;
            if (v >= std::int16_t(0.8 * kStep)) reached = true;
        }
        CHECK(reached);
        CHECK(peak <= std::int16_t(1.3 * kStep));
        if (!reached || peak > std::int16_t(1.3 * kStep))
            std::fprintf(stderr, "  step: peak %d within 64 samples of the edge, step was %d\n", peak, kStep);
        // And nothing anywhere may exceed the step by more than the overshoot bound: a seam or a
        // runaway integrator shows up as an excursion far outside it.
        std::int16_t global = 0;
        for (std::int16_t v : stepped)
            if (v > global) global = v;
        CHECK(global <= std::int16_t(1.3 * kStep));
        if (global > std::int16_t(1.3 * kStep))
            std::fprintf(stderr, "  step: global peak %d exceeds 1.3x the step %d\n", global, kStep);
    }

    // 4. Silence in, silence out: the stage must not inject bias or an offset of its own.
    const std::vector<Sample> quiet(kIn, Sample{0, 0});
    std::size_t quiet_consumed = 0;
    const std::vector<std::int16_t> quieted = run_chunked(quiet, {547, 1, 900}, quiet_consumed);
    bool all_zero = true;
    for (std::int16_t s : quieted)
        if (s != 0) { all_zero = false; break; }
    CHECK(all_zero);

    if (failures == 0) std::fprintf(stderr, "test_spu_out: all checks passed\n");
    return failures;
}
