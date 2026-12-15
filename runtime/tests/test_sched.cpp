#include "sched.hpp"

#include <cstdio>
#include <vector>

// One test per contract item (a)-(h) in sched.hpp: the rules a replacement scheduler has to keep
// and that a "better" design silently breaks. ROM-free and melonDS-free.

namespace {

int g_fail = 0;

#define CHECK(cond)                                                                     \
    do {                                                                                \
        if (!(cond)) {                                                                  \
            std::fprintf(stderr, "test_sched:%d: CHECK failed: %s\n", __LINE__, #cond); \
            g_fail++;                                                                   \
        }                                                                               \
    } while (0)

using ntr::Sched;

// A body that records the order it was called in, and can schedule or cancel from inside a pass
// (which is where the pass semantics stop being obvious).
struct Body {
    Sched* sched = nullptr;
    std::vector<uint32_t>* log = nullptr;
    uint32_t id = 0;
    // Optional side effects, applied when the body runs.
    int arm_id = -1;
    int32_t arm_delay = 0;
    bool arm_periodic = false;
    int cancel_id = -1;
    int rearm_self_delay = 0;  // nonzero: re-arm this event periodically by that delay

    static void run(void* that, uint32_t param) {
        auto* self = static_cast<Body*>(that);
        self->log->push_back(self->id * 1000 + param);
        if (self->cancel_id >= 0) self->sched->cancel(uint32_t(self->cancel_id));
        if (self->arm_id >= 0)
            self->sched->schedule(uint32_t(self->arm_id), self->arm_periodic, self->arm_delay, 0, 0, 0,
                                  self->sched->sys_timestamp(), self->sched->sys_timestamp());
        if (self->rearm_self_delay)
            self->sched->schedule(self->id, true, self->rearm_self_delay, 0, 0, 0,
                                  self->sched->sys_timestamp(), self->sched->sys_timestamp());
    }
};

// All three function slots get the same body, as Event_LCD really has three.
void attach(Sched& s, Body& b, uint32_t id) {
    b.sched = &s;
    b.id = id;
    const Sched::EventFn fns[Sched::kMaxFuncs] = {&Body::run, &Body::run, &Body::run};
    s.register_funcs(id, &b, fns, Sched::kMaxFuncs);
}

// Runs a pass to completion, invoking bodies, as SchedOwner does.
void run_pass(Sched& s, uint64_t timestamp) {
    Sched::Pass p = s.begin_pass(timestamp);
    Sched::Dispatch d;
    while (p.next(d)) s.invoke(d);
}

// (a) A one-shot delay is measured from the clock of the CPU that is running, not from
// SysTimestamp -- the ARM7 lags the ARM9 inside one iteration of the main loop, so picking the
// wrong one shifts every ARM7-scheduled deadline by up to a whole iteration.
void test_a_oneshot_base_is_current_cpu() {
    Sched s;
    const Sched::Armed a9 = s.schedule(5, false, 50, 0, 0, /*cur_cpu=*/0, 1000, 900);
    CHECK(a9.armed);
    CHECK(a9.deadline == 1050);

    s.cancel(5);
    const Sched::Armed a7 = s.schedule(5, false, 50, 0, 0, /*cur_cpu=*/1, 1000, 900);
    CHECK(a7.armed);
    CHECK(a7.deadline == 950);

    // melonDS adds an s32 to a u64, so a negative delay wraps rather than clamping.
    s.cancel(6);
    const Sched::Armed neg = s.schedule(6, false, -8, 0, 0, 0, 100, 100);
    CHECK(neg.deadline == 92);
}

// (b) A periodic delay is added to the previous deadline, so the phase never drifts however late
// the dispatch was.
void test_b_periodic_adds_to_previous_deadline() {
    Sched s;
    CHECK(s.schedule(1, false, 1024, 0, 0, 0, 0, 0).deadline == 1024);
    run_pass(s, 1024);  // dispatch clears the armed bit
    CHECK(!s.is_armed(1));

    // The clocks have run on well past the deadline; a periodic re-arm must ignore them.
    const Sched::Armed p = s.schedule(1, true, 1024, 0, 0, 0, 1500, 1500);
    CHECK(p.armed);
    CHECK(p.deadline == 2048);

    run_pass(s, 2100);
    CHECK(s.schedule(1, true, 1024, 0, 0, 0, 9999, 9999).deadline == 3072);
}

// (c) Cancel clears the armed bit and leaves the deadline alone, so a periodic event keeps its
// phase across a power-off and power-on.
void test_c_cancel_preserves_deadline() {
    Sched s;
    CHECK(s.schedule(3, false, 1023, 0, 0, 0, 0, 0).deadline == 1023);
    s.cancel(3);
    CHECK(!s.is_armed(3));
    CHECK(s.deadline(3) == 1023);  // not reset, not zeroed

    // Re-arming periodically continues from the old phase rather than from now.
    const Sched::Armed again = s.schedule(3, true, 1023, 0, 0, 0, 500000, 500000);
    CHECK(again.deadline == 2046);
}

// (d) One slot per id: a second request while the first is still armed is dropped, and dropping
// it must not disturb the armed request.
void test_d_double_schedule_is_dropped() {
    Sched s;
    const Sched::Armed first = s.schedule(9, false, 100, 1, 0x11, 0, 0, 0);
    CHECK(first.armed);

    const Sched::Armed second = s.schedule(9, false, 7, 2, 0x22, 0, 0, 0);
    CHECK(!second.armed);
    CHECK(second.deadline == 0);

    // The first request is untouched: deadline, funcid and param all survive.
    CHECK(s.is_armed(9));
    CHECK(s.deadline(9) == 100);
    CHECK(s.funcid(9) == 1);
    CHECK(s.param(9) == 0x11);
}

// (e) A pass walks ids in ascending order, once, over a snapshot of the armed mask taken when the
// pass began. This is the rule a timestamp-ordered priority queue breaks.
void test_e_pass_order_and_snapshot() {
    // Same deadline, two ids: ascending id order, not insertion order.
    {
        Sched s;
        std::vector<uint32_t> log;
        Body b3, b1;
        b3.log = &log;
        b1.log = &log;
        attach(s, b3, 3);
        attach(s, b1, 1);
        s.schedule(3, false, 10, 0, 0, 0, 0, 0);  // armed first
        s.schedule(1, false, 10, 0, 0, 0, 0, 0);
        run_pass(s, 10);
        CHECK(log.size() == 2);
        CHECK(log.size() == 2 && log[0] == 1000 && log[1] == 3000);
    }

    // An event armed by a body during the pass is not reached, even with a higher id: its bit was
    // not in the snapshot.
    {
        Sched s;
        std::vector<uint32_t> log;
        Body b0, b2;
        b0.log = &log;
        b2.log = &log;
        attach(s, b0, 0);
        attach(s, b2, 2);
        b0.arm_id = 2;
        b0.arm_delay = 0;  // due immediately
        s.schedule(0, false, 10, 0, 0, 0, 0, 0);
        run_pass(s, 10);
        CHECK(log.size() == 1 && log[0] == 0);  // only event 0 ran
        CHECK(s.is_armed(2));                   // event 2 is armed, waiting for the next pass
        run_pass(s, 10);
        CHECK(log.size() == 2 && log[1] == 2000);
    }

    // An event cancelled by an earlier body in the same pass still runs: the pass tests the
    // snapshot bit, not the live mask. Faithful to melonDS, and surprising enough to pin down.
    {
        Sched s;
        std::vector<uint32_t> log;
        Body b0, b4;
        b0.log = &log;
        b4.log = &log;
        attach(s, b0, 0);
        attach(s, b4, 4);
        b0.cancel_id = 4;
        s.schedule(0, false, 10, 0, 0, 0, 0, 0);
        s.schedule(4, false, 10, 0, 0, 0, 0, 0);
        run_pass(s, 10);
        CHECK(log.size() == 2 && log[0] == 0 && log[1] == 4000);
    }

    // A body that re-arms its own event into the future does not run twice in one pass.
    {
        Sched s;
        std::vector<uint32_t> log;
        Body b1;
        b1.log = &log;
        attach(s, b1, 1);
        b1.rearm_self_delay = 1024;
        s.schedule(1, false, 1024, 0, 0, 0, 0, 0);
        run_pass(s, 1024);
        CHECK(log.size() == 1);
        CHECK(s.is_armed(1));
        CHECK(s.deadline(1) == 2048);
    }
}

// (f) Arming an event pulls in the target of the CPU that armed it, not always the ARM9's.
void test_f_pull_in_cpu() {
    Sched s;
    CHECK(s.schedule(0, false, 10, 0, 0, /*cur_cpu=*/0, 0, 0).pull_cpu == 0);
    s.cancel(0);
    CHECK(s.schedule(0, false, 10, 0, 0, /*cur_cpu=*/1, 0, 0).pull_cpu == 1);
}

// (g) The target is clamped to SysTimestamp + kMaxIterationCycles, with an 8-cycle margin beyond
// which a near event still wins. The clamp is the sample rate of timers and the other catch-up
// subsystems, so both the bound and the margin matter.
void test_g_target_clamp_and_margin() {
    Sched s;
    const uint64_t now = 100000;

    // Nothing armed: run a whole iteration.
    CHECK(s.next_target(now) == now + Sched::kMaxIterationCycles);

    // An event inside the iteration wins.
    s.schedule(0, false, 10, 0, 0, 0, now, now);
    CHECK(s.next_target(now) == now + 10);
    s.cancel(0);

    // Just inside the margin (64 + 7): still returned verbatim.
    s.schedule(0, false, 71, 0, 0, 0, now, now);
    CHECK(s.next_target(now) == now + 71);
    s.cancel(0);

    // At the margin (64 + 8): clamped back to the iteration bound.
    s.schedule(0, false, 72, 0, 0, 0, now, now);
    CHECK(s.next_target(now) == now + Sched::kMaxIterationCycles);
    s.cancel(0);

    // The earliest armed event wins, whatever its id.
    s.schedule(7, false, 40, 0, 0, 0, now, now);
    s.schedule(2, false, 20, 0, 0, 0, now, now);
    CHECK(s.next_target(now) == now + 20);
}

// (h) The savestate layout is the deadline, funcid and param of every id in id order, then the
// armed mask -- melonDS's own, because until S2 its SchedList is still the state of record and
// the runtime mirrors through these two.
void test_h_savestate_roundtrip() {
    Sched s;
    std::vector<uint32_t> log;
    Body b2;
    b2.log = &log;
    attach(s, b2, 2);

    s.schedule(2, false, 1234, 2, 0xABCD, 0, 0, 0);
    s.schedule(11, false, 13, 0, 0, 0, 0, 0);
    s.cancel(11);  // armed bit clear, deadline kept: both have to survive the round trip

    uint64_t deadlines[Sched::kMaxEvents];
    uint32_t funcids[Sched::kMaxEvents];
    uint32_t params[Sched::kMaxEvents];
    uint32_t mask = 0;
    s.save(deadlines, funcids, params, mask);

    CHECK(deadlines[2] == 1234);
    CHECK(funcids[2] == 2);
    CHECK(params[2] == 0xABCD);
    CHECK(deadlines[11] == 13);
    CHECK((mask & (1u << 2)) != 0);
    CHECK((mask & (1u << 11)) == 0);

    // A load replaces the scheduler's state and leaves the registered bodies alone (melonDS does
    // not serialise Funcs or That either).
    Sched t;
    Body other;
    other.log = &log;
    attach(t, other, 2);
    t.schedule(2, false, 1, 0, 0, 0, 0, 0);
    t.load(deadlines, funcids, params, mask);
    CHECK(t.deadline(2) == 1234);
    CHECK(t.funcid(2) == 2);
    CHECK(t.param(2) == 0xABCD);
    CHECK(t.mask() == mask);
    CHECK(t.has_body(2, 2));  // the restored FuncID selects a body that load() did not touch

    // And the loaded state dispatches: the body survived.
    log.clear();
    run_pass(t, 1234);
    CHECK(log.size() == 1);
    CHECK(!t.is_armed(2));
}

// Reset clears the deadlines and the mask but keeps the registered bodies, as melonDS's
// NDS::Reset does.
void test_reset_keeps_bodies() {
    Sched s;
    std::vector<uint32_t> log;
    Body b0;
    b0.log = &log;
    attach(s, b0, 0);
    s.schedule(0, false, 10, 1, 2, 0, 0, 0);
    s.reset();
    CHECK(s.mask() == 0);
    CHECK(s.deadline(0) == 0);
    CHECK(s.funcid(0) == 0);
    CHECK(s.param(0) == 0);
    CHECK(s.has_body(0, 0));
}

}  // namespace

int test_sched() {
    test_a_oneshot_base_is_current_cpu();
    test_b_periodic_adds_to_previous_deadline();
    test_c_cancel_preserves_deadline();
    test_d_double_schedule_is_dropped();
    test_e_pass_order_and_snapshot();
    test_f_pull_in_cpu();
    test_g_target_clamp_and_margin();
    test_h_savestate_roundtrip();
    test_reset_keeps_bodies();
    if (!g_fail) std::printf("sched: contract (a)-(h) ok\n");
    return g_fail;
}
