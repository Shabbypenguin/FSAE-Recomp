#include "sched_shadow.hpp"

#include <cstdio>

namespace ntr {

namespace {

const char* kEventNames[Sched::kMaxEvents] = {
    "LCD", "SPU", "Wifi", "RTC", "DisplayFIFO", "CartROMTransfer9", "CartSPITransfer9",
    "CartROMTransfer7", "CartSPITransfer7", "SPITransfer", "Div", "Sqrt", "DSi_SDMMCTransfer",
    "DSi_SDIOTransfer", "DSi_NWifi", "DSi_CamIRQ", "DSi_CamTransfer", "DSi_DSP", "DSi_DSPHLE",
    "DSi_Cart2ROMTransfer9", "DSi_Cart2SPITransfer9", "DSi_Cart2ROMTransfer7",
    "DSi_Cart2SPITransfer7", "DSi_Cart1Power", "DSi_Cart2Power",
};

const char* name_of(uint32_t id) {
    return id < Sched::kMaxEvents ? kEventNames[id] : "?";
}

}  // namespace

SchedShadow::SchedShadow() {
    melonDS::NtrSchedTap& tap = melonDS::NtrSched;
    prev_ctx_ = tap.ctx;
    prev_schedule_ = tap.schedule;
    prev_dropped_ = tap.schedule_dropped;
    prev_cancel_ = tap.cancel;
    prev_dispatch_ = tap.dispatch;
    prev_pass_begin_ = tap.pass_begin;
    prev_pass_end_ = tap.pass_end;
    prev_target_ = tap.target;

    tap.ctx = this;
    tap.schedule = &SchedShadow::on_schedule;
    tap.schedule_dropped = &SchedShadow::on_schedule_dropped;
    tap.cancel = &SchedShadow::on_cancel;
    tap.dispatch = &SchedShadow::on_dispatch;
    tap.pass_begin = &SchedShadow::on_pass_begin;
    tap.pass_end = &SchedShadow::on_pass_end;
    tap.target = &SchedShadow::on_target;
    attached_ = true;
}

SchedShadow::~SchedShadow() {
    detach();
}

void SchedShadow::detach() {
    if (!attached_) return;
    attached_ = false;
    melonDS::NtrSchedTap& tap = melonDS::NtrSched;
    if (tap.ctx == this) {
        tap.ctx = prev_ctx_;
        tap.schedule = prev_schedule_;
        tap.schedule_dropped = prev_dropped_;
        tap.cancel = prev_cancel_;
        tap.dispatch = prev_dispatch_;
        tap.pass_begin = prev_pass_begin_;
        tap.pass_end = prev_pass_end_;
        tap.target = prev_target_;
    }
}

void SchedShadow::seed(const melonDS::SchedEvent* slots, uint32_t mask) {
    uint64_t deadlines[Sched::kMaxEvents];
    uint32_t funcids[Sched::kMaxEvents];
    uint32_t params[Sched::kMaxEvents];
    for (uint32_t id = 0; id < Sched::kMaxEvents; id++) {
        deadlines[id] = slots[id].Timestamp;
        funcids[id] = slots[id].FuncID;
        params[id] = slots[id].Param;
    }
    sched_.load(deadlines, funcids, params, mask);
}

void SchedShadow::fail(const char* what, uint32_t id, uint64_t shadow_val, uint64_t ref_val,
                       const char* detail) {
    mismatches_++;
    if (have_first_mismatch_) return;
    have_first_mismatch_ = true;
    std::fprintf(stderr,
                 "sched compare: MISMATCH %s for event %u (%s): shadow %llu, melonDS %llu%s%s\n",
                 what, id, name_of(id), (unsigned long long)shadow_val, (unsigned long long)ref_val,
                 detail ? " -- " : "", detail ? detail : "");
    std::fprintf(stderr,
                 "sched compare: after %llu schedules, %llu drops, %llu cancels, %llu passes, "
                 "%llu dispatches, %llu targets\n",
                 (unsigned long long)schedules_, (unsigned long long)drops_,
                 (unsigned long long)cancels_, (unsigned long long)passes_,
                 (unsigned long long)dispatches_, (unsigned long long)targets_);
}

void SchedShadow::on_schedule(void* ctx, uint32_t id, bool periodic, int32_t delay, uint32_t funcid,
                              uint32_t param, uint32_t curcpu, uint64_t arm9ts, uint64_t arm7ts,
                              uint64_t deadline) {
    auto* self = static_cast<SchedShadow*>(ctx);
    const Sched::Armed a =
        self->sched_.schedule(id, periodic, delay, funcid, param, curcpu, arm9ts, arm7ts);
    self->schedules_++;
    if (!a.armed) {
        // (d) we dropped a request melonDS armed: our armed mask has diverged.
        self->fail("schedule-dropped-but-melonDS-armed", id, 0, deadline, "shadow thought it was armed");
    } else {
        // (a) one-shot: the base clock; (b) periodic: added to the previous deadline.
        if (a.deadline != deadline)
            self->fail(periodic ? "periodic-deadline" : "oneshot-deadline", id, a.deadline, deadline,
                       periodic ? "periodic delay must add to the previous deadline"
                                : "one-shot delay must be measured from the current CPU's clock");
        // (f) INVARIANT: pull_cpu is assigned cur_cpu in Sched::schedule, so this comparison
        // cannot fail by construction; it asserts the invariant rather than checking data.
        self->invariants_++;
        if (a.pull_cpu != curcpu) self->fail("pull-in-cpu", id, a.pull_cpu, curcpu, nullptr);
    }
    if (self->prev_schedule_)
        self->prev_schedule_(self->prev_ctx_, id, periodic, delay, funcid, param, curcpu, arm9ts,
                             arm7ts, deadline);
}

void SchedShadow::on_schedule_dropped(void* ctx, uint32_t id, bool periodic, int32_t delay,
                                      uint32_t funcid, uint32_t param, uint32_t curcpu, uint64_t arm9ts,
                                      uint64_t arm7ts) {
    auto* self = static_cast<SchedShadow*>(ctx);
    const uint64_t before_deadline = self->sched_.deadline(id);
    const uint32_t before_funcid = self->sched_.funcid(id);
    const uint32_t before_param = self->sched_.param(id);

    const Sched::Armed a =
        self->sched_.schedule(id, periodic, delay, funcid, param, curcpu, arm9ts, arm7ts);
    self->drops_++;

    // (d) the request must be dropped, and dropping it must leave the slot untouched.
    if (a.armed) self->fail("schedule-armed-but-melonDS-dropped", id, a.deadline, 0, nullptr);
    if (self->sched_.deadline(id) != before_deadline)
        self->fail("drop-changed-deadline", id, self->sched_.deadline(id), before_deadline, nullptr);
    if (self->sched_.funcid(id) != before_funcid)
        self->fail("drop-changed-funcid", id, self->sched_.funcid(id), before_funcid, nullptr);
    if (self->sched_.param(id) != before_param)
        self->fail("drop-changed-param", id, self->sched_.param(id), before_param, nullptr);

    if (self->prev_dropped_)
        self->prev_dropped_(self->prev_ctx_, id, periodic, delay, funcid, param, curcpu, arm9ts, arm7ts);
}

void SchedShadow::on_cancel(void* ctx, uint32_t id) {
    auto* self = static_cast<SchedShadow*>(ctx);
    const uint64_t before = self->sched_.deadline(id);
    self->sched_.cancel(id);
    self->cancels_++;
    // (c) cancel clears the armed bit and nothing else: the phase must survive a re-arm.
    if (self->sched_.deadline(id) != before)
        self->fail("cancel-changed-deadline", id, self->sched_.deadline(id), before, nullptr);
    if (self->sched_.is_armed(id)) self->fail("cancel-left-armed", id, 1, 0, nullptr);
    if (self->prev_cancel_) self->prev_cancel_(self->prev_ctx_, id);
}

void SchedShadow::on_pass_begin(void* ctx, uint64_t timestamp, uint32_t mask) {
    auto* self = static_cast<SchedShadow*>(ctx);
    if (self->sched_.mask() != mask)
        self->fail("armed-mask-at-pass-begin", 0, self->sched_.mask(), mask, nullptr);
    self->pass_ = self->sched_.begin_pass(timestamp);
    self->passes_++;
    if (self->prev_pass_begin_) self->prev_pass_begin_(self->prev_ctx_, timestamp, mask);
}

void SchedShadow::on_dispatch(void* ctx, uint32_t id, uint64_t timestamp, uint64_t deadline,
                              uint32_t funcid, uint32_t param) {
    auto* self = static_cast<SchedShadow*>(ctx);
    self->dispatches_++;

    Sched::Dispatch d;
    if (!self->pass_.next(d)) {
        // (e) melonDS dispatched something our pass had already finished with.
        self->fail("dispatch-not-predicted", id, 0, deadline, "shadow pass had no event left");
    } else {
        // (e) ascending id, one pass, over the mask snapshot taken when the pass began.
        // A body arming an id (even a higher one, due now) does not run it in this pass.
        if (d.id != id) {
            char detail[160];
            std::snprintf(detail, sizeof detail,
                          "a pass must walk event ids in ascending order; melonDS dispatched %u (%s) "
                          "at deadline %llu, the shadow would have dispatched %u (%s) at %llu",
                          id, name_of(id), (unsigned long long)deadline, d.id, name_of(d.id),
                          (unsigned long long)d.deadline);
            self->fail("dispatch-order", id, d.id, id, detail);
        }
        if (d.funcid != funcid) self->fail("dispatch-funcid", id, d.funcid, funcid, nullptr);
        if (d.param != param) self->fail("dispatch-param", id, d.param, param, nullptr);
        if (d.deadline != deadline) self->fail("dispatch-deadline", id, d.deadline, deadline, nullptr);
        // Lateness: INVARIANT -- d.deadline == deadline was just checked above, so this
        // comparison cannot fail by construction; it asserts the invariant.
        self->invariants_++;
        if ((timestamp - d.deadline) != (timestamp - deadline))
            self->fail("dispatch-lateness", id, timestamp - d.deadline, timestamp - deadline, nullptr);
        // INVARIANT -- sys_timestamp_ is set from timestamp in begin_pass, so this cannot fail
        // by construction; it asserts the invariant.
        self->invariants_++;
        if (self->sched_.sys_timestamp() != timestamp)
            self->fail("dispatch-timestamp", id, self->sched_.sys_timestamp(), timestamp, nullptr);
    }

    if (self->prev_dispatch_)
        self->prev_dispatch_(self->prev_ctx_, id, timestamp, deadline, funcid, param);
}

void SchedShadow::on_pass_end(void* ctx, uint32_t mask) {
    auto* self = static_cast<SchedShadow*>(ctx);
    Sched::Dispatch d;
    if (self->pass_.next(d)) {
        // (e) our pass would have dispatched an event melonDS's did not.
        self->fail("dispatch-missing", d.id, d.deadline, 0, "shadow pass had an event left over");
    }
    self->pass_ = Sched::Pass();
    if (self->sched_.mask() != mask)
        self->fail("armed-mask-at-pass-end", 0, self->sched_.mask(), mask, nullptr);
    if (self->prev_pass_end_) self->prev_pass_end_(self->prev_ctx_, mask);
}

void SchedShadow::on_target(void* ctx, uint64_t sys_timestamp, uint64_t result) {
    auto* self = static_cast<SchedShadow*>(ctx);
    const uint64_t ours = self->sched_.next_target(sys_timestamp);
    self->targets_++;
    // (g) the clamp and its margin.
    if (ours != result) self->fail("next-target", 0, ours, result, "iteration clamp or margin differs");
    if (self->prev_target_) self->prev_target_(self->prev_ctx_, sys_timestamp, result);
}

int SchedShadow::finish_compare() {
    detach();
    if (reported_) return (mismatches_ || dispatches_ == 0 || targets_ == 0) ? 1 : 0;
    reported_ = true;

    std::fprintf(stderr,
                 "sched compare: %llu comparisons (%llu schedules, %llu drops, %llu cancels, "
                 "%llu passes, %llu dispatches, %llu targets), %llu mismatches\n",
                 (unsigned long long)comparisons(), (unsigned long long)schedules_,
                 (unsigned long long)drops_, (unsigned long long)cancels_,
                 (unsigned long long)passes_, (unsigned long long)dispatches_,
                 (unsigned long long)targets_, (unsigned long long)mismatches_);

    if (dispatches_ == 0 || targets_ == 0) {
        std::fprintf(stderr, "sched compare: FAIL -- nothing was compared "
                             "(%llu dispatches, %llu targets)\n",
                     (unsigned long long)dispatches_, (unsigned long long)targets_);
        return 1;
    }
    if (mismatches_) {
        std::fprintf(stderr, "sched compare: FAIL -- %llu mismatches\n",
                     (unsigned long long)mismatches_);
        return 1;
    }
    std::fprintf(stderr, "sched compare: PASS (%llu real comparisons, %llu invariants)\n",
                  (unsigned long long)comparisons(), (unsigned long long)invariants());
    return 0;
}

}  // namespace ntr
