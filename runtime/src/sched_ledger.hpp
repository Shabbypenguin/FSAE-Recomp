#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

namespace ntr {

// Cycle-stamped scheduler ledger (NTR_SCHED_LEDGER=<file>).
// Off by default; attached to melonDS::NtrSched only when NTR_SCHED_LEDGER is set.
// Read-only instrumentation: never mutates emulator state.
//
// WARNING: Only valid for a non-replaying run (no NTR_STATE_TEST, KQ9E_NET_ROLLBACK=0).
// Replayed frames are recorded twice and double-counted in the summary.
class SchedLedger {
public:
    static constexpr uint32_t kMaxEvents = 25;  // melonDS::Event_MAX
    static constexpr uint32_t kNumBuckets = 8;

    explicit SchedLedger(const std::string& path);
    ~SchedLedger();
    SchedLedger(const SchedLedger&) = delete;
    SchedLedger& operator=(const SchedLedger&) = delete;

    bool is_open() const { return fp_ != nullptr; }

    static void on_schedule(void* ctx, uint32_t id, bool periodic, int32_t delay,
                            uint32_t funcid, uint32_t param, uint32_t curcpu, uint64_t arm9ts,
                            uint64_t arm7ts, uint64_t deadline);
    static void on_schedule_dropped(void* ctx, uint32_t id, bool periodic, int32_t delay,
                                    uint32_t funcid, uint32_t param, uint32_t curcpu,
                                    uint64_t arm9ts, uint64_t arm7ts);
    static void on_cancel(void* ctx, uint32_t id);
    static void on_dispatch(void* ctx, uint32_t id, uint64_t timestamp, uint64_t deadline,
                            uint32_t funcid, uint32_t param);

    void finish();

private:
    struct EventStats {
        uint64_t sched = 0;
        uint64_t cancel = 0;
        uint64_t dispatch = 0;
        uint64_t dropped = 0;
        uint64_t lat_min = UINT64_MAX;
        uint64_t lat_max = 0;
        uint64_t lat_sum = 0;
        std::array<uint64_t, kNumBuckets> hist {};
    };

    static uint32_t lateness_bucket(uint64_t lat);

    FILE* fp_ = nullptr;
    std::string path_;
    bool finished_ = false;
    uint64_t total_dispatches_ = 0;
    uint64_t overall_hash_ = 1469598103934665603ull;
    std::array<EventStats, kMaxEvents> stats_ {};
};

}  // namespace ntr
