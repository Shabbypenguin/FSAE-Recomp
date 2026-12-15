#pragma once

#include <cstdint>

#include "NDS.h"
#include "sched.hpp"

namespace ntr {

// NTR_SCHED=native: ntr::Sched is the scheduler, melonDS applies its decisions.
//
// Attaching takes a snapshot of melonDS's SchedList (the registered bodies, the deadlines and
// the armed mask, including the events NDS::Reset already armed), installs the own_* hooks, and
// from then on melonDS asks ntr::Sched for every deadline, the next target and each dispatch
// pass. SchedList and SchedListMask become a mirror, pushed and pulled by the runtime at
// savestate boundaries so melonDS's savestate layout stays the state of record until S2.
//
// The observation hooks on the same tap (the ledger, or a chained shadow) keep firing, from
// here rather than from melonDS, so a ledger is byte-identical between the two modes.
class SchedOwner {
public:
    SchedOwner(melonDS::SchedEvent* slots, uint32_t* mask);
    ~SchedOwner();
    SchedOwner(const SchedOwner&) = delete;
    SchedOwner& operator=(const SchedOwner&) = delete;

    Sched& sched() { return sched_; }
    const Sched& sched() const { return sched_; }

    // Mirror between ntr::Sched and melonDS's SchedList/SchedListMask (savestate boundaries).
    void push_mirror();
    void pull_mirror();

    uint64_t dispatches() const { return dispatches_; }
    void detach();

private:
    static bool on_own_schedule(void* ctx, uint32_t id, bool periodic, int32_t delay, uint32_t funcid,
                                uint32_t param, uint32_t curcpu, uint64_t arm9ts, uint64_t arm7ts,
                                uint64_t* deadline, uint32_t* pull_cpu);
    static void on_own_cancel(void* ctx, uint32_t id);
    static uint64_t on_own_next_target(void* ctx, uint64_t sys_timestamp);
    static void on_own_run_system(void* ctx, uint64_t timestamp);
    static void on_own_reset(void* ctx);
    static void on_own_register_funcs(void* ctx, uint32_t id, void* that,
                                      const melonDS::EventFunc* funcs, uint32_t count);
    static void on_own_unregister_funcs(void* ctx, uint32_t id);

    melonDS::SchedEvent* slots_;  // melonDS's array: the mirror, and the savestate of record
    uint32_t* mask_;
    Sched sched_;
    bool pass_open_ = false;  // guards mirror push against mid-pass save
    bool attached_ = false;
    uint64_t dispatches_ = 0;
};

}  // namespace ntr
