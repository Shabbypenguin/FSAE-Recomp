#include "sched.hpp"

namespace ntr {

void Sched::reset() {
    for (uint32_t i = 0; i < kMaxEvents; i++) {
        slots_[i].timestamp = 0;
        slots_[i].funcid = 0;
        slots_[i].param = 0;
    }
    mask_ = 0;
    sys_timestamp_ = 0;
}

void Sched::register_funcs(uint32_t id, void* that, const EventFn* funcs, uint32_t count) {
    if (id >= kMaxEvents) return;
    Slot& e = slots_[id];
    e.that = that;
    if (count > kMaxFuncs) count = kMaxFuncs;
    for (uint32_t i = 0; i < count; i++) e.funcs[i] = funcs[i];
}

void Sched::unregister_funcs(uint32_t id) {
    if (id >= kMaxEvents) return;
    Slot& e = slots_[id];
    e.that = nullptr;
    for (uint32_t i = 0; i < kMaxFuncs; i++) e.funcs[i] = nullptr;
}

Sched::Armed Sched::schedule(uint32_t id, bool periodic, int32_t delay, uint32_t funcid, uint32_t param,
                             uint32_t cur_cpu, uint64_t arm9_timestamp, uint64_t arm7_timestamp) {
    Armed r;
    if (id >= kMaxEvents) return r;

    // (d) one slot per id: a second request while the first is still armed is dropped, not queued.
    if (mask_ & (1u << id)) return r;

    Slot& e = slots_[id];
    // melonDS adds an s32 delay to a u64 deadline, so the sign extension (and a negative delay's
    // modular wrap) is part of the contract rather than an accident of its types.
    const uint64_t d = uint64_t(int64_t(delay));
    if (periodic) {
        // (b) phase-locked to the previous deadline, not to now, so a periodic event never drifts
        // -- and, with (c), keeps its phase across a cancel and re-arm.
        e.timestamp += d;
    } else {
        // (a) measured from the clock of the CPU that is running, which inside one iteration of
        // the main loop is ahead (ARM9) of or behind (ARM7) the system timestamp.
        e.timestamp = (cur_cpu == 0 ? arm9_timestamp : arm7_timestamp) + d;
    }
    e.funcid = funcid;
    e.param = param;
    mask_ |= (1u << id);

    r.armed = true;
    r.deadline = e.timestamp;
    r.pull_cpu = cur_cpu;  // (f)
    return r;
}

void Sched::cancel(uint32_t id) {
    if (id >= kMaxEvents) return;
    // (c) the deadline is deliberately left alone: a periodic event that is cancelled and re-armed
    // continues on its old phase.
    mask_ &= ~(1u << id);
}

uint64_t Sched::next_target(uint64_t sys_timestamp) const {
    uint64_t min_event = UINT64_MAX;

    uint32_t mask = mask_;
    for (uint32_t i = 0; i < kMaxEvents; i++) {
        if (!mask) break;
        if (mask & 0x1) {
            if (slots_[i].timestamp < min_event) min_event = slots_[i].timestamp;
        }
        mask >>= 1;
    }

    // (g) run at most kMaxIterationCycles, unless an event falls due within the margin beyond it.
    const uint64_t max = sys_timestamp + kMaxIterationCycles;
    if (min_event < max + kIterationCycleMargin) return min_event;
    return max;
}

Sched::Pass Sched::begin_pass(uint64_t timestamp) {
    sys_timestamp_ = timestamp;
    return Pass(*this, mask_);
}

bool Sched::Pass::next(Dispatch& out) {
    if (!s_) return false;
    Sched& s = *s_;
    while (i_ < kMaxEvents) {
        // melonDS tests the remaining snapshot before the bit, so a pass ends as soon as the
        // snapshot is exhausted -- an event armed by a body during the pass is never reached,
        // whatever its id.
        if (!snapshot_) return false;

        const uint32_t id = i_;
        const bool in_snapshot = (snapshot_ & 0x1) != 0;
        snapshot_ >>= 1;
        i_++;

        if (!in_snapshot) continue;

        // The deadline is read fresh, so an event re-armed into the future by an earlier body in
        // this same pass is not dispatched again; and the armed bit is not re-read, so an event
        // cancelled by an earlier body in this pass still runs.
        Slot& e = s.slots_[id];
        if (e.timestamp > s.sys_timestamp_) continue;

        s.mask_ &= ~(1u << id);
        out.id = id;
        out.funcid = e.funcid;
        out.param = e.param;
        out.deadline = e.timestamp;
        return true;
    }
    return false;
}

bool Sched::invoke(const Dispatch& d) const {
    if (d.id >= kMaxEvents || d.funcid >= kMaxFuncs) return false;
    const Slot& e = slots_[d.id];
    EventFn fn = e.funcs[d.funcid];
    if (!fn) return false;
    fn(e.that, d.param);
    return true;
}

void Sched::save(uint64_t* deadlines, uint32_t* funcids, uint32_t* params, uint32_t& mask) const {
    for (uint32_t i = 0; i < kMaxEvents; i++) {
        deadlines[i] = slots_[i].timestamp;
        funcids[i] = slots_[i].funcid;
        params[i] = slots_[i].param;
    }
    mask = mask_;
}

void Sched::load(const uint64_t* deadlines, const uint32_t* funcids, const uint32_t* params, uint32_t mask) {
    for (uint32_t i = 0; i < kMaxEvents; i++) {
        slots_[i].timestamp = deadlines[i];
        slots_[i].funcid = funcids[i];
        slots_[i].param = params[i];
    }
    mask_ = mask;
}

}  // namespace ntr
