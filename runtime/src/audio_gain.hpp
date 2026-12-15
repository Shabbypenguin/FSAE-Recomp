// Host-only audio channel classification and gain ramp. Unity deliberately takes the exact path.
#pragma once

#include <algorithm>
#include <cstdint>
#include <unordered_map>

namespace ntr {

enum class SoundGroup : std::uint8_t { Unknown, Music, SoundEffects, LowHealthBeep };

struct SoundOwner {
    int player = -1;
    int track = -1;
    std::uint32_t bank = 0;
    std::uint32_t track_ptr = 0;
    std::uint32_t current_sequence = 0;
};

using SoundMemoryRead = std::uint32_t (*)(void* context, std::uint32_t address, bool* ok);

inline SoundOwner resolve_sound_owner(SoundMemoryRead read, void* context, unsigned channel) {
    constexpr std::uint32_t kExChannels = 0x037FCE5Cu;
    constexpr std::uint32_t kPlayers = 0x037FD3D4u;
    constexpr std::uint32_t kTracks = 0x037FD614u;
    constexpr std::uint32_t kExStride = 0x54u, kPlayerStride = 0x24u, kTrackStride = 0x40u;
    if (!read || channel >= 16) return {};
    bool ok = false;
    const std::uint32_t track_ptr = read(context, kExChannels + channel * kExStride + 0x30u, &ok);
    if (!ok) return {};
    if (track_ptr < kTracks || track_ptr >= kTracks + 32 * kTrackStride ||
        (track_ptr - kTracks) % kTrackStride != 0)
        return {-1, -1, 0, track_ptr};
    const int track = static_cast<int>((track_ptr - kTracks) / kTrackStride);
    for (int slot = 0; slot < 16; ++slot) {
        const std::uint32_t base = kPlayers + std::uint32_t(slot) * kPlayerStride;
        const std::uint32_t status_no = read(context, base, &ok);
        if (!ok || (status_no & 0xffu) != 3u) continue;
        for (int word = 0; word < 4; ++word) {
            const std::uint32_t tracks = read(context, base + 0x08u + std::uint32_t(word * 4), &ok);
            if (!ok) break;
            for (int byte = 0; byte < 4; ++byte) {
                if (((tracks >> (byte * 8)) & 0xffu) != std::uint32_t(track)) continue;
                const auto bank = read(context, base + 0x20u, &ok);
                if (!ok || bank < 0x02000000u || bank >= 0x03000000u || (bank & 3)) return {};
                const auto sequence = read(context, track_ptr + 0x28u, &ok);
                return {static_cast<int>((status_no >> 8) & 0xffu), track, bank, track_ptr, ok ? sequence : 0};
            }
        }
    }
    return {-1, track, 0, track_ptr};
}

inline SoundGroup classify_sound_group(int player, std::uint32_t bank, std::uint32_t bgm_bank,
                                       std::uint32_t sfx_bank) {
    (void)player;  // Bank ownership is authoritative; one Player ID is used by both categories.
    if (bank && bgm_bank && bank == bgm_bank) return SoundGroup::Music;
    if (bank && sfx_bank && bank == sfx_bank) return SoundGroup::SoundEffects;
    return SoundGroup::Unknown;
}

// A source address alone cannot identify a bank across relocations or mods.
inline bool sound_bank_active(SoundMemoryRead read, void* context, std::uint32_t bank) {
    if (!read || !bank) return false;
    for (unsigned slot = 0; slot < 16; ++slot) {
        const auto base = 0x037FD3D4u + slot * 0x24u;
        bool ok = false;
        if ((read(context, base, &ok) & 0xffu) != 3u || !ok) continue;
        if (read(context, base + 0x20u, &ok) == bank && ok) return true;
    }
    return false;
}

inline bool is_low_health_beep_sequence(SoundMemoryRead read, void* context, std::uint32_t bank_se,
                                       std::uint32_t current_sequence) {
    constexpr std::uint32_t kBankToSequence = 0x4688u;
    constexpr std::uint32_t kBankToSsar = 0x5C20u;
    constexpr std::uint32_t kSsarMagic = 0x52415353u;  // "SSAR"
    constexpr std::uint8_t kSequenceSignature[30] = {
        0xE1, 0x96, 0x00, 0xC1, 0x7F, 0xC3, 0xFF, 0xC4, 0x08, 0x81, 0x7C, 0x48, 0x7F, 0x04, 0x80,
        0x04, 0x54, 0x60, 0x06, 0x80, 0x02, 0x48, 0x7F, 0x04, 0x80, 0x04, 0x54, 0x40, 0x06, 0xFF};
    if (!read || bank_se < kBankToSsar || bank_se < kBankToSequence) return false;
    const std::uint32_t sequence_base = bank_se - kBankToSequence;
    bool ok = false;
    if (read(context, bank_se - kBankToSsar, &ok) != kSsarMagic || !ok) return false;
    for (std::uint32_t offset = 0; offset < sizeof(kSequenceSignature); offset += 4) {
        const std::uint32_t word = read(context, sequence_base + offset, &ok);
        if (!ok) return false;
        for (std::uint32_t byte = 0; byte < 4 && offset + byte < sizeof(kSequenceSignature); ++byte)
            if (std::uint8_t(word >> (byte * 8)) != kSequenceSignature[offset + byte]) return false;
    }
    return current_sequence >= sequence_base && current_sequence < sequence_base + sizeof(kSequenceSignature);
}

class SoundSourceGroups {
public:
    void observe(std::uint32_t source, SoundGroup group) {
        if (!source || group == SoundGroup::Unknown) return;
        if (groups_.size() >= 1024 && !contains(source)) return;
        auto [it, inserted] = groups_.emplace(source, group);
        if (!inserted && it->second != group) it->second = SoundGroup::Unknown;
    }
    SoundGroup find(std::uint32_t source) const {
        const auto it = groups_.find(source);
        return it == groups_.end() ? SoundGroup::Unknown : it->second;
    }
    bool contains(std::uint32_t source) const { return groups_.find(source) != groups_.end(); }
    void clear() { groups_.clear(); }

private:
    std::unordered_map<std::uint32_t, SoundGroup> groups_;
};

inline std::int32_t scale_audio_sample(std::int32_t sample, std::uint32_t gain_q16) {
    if (gain_q16 == 65536u) return sample;
    return static_cast<std::int32_t>((static_cast<std::int64_t>(sample) * gain_q16) / 65536);
}

class AudioGainRamp {
public:
    static constexpr int kRampTicks = 328;  // 10 ms at the native SPU mix rate
    struct Snapshot { std::uint32_t current, target, from; int position; };

    void set_target(int percent) {
        const std::uint32_t next = static_cast<std::uint32_t>(std::clamp(percent, 0, 100)) * 65536u / 100u;
        if (next == target_q16_) return;
        from_q16_ = current_q16_;
        target_q16_ = next;
        position_ = 0;
    }

    std::uint32_t advance() {
        if (position_ < kRampTicks) {
            ++position_;
            const std::int64_t delta = static_cast<std::int64_t>(target_q16_) - from_q16_;
            current_q16_ = static_cast<std::uint32_t>(static_cast<std::int64_t>(from_q16_) +
                                                       delta * position_ / kRampTicks);
        }
        return current_q16_;
    }

    std::uint32_t current_q16() const { return current_q16_; }
    std::uint32_t target_q16() const { return target_q16_; }
    std::uint32_t from_q16() const { return from_q16_; }
    int position() const { return position_; }
    Snapshot snapshot() const { return {current_q16_, target_q16_, from_q16_, position_}; }
    void restore(std::uint32_t current, std::uint32_t target, std::uint32_t from, int position) {
        current_q16_ = current;
        target_q16_ = target;
        from_q16_ = from;
        position_ = std::clamp(position, 0, kRampTicks);
    }

private:
    std::uint32_t current_q16_ = 65536, target_q16_ = 65536, from_q16_ = 65536;
    int position_ = kRampTicks;
};

inline std::uint32_t combined_audio_gain(std::uint32_t sfx_q16, std::uint32_t low_health_q16) {
    return static_cast<std::uint32_t>((std::uint64_t(sfx_q16) * low_health_q16) / 65536u);
}

}  // namespace ntr
