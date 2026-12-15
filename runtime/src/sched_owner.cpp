#include "sched_owner.hpp"
#include "runtime_internal.hpp"

#include <cstdio>
#include <cstdlib>

namespace ntr {

namespace {

static_assert(Sched::kMaxEvents == melonDS::Event_MAX, "kMaxEvents must match melonDS::Event_MAX");
static_assert(Sched::kMaxFuncs == melonDS::MaxEventFunctions, "kMaxFuncs must match MaxEventFunctions");
static_assert(Sched::kMaxIterationCycles == 64, "the iteration clamp is load-bearing: see sched.hpp");

}  // namespace

SchedOwner::SchedOwner(melonDS::SchedEvent* slots, uint32_t* mask) : slots_(slots), mask_(mask) {
    // Take over whatever state melonDS already has: the bodies registered by the subsystem
    // constructors, and the events NDS::Reset armed before we got here (SPU and RTC).
    for (uint32_t id = 0; id < Sched::kMaxEvents; id++) {
        const melonDS::SchedEvent& e = slots_[id];
        sched_.register_funcs(id, e.That, e.Funcs.data(), melonDS::MaxEventFunctions);
    }
    pull_mirror();

    melonDS::NtrSched.own_ctx = this;
    melonDS::NtrSched.own_schedule = &SchedOwner::on_own_schedule;
    melonDS::NtrSched.own_cancel = &SchedOwner::on_own_cancel;
    melonDS::NtrSched.own_next_target = &SchedOwner::on_own_next_target;
    melonDS::NtrSched.own_run_system = &SchedOwner::on_own_run_system;
    melonDS::NtrSched.own_reset = &SchedOwner::on_own_reset;
    melonDS::NtrSched.own_register_funcs = &SchedOwner::on_own_register_funcs;
    melonDS::NtrSched.own_unregister_funcs = &SchedOwner::on_own_unregister_funcs;
    attached_ = true;
}

SchedOwner::~SchedOwner() {
    detach();
}

void SchedOwner::detach() {
    if (!attached_) return;
    attached_ = false;
    push_mirror();  // leave melonDS's array consistent with what we decided
    if (melonDS::NtrSched.own_ctx == this) {
        melonDS::NtrSched.own_ctx = nullptr;
        melonDS::NtrSched.own_schedule = nullptr;
        melonDS::NtrSched.own_cancel = nullptr;
        melonDS::NtrSched.own_next_target = nullptr;
        melonDS::NtrSched.own_run_system = nullptr;
        melonDS::NtrSched.own_reset = nullptr;
        melonDS::NtrSched.own_register_funcs = nullptr;
        melonDS::NtrSched.own_unregister_funcs = nullptr;
    }
}

void SchedOwner::push_mirror() {
    if (pass_open_) ntr::fatal("sched native: push_mirror called while a dispatch pass is open; "
                        "sys_timestamp_ is not serialised, so saving mid-pass would corrupt state");
    uint64_t deadlines[Sched::kMaxEvents];
    uint32_t funcids[Sched::kMaxEvents];
    uint32_t params[Sched::kMaxEvents];
    uint32_t mask = 0;
    sched_.save(deadlines, funcids, params, mask);
    for (uint32_t id = 0; id < Sched::kMaxEvents; id++) {
        slots_[id].Timestamp = deadlines[id];
        slots_[id].FuncID = funcids[id];
        slots_[id].Param = params[id];
    }
    *mask_ = mask;
}

void SchedOwner::pull_mirror() {
    uint64_t deadlines[Sched::kMaxEvents];
    uint32_t funcids[Sched::kMaxEvents];
    uint32_t params[Sched::kMaxEvents];
    for (uint32_t id = 0; id < Sched::kMaxEvents; id++) {
        deadlines[id] = slots_[id].Timestamp;
        funcids[id] = slots_[id].FuncID;
        params[id] = slots_[id].Param;
    }
    sched_.load(deadlines, funcids, params, *mask_);
}

bool SchedOwner::on_own_schedule(void* ctx, uint32_t id, bool periodic, int32_t delay, uint32_t funcid,
                                 uint32_t param, uint32_t curcpu, uint64_t arm9ts, uint64_t arm7ts,
                                 uint64_t* deadline, uint32_t* pull_cpu) {
    auto* self = static_cast<SchedOwner*>(ctx);
    const Sched::Armed a =
        self->sched_.schedule(id, periodic, delay, funcid, param, curcpu, arm9ts, arm7ts);
    const melonDS::NtrSchedTap& tap = melonDS::NtrSched;
    if (a.armed) {
        *deadline = a.deadline;
        *pull_cpu = a.pull_cpu;
        if (tap.schedule)
            tap.schedule(tap.ctx, id, periodic, delay, funcid, param, curcpu, arm9ts, arm7ts, a.deadline);
    } else if (tap.schedule_dropped) {
        tap.schedule_dropped(tap.ctx, id, periodic, delay, funcid, param, curcpu, arm9ts, arm7ts);
    }
    return a.armed;
}

void SchedOwner::on_own_cancel(void* ctx, uint32_t id) {
    auto* self = static_cast<SchedOwner*>(ctx);
    self->sched_.cancel(id);
    const melonDS::NtrSchedTap& tap = melonDS::NtrSched;
    if (tap.cancel) tap.cancel(tap.ctx, id);
}

uint64_t SchedOwner::on_own_next_target(void* ctx, uint64_t sys_timestamp) {
    auto* self = static_cast<SchedOwner*>(ctx);
    return self->sched_.next_target(sys_timestamp);
}

void SchedOwner::on_own_run_system(void* ctx, uint64_t timestamp) {
    auto* self = static_cast<SchedOwner*>(ctx);
    const melonDS::NtrSchedTap& tap = melonDS::NtrSched;

    Sched::Pass pass = self->sched_.begin_pass(timestamp);
    self->pass_open_ = true;
    if (tap.pass_begin) tap.pass_begin(tap.ctx, timestamp, self->sched_.mask());

    Sched::Dispatch d;
    while (pass.next(d)) {
        if (tap.dispatch) tap.dispatch(tap.ctx, d.id, timestamp, d.deadline, d.funcid, d.param);
        self->dispatches_++;
        if (!self->sched_.invoke(d)) {
            std::fprintf(stderr,
                         "sched native: event %u has no body for funcid %u (registration was missed)\n",
                         d.id, d.funcid);
            std::abort();
        }
    }

    if (tap.pass_end) tap.pass_end(tap.ctx, self->sched_.mask());
    self->pass_open_ = false;
}

void SchedOwner::on_own_reset(void* ctx) {
    auto* self = static_cast<SchedOwner*>(ctx);
    self->sched_.reset();  // deadlines and mask cleared, registered bodies kept, as NDS::Reset does
}

void SchedOwner::on_own_register_funcs(void* ctx, uint32_t id, void* that,
                                       const melonDS::EventFunc* funcs, uint32_t count) {
    auto* self = static_cast<SchedOwner*>(ctx);
    self->sched_.register_funcs(id, that, funcs, count);
}

void SchedOwner::on_own_unregister_funcs(void* ctx, uint32_t id) {
    auto* self = static_cast<SchedOwner*>(ctx);
    self->sched_.unregister_funcs(id);
}

}  // namespace ntr
