#pragma once

#include <cstdint>

#include "NDS.h"
#include "sched.hpp"

namespace ntr {

// NTR_SCHED=compare: melonDS stays the scheduler, ntr::Sched shadows it and every decision is
// checked. Never mutates emulator state.
//
// The shadow is driven by the same inputs melonDS gets (the schedule and cancel calls, with the
// clocks they were made against) and its outputs are compared against melonDS's: the deadline
// each request produces, whether the request is dropped, the armed mask at a pass boundary, the
// id/funcid/param/deadline/lateness of every dispatch and their order, and the next target.
//
// Observation hooks already on melonDS::NtrSched (a ledger) are chained, not displaced.
//
// WARNING: only valid for a non-replaying run (no NTR_STATE_TEST, KQ9E_NET_ROLLBACK=0): shadow
// state is not rewound, so a replayed frame is compared against a scheduler that moved on.
class SchedShadow {
public:
    SchedShadow();
    ~SchedShadow();
    SchedShadow(const SchedShadow&) = delete;
    SchedShadow& operator=(const SchedShadow&) = delete;

    // Copies melonDS's current deadlines and armed mask (the events NDS::Reset armed).
    void seed(const melonDS::SchedEvent* slots, uint32_t mask);

    // melonDS::NtrSched observation callbacks.
    static void on_schedule(void* ctx, uint32_t id, bool periodic, int32_t delay, uint32_t funcid,
                            uint32_t param, uint32_t curcpu, uint64_t arm9ts, uint64_t arm7ts,
                            uint64_t deadline);
    static void on_schedule_dropped(void* ctx, uint32_t id, bool periodic, int32_t delay, uint32_t funcid,
                                    uint32_t param, uint32_t curcpu, uint64_t arm9ts, uint64_t arm7ts);
    static void on_cancel(void* ctx, uint32_t id);
    static void on_dispatch(void* ctx, uint32_t id, uint64_t timestamp, uint64_t deadline,
                            uint32_t funcid, uint32_t param);
    static void on_pass_begin(void* ctx, uint64_t timestamp, uint32_t mask);
    static void on_pass_end(void* ctx, uint32_t mask);
    static void on_target(void* ctx, uint64_t sys_timestamp, uint64_t result);

    // Detaches and returns 0 only if at least one dispatch and one target were compared and no
    // mismatch was found.
    int finish_compare();

    uint64_t mismatches() const { return mismatches_; }
    uint64_t schedules() const { return schedules_; }
    uint64_t drops() const { return drops_; }
    uint64_t cancels() const { return cancels_; }
    uint64_t passes() const { return passes_; }
    uint64_t dispatches() const { return dispatches_; }
    uint64_t targets() const { return targets_; }
    uint64_t comparisons() const {
        return schedules_ + drops_ + cancels_ + passes_ + dispatches_ + targets_;
    }
    uint64_t invariants() const { return invariants_; }

    void detach();

private:
    void fail(const char* what, uint32_t id, uint64_t shadow_val, uint64_t ref_val, const char* detail);

    Sched sched_;
    Sched::Pass pass_;
    bool attached_ = false;
    bool reported_ = false;
    bool have_first_mismatch_ = false;

    uint64_t mismatches_ = 0;
    uint64_t schedules_ = 0, drops_ = 0, cancels_ = 0, passes_ = 0, dispatches_ = 0, targets_ = 0, invariants_ = 0;

    // Chained observation hooks (e.g. the scheduler ledger), restored on detach.
    void* prev_ctx_ = nullptr;
    decltype(melonDS::NtrSchedTap::schedule) prev_schedule_ = nullptr;
    decltype(melonDS::NtrSchedTap::schedule_dropped) prev_dropped_ = nullptr;
    decltype(melonDS::NtrSchedTap::cancel) prev_cancel_ = nullptr;
    decltype(melonDS::NtrSchedTap::dispatch) prev_dispatch_ = nullptr;
    decltype(melonDS::NtrSchedTap::pass_begin) prev_pass_begin_ = nullptr;
    decltype(melonDS::NtrSchedTap::pass_end) prev_pass_end_ = nullptr;
    decltype(melonDS::NtrSchedTap::target) prev_target_ = nullptr;
};

}  // namespace ntr
