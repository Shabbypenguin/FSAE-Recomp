#pragma once

#include <cstdint>

namespace ntr {

// Pure event scheduler (S1 of the melonDS removal plan).
//
// Owns the event list, the deadline arithmetic, the target computation and the dispatch pass.
// Has no dependency on melonDS so it can be unit-tested ROM-free (runtime/tests/test_sched.cpp).
// The event *bodies* stay where they are: this class holds them only as the type-erased
// (that, func, param) triples melonDS already used, and melonDS keeps RegisterEventFuncs.
//
// Every rule below is a transcription of melonDS's scheduler as it stands in the vendored tree
// (third_party/melonDS/src/NDS.cpp). The lettered contract items are the ones the S1 design
// identified as observable and easy to break; test_sched.cpp has one test per item:
//
//   (a) a one-shot delay is measured from the *current CPU's* clock, not from SysTimestamp
//   (b) a periodic delay is added to the previous deadline, so the phase never drifts
//   (c) cancel clears only the armed bit and leaves the deadline intact
//   (d) scheduling an already-armed id is dropped, not queued
//   (e) a dispatch pass walks ids in ascending order, once, over a snapshot of the armed mask taken
//       when the pass began; a body arming an id (even a higher one, due now) does NOT run it in
//       this pass -- the new bit is not in the snapshot (test_sched.cpp:152)
//   (f) arming an event pulls in the target of the CPU that armed it
//   (g) the target is clamped to SysTimestamp + kMaxIterationCycles, with an 8-cycle margin
//   (h) the savestate layout is deadline/funcid/param per id in id order, then the mask
class Sched {
public:
    using EventFn = void (*)(void* that, uint32_t param);

    static constexpr uint32_t kMaxEvents = 25;  // melonDS::Event_MAX in the vendored tree
    static constexpr uint32_t kMaxFuncs = 3;    // melonDS::MaxEventFunctions

    // (g) melonDS NDS.cpp kMaxIterationCycles / kIterationCycleMargin.
    // The clamp is NOT an optimisation: it is the sample rate of every catch-up subsystem
    // (timers via RunTimers, the 3D engine, the ARM7 catch-up), which learn about elapsed
    // cycles only when the loop comes back round. Widening it lengthens timer IRQ latency
    // without failing anything in here. Do not widen it.
    static constexpr uint64_t kMaxIterationCycles = 64;
    static constexpr uint64_t kIterationCycleMargin = 8;

    struct Dispatch {
        uint32_t id = 0;
        uint32_t funcid = 0;
        uint32_t param = 0;
        uint64_t deadline = 0;
    };

    struct Armed {
        bool armed = false;     // false: (d) the id was already armed and the request was dropped
        uint64_t deadline = 0;
        uint32_t pull_cpu = 0;  // (f) the CPU whose target the caller must pull in
    };

    // Clears the deadlines, the parameters and the armed mask. Registered bodies survive,
    // exactly as melonDS's NDS::Reset leaves SchedEvent::Funcs and ::That alone.
    void reset();

    // Mirrors melonDS's RegisterEventFuncs / UnregisterEventFuncs, which stay in melonDS.
    void register_funcs(uint32_t id, void* that, const EventFn* funcs, uint32_t count);
    void unregister_funcs(uint32_t id);

    // (a)(b)(d)(f). `arm9_timestamp` is already shifted down by ARM9ClockShift, i.e. in system
    // cycles like the ARM7's, because that is the unit every deadline is in.
    Armed schedule(uint32_t id, bool periodic, int32_t delay, uint32_t funcid, uint32_t param,
                   uint32_t cur_cpu, uint64_t arm9_timestamp, uint64_t arm7_timestamp);

    // (c)
    void cancel(uint32_t id);

    // (g). `sys_timestamp` is the caller's clock, not a copy held here, so the two cannot drift.
    uint64_t next_target(uint64_t sys_timestamp) const;

    // (e) One dispatch pass. The caller invokes the body between steps, as melonDS's RunSystem
    // does, so a body that arms or cancels an event mid-pass is seen exactly as melonDS sees it:
    // against a snapshot of the mask taken when the pass began.
    class Pass {
    public:
        Pass() = default;  // a closed pass: next() yields nothing
        bool next(Dispatch& out);
        bool open() const { return s_ != nullptr; }

    private:
        friend class Sched;
        Pass(Sched& s, uint32_t snapshot) : s_(&s), snapshot_(snapshot) {}
        Sched* s_ = nullptr;
        uint32_t snapshot_ = 0;
        uint32_t i_ = 0;
    };

    Pass begin_pass(uint64_t timestamp);

    // Calls the body. False: no function is registered for that (id, funcid) -- a programming
    // error, where melonDS would call through a null pointer.
    bool invoke(const Dispatch& d) const;

    // Read-only state, for the shadow comparator and the savestate mirror.
    uint32_t mask() const { return mask_; }
    uint64_t sys_timestamp() const { return sys_timestamp_; }
    bool is_armed(uint32_t id) const { return id < kMaxEvents && (mask_ & (1u << id)) != 0; }
    uint64_t deadline(uint32_t id) const { return id < kMaxEvents ? slots_[id].timestamp : 0; }
    uint32_t funcid(uint32_t id) const { return id < kMaxEvents ? slots_[id].funcid : 0; }
    uint32_t param(uint32_t id) const { return id < kMaxEvents ? slots_[id].param : 0; }
    bool has_body(uint32_t id, uint32_t funcid) const {
        return id < kMaxEvents && funcid < kMaxFuncs && slots_[id].funcs[funcid] != nullptr;
    }
    // For an owner that substitutes a body and wants to assert nothing re-registered over it.
    EventFn body(uint32_t id, uint32_t funcid) const {
        return (id < kMaxEvents && funcid < kMaxFuncs) ? slots_[id].funcs[funcid] : nullptr;
    }
    void* body_ctx(uint32_t id) const { return id < kMaxEvents ? slots_[id].that : nullptr; }

    // (h) melonDS's savestate layout (NDS::DoSavestate): Timestamp, FuncID and Param for every
    // id in id order, then SchedListMask. Until S2 moves the storage, melonDS's own SchedList
    // stays the state of record and the runtime mirrors through these two at save/load.
    void save(uint64_t* deadlines, uint32_t* funcids, uint32_t* params, uint32_t& mask) const;
    void load(const uint64_t* deadlines, const uint32_t* funcids, const uint32_t* params, uint32_t mask);

private:
    struct Slot {
        EventFn funcs[kMaxFuncs] {};
        void* that = nullptr;
        uint64_t timestamp = 0;
        uint32_t funcid = 0;
        uint32_t param = 0;
    };

    Slot slots_[kMaxEvents] {};
    uint32_t mask_ = 0;
    uint64_t sys_timestamp_ = 0;
};

}  // namespace ntr
