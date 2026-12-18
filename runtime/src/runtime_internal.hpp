// Internal runtime state shared by the service implementations (runtime.cpp, swi.cpp, nitro.cpp).
#pragma once

#include "diag.hpp"
#include "arm7_state.hpp"
#include "native2d.hpp"
#include "spu_shadow.hpp"
#include "spu_out.hpp"
#include "lcd_ledger.hpp"
#include "sched_ledger.hpp"
#include "sched_owner.hpp"
#include "sched_shadow.hpp"
#include "lcd_shadow.hpp"
#include "lcd_native.hpp"
#include "timer_shadow.hpp"
#include "ipc_shadow.hpp"
#include "mem_map_shadow.hpp"
#include "dma_shadow.hpp"
#include "spi_shadow.hpp"
#include "rtc_shadow.hpp"
#include "aes_shadow.hpp"
#include "bus_census.hpp"
#include "interp_census.hpp"
#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "DSi.h"
#include "NDS.h"
#include "fiber.hpp"
#include "gl_between.hpp"
#include "input_latch.hpp"
#include "gx_stream.hpp"
#include "ntr/recomp.h"
#include "ntr/runtime.hpp"

namespace ntr {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;

// Fake guest addresses. A suspended guest thread's saved PC is the token of the host fiber holding its
// recompiled call stack; the BIOS IRQ and HLE call returns are recognised by their entry LR.
constexpr u32 kFiberTokenBase = 0xEE000000u;
constexpr u32 kFiberTokenMask = 0xFF000000u;
constexpr u32 kBiosIrqReturn = 0xFFFF0290u;
constexpr u32 kHleCallReturn = 0xFFFF0300u;

// melonDS's DSi (Four Swords AE is DSiWare) with the scheduler internals we drive ourselves exposed.
// The DSi BIOS images are FreeBIOS stand-ins, so the direct-boot setup is forced (melonDS would otherwise
// take them for complete dumps and boot through them).
class RecompNDS final : public melonDS::DSi {
public:
    RecompNDS(melonDS::DSiArgs&& args, void* userdata) : DSi(std::move(args), userdata) { ForceDirectBootSetup = true; }
    void run_system(u64 ts) { RunSystem(ts); }
    u64 next_target() { return NextTarget(); }
    // The scheduler's state, for ntr::SchedOwner / ntr::SchedShadow (SchedListMask is protected).
    uint32_t* sched_mask() { return &SchedListMask; }
    melonDS::DMA& dma(int i) { return DMAs[i]; }
    // Exposed for ntr::TimerNative's write-through (protected in melonDS::NDS).
    u8* timer_check_mask() { return TimerCheckMask; }
    // NTR_IPC=native: melonDS's IPC registers are the storage of record, and these are the two
    // sides of the one-way mirror ntr::IpcNative drives (the fields are protected on NDS).
    struct IpcMirror {
        melonDS::u16 sync[2];
        melonDS::u16 fifo_cnt[2];
        melonDS::u32 words[2][16];
        melonDS::u32 level[2];
        melonDS::u32 read_pos[2];
        melonDS::u32 write_pos[2];
    };
    void ipc_mirror_load(IpcMirror& m) const {
        m.sync[0] = IPCSync9; m.sync[1] = IPCSync7;
        m.fifo_cnt[0] = IPCFIFOCnt9; m.fifo_cnt[1] = IPCFIFOCnt7;
        IPCFIFO9.NtrGetState(m.words[0], m.level[0], m.read_pos[0], m.write_pos[0]);
        IPCFIFO7.NtrGetState(m.words[1], m.level[1], m.read_pos[1], m.write_pos[1]);
    }
    void ipc_mirror_store(const IpcMirror& m) {
        IPCSync9 = m.sync[0]; IPCSync7 = m.sync[1];
        IPCFIFOCnt9 = m.fifo_cnt[0]; IPCFIFOCnt7 = m.fifo_cnt[1];
        IPCFIFO9.NtrSetState(m.words[0], m.level[0], m.read_pos[0], m.write_pos[0]);
        IPCFIFO7.NtrSetState(m.words[1], m.level[1], m.read_pos[1], m.write_pos[1]);
    }

    // The shared-WRAM control register, for ntr::MemMap's derivation (WRAMCnt is protected on NDS).
    uint8_t wramcnt() const { return WRAMCnt; }

    // A word from the ARM7's IPC send FIFO to the ARM9 (see ntr::nitro::ipc_send_from_arm7).
    bool arm7_ipc_send(u32 word) {
        if (!(IPCFIFOCnt7 & 0x8000) || IPCFIFO7.IsFull()) return false;
        ARM7IOWrite32(0x04000188, word);
        return true;
    }
};

struct GuestFiber {
    Fiber* fiber = nullptr;
    u32 start_pc = 0;     // entry for a fresh thread (bit 0 = Thumb)
    bool alive = false;
    bool saved = false;   // its context was saved since it last resumed (so it can be resumed again)
    std::unique_ptr<u32[]> lr_ring;  // NtrCpu.lr_ring while this thread runs
    u32 lr_depth = 0;
};

}  // namespace ntr

// Forward declaration for State's lifetime tracking (owner pointer).
namespace ntr { class RuntimeImpl; }

// A saved machine (see Runtime::save_state).
struct ntr::Runtime::State {
    ~State();
    std::vector<uint8_t> nds;  // melonDS's savestate
    std::vector<uint8_t> mainram;  // 16 MiB, copied here instead of inside `nds`
    // Incremental main-RAM saving: pages changed since this state was last saved.
    std::array<uint8_t, 512> mainram_dirty_since{};  // pages changed since this state was last saved
    bool mainram_full = true;                        // first save of this state copies everything
    ntr::RuntimeImpl* owner = nullptr;              // owning runtime (for registry lifetime tracking), may be null
    uint32_t nds_len = 0;
    // The ARM9 clock as the runtime set it (set_cpu_speed): melonDS's DSi loader resets it from SCFG_CLOCK9.
    uint32_t arm9_shift = 0;
    uint64_t arm9_ts = 0, arm9_target = 0;
    NtrCpu cpu{};
    uint32_t bank_usr[2], bank_fiq[8], bank_svc[3], bank_abt[3], bank_irq[3], bank_und[3], fiq_usr[5];
    struct FiberState {
        ntr::Fiber* fiber = nullptr;
        uint32_t start_pc = 0;
        bool alive = false, saved = false;
        std::vector<uint32_t> lr_ring;
        uint32_t lr_depth = 0;
        ntr::FiberImage image;
    };
    std::vector<FiberState> fibers;
    uint32_t current_fiber = 0;
    uint32_t buttons = 0, presses = 0;
    std::vector<uint8_t> latch;
    bool keys_read = false;
    int frames_unread = 0, touch_x = -1, touch_y = -1;
    uint64_t frames = 0;
    ntr::Arm7Saved arm7;  // the recompiled ARM7's context and fibers (when it runs)
    std::vector<uint8_t> vnand_save;  // vnand save image (rollback-safe)
    bool vnand_dirty = false;
    std::map<uint32_t, std::vector<uint8_t>> vnand_overlay;  // vnand non-save sector overlay (rollback-safe)
    std::vector<uint8_t> spu_shadow_state;  // native/compare SPU shadow decoder state
    std::vector<uint8_t> spu_out_state;      // native SPU resampler (SpuOut) state
    bool valid = false;
};

namespace ntr {

// Incremental Main RAM snapshot helpers (shared by RuntimeImpl::do_save/do_load and unit tests).
void mainram_save_slot(Runtime::State& s, const std::vector<Runtime::State*>& states,
                       std::array<uint8_t, 512>& dirty9, std::array<uint8_t, 512>* dirty7,
                       const uint8_t* ram, size_t ram_size);
void mainram_load_slot(const Runtime::State& s, const std::vector<Runtime::State*>& states,
                       std::array<uint8_t, 512>& dirty9, std::array<uint8_t, 512>* dirty7,
                       uint8_t* ram, size_t ram_size);

// Internal virtual NAND persistence-ack and rollback overlay helpers (implemented in vnand.cpp).
namespace vnand {
uint64_t save_generation();
std::vector<uint8_t> take_save_pending(uint64_t* out_gen);
bool commit_save(uint64_t gen);
std::map<uint32_t, std::vector<uint8_t>> save_overlay();
void restore_overlay(const std::map<uint32_t, std::vector<uint8_t>>& overlay);
bool flush_pending_save(Host& host, uint64_t frame, uint64_t& retry_after_frame, bool& fail_logged);
}  // namespace vnand

// fatal/log live in diag.hpp so a pure model can call them without this header's dependencies.
// Where they go besides stderr: the frontend's Host (and the directory for ntr-fatal.log).
void set_diag_sink(Host* host, const std::string& dir);

// What recompiled code calls (the ntr_* services in ntr/recomp.h): one per guest CPU. NtrCpu::runtime points here, so
// the same generated code serves the ARM9 (RuntimeImpl) and the ARM7 (Arm7Core, docs/ARM7.md).
class GuestCore {
public:
    virtual ~GuestCore() = default;
    virtual u32 bus_read32(u32 a) = 0;
    virtual u32 bus_read16(u32 a) = 0;
    virtual u32 bus_read8(u32 a) = 0;
    virtual void bus_write32(u32 a, u32 v) = 0;
    virtual void bus_write16(u32 a, u32 v) = 0;
    virtual void bus_write8(u32 a, u32 v) = 0;
    virtual void call(u32 target) = 0;
    virtual void jump(u32 target, u32 from, u32 entry_lr) = 0;
    virtual void swi(u32 number, u32 pc) = 0;
    virtual void poll() = 0;
    virtual u32* spsr_slot() = 0;
    virtual void set_cpsr(u32 value, u32 mask) = 0;
    virtual void exception_return(u32 target) = 0;
    virtual u32 user_reg(u32 r) = 0;
    virtual void set_user_reg(u32 r, u32 v) = 0;
    virtual u32 mrc(u32 cp, u32 op1, u32 crn, u32 crm, u32 op2) = 0;
    virtual void mcr(u32 cp, u32 op1, u32 crn, u32 crm, u32 op2, u32 v) = 0;
    virtual void trace_enter(NtrCpu* c, u32 addr) = 0;
};

class RuntimeImpl final : public Runtime, public GuestCore {
public:
    RuntimeImpl(std::vector<uint8_t> rom, const GameCode& code, Host& host, RuntimeOptions options);
    ~RuntimeImpl() override;

    int run() override;
    void set_buttons(uint32_t held, uint32_t pressed) override;
    void touch(int x, int y) override;
    void release_touch() override;
    void set_video(const VideoSettings& settings) override;
    VideoSettings video() const override { return video_; }
    void set_fast_cart(bool on) override;
    void set_audio_gains(int music, int sfx, int low_health) override;
    void set_skip_draw(bool skip) override {
        skip_draw_ = skip;
        if (native2d_) native2d_->set_skip_draw(skip);
    }
    Native2D* native2d_ = nullptr;  // the GPU's renderer, when it is the native 2D one
    bool native_check_active_ = false;  // NTR_RENDER_CHECK is in effect for the current renderer
    std::unique_ptr<class SpuShadow> spu_shadow_;  // NTR_SPU shadow comparator / native mixer
    std::string spu_mode_ = "native";
    bool legacy_mode_ = false;  // melonds | native | compare
    SpuOut spu_out_;  // native mode: mixer tick rate -> host rate, cursor persists across frames
    bool spu_native_unsupported_logged_ = false;
    uint64_t spu_native_fallback_frames_ = 0;
    uint64_t spu_native_unsupported_frames_ = 0;
    uint64_t spu_native_empty_frames_ = 0;
    bool spu_native_rollback_triggered_ = false;
    bool spu_native_rollback_logged_ = false;
    std::unique_ptr<class LcdLedger> lcd_ledger_;  // NTR_LCD_LEDGER=<file> timing ledger
    std::unique_ptr<class SchedLedger> sched_ledger_;  // NTR_SCHED_LEDGER=<file> scheduler ledger
    // NTR_SCHED=melonds | compare | native (default): who owns event scheduling.
    std::unique_ptr<class SchedShadow> sched_shadow_;  // compare: ntr::Sched shadows melonDS
    std::string sched_mode_ = "native";
    std::unique_ptr<class LcdShadow> lcd_shadow_;  // NTR_LCD=shadow comparator
    // NTR_LCD=melonds (default) | shadow | native: who owns the LCD timing.
    std::unique_ptr<class LcdNative> lcd_native_;  // native: ntr::LcdState decides, we execute
    std::string lcd_mode_ = "native";  // default; NTR_LCD=melonds and =shadow stay selectable
    bool lcd_mode_explicit_ = false;   // NTR_LCD was set: a contradiction is then fatal, not a fallback
    std::unique_ptr<class TimerShadow> timer_shadow_;  // NTR_TIMERS=compare|shadow comparator
    std::unique_ptr<class TimerNative> timer_native_;  // NTR_TIMERS=native authority
    std::unique_ptr<class IpcShadow> ipc_shadow_;  // NTR_IPC=shadow comparator
    std::unique_ptr<class MemMapShadow> mem_map_shadow_;  // NTR_MEMMAP=compare (bus Stage B)
    std::unique_ptr<class IpcNative> ipc_native_;  // NTR_IPC=native: ntr::Ipc is authoritative
    std::unique_ptr<class DmaShadow> dma_shadow_;  // NTR_DMA=shadow|compare comparator
    std::unique_ptr<class DmaNative> dma_native_;  // NTR_DMA=native authority
    std::unique_ptr<class SpiShadow> spi_shadow_;  // NTR_SPI=shadow comparator
    std::unique_ptr<class SpiNative> spi_native_;  // NTR_SPI=native: ntr::Spi is authoritative
    std::unique_ptr<class RtcShadow> rtc_shadow_;  // NTR_RTC=shadow comparator
    std::unique_ptr<class RtcNative> rtc_native_;  // NTR_RTC=native authority
    std::unique_ptr<class AesShadow> aes_shadow_;  // NTR_AES=shadow comparator
    std::unique_ptr<BusCensus> bus_census_;         // NTR_BUS_CENSUS summary (optional)
    std::string bus_census_path_;
    std::unique_ptr<InterpCensus> interp_census_;   // NTR_INTERP_CENSUS summary (optional)
    std::string interp_census_path_;
    bool skip_draw_ = false;
    void set_cpu_speed(int multiplier) override { pending_cpu_speed_ = multiplier; }
    unsigned render_between(double x) override;
    bool states_supported() const override;
    StatePtr new_state() override;
    bool save_state(State& s) override;
    void load_state(const State& s) override;
    uint32_t state_nds_len(const State& s) const override;
    uint32_t read_memory(uint32_t address, void* out, uint32_t len) override;

    // Main-RAM page dirty tracking (4 KiB pages). Track only; does not change copies.
    std::array<uint8_t, 512> mainram_dirty{};
    void mainram_mark_dirty(u32 addr);
    // Registry of State objects the runtime has created (raw, non-owning). Used for per-state dirty accumulation.
    // States are owned by callers; destroyed states unregister themselves via State::~State (owner pointer).
    std::vector<State*> states_;
    void unregister_state(State* s);
    bool mainram_page_dirty(u32 page) const;
    void mainram_restore_fast_path(u32 addr);
    void mainram_invalidate_fast_path();

    // ---- services for recompiled code ----
    u32 bus_read32(u32 a) override;
    u32 bus_read16(u32 a) override;
    u32 bus_read8(u32 a) override;
    void bus_write32(u32 a, u32 v) override;
    void bus_write16(u32 a, u32 v) override;
    void bus_write8(u32 a, u32 v) override;
    void call(u32 target) override;
    void jump(u32 target, u32 from, u32 entry_lr) override;
    // Runs guest code without a recompiled function on the melonDS interpreter until it reaches `stop`.
    bool can_interpret(u32 target) const;
    void interpret(u32 target, u32 stop);
    void dump_state();
    // Function-entry profile (KQ9E_TRACE_ENTRY builds).
    void note_entry(u32 addr) {
        if (options.profile_path.empty()) return;
        FuncProfile& p = profile_[addr];
        if (!p.count++) p.first = frames_;
        p.last = frames_;
        // Cycles since the last function entry go to the function entered then (returns are not seen, so a caller's
        // work after a call is counted to its callee: a rough guide to where the time goes).
        if (profile_last_) profile_last_->cycles += u64(cpu.cycles - profile_last_cycles_);
        profile_last_ = &p;
        profile_last_cycles_ = cpu.cycles;
    }
    void poll() override;
    void trace_enter(NtrCpu* c, u32 addr) override;
    void halt();
    void swi(u32 number, u32 pc) override;
    u32 mrc(u32 cp, u32 op1, u32 crn, u32 crm, u32 op2) override;
    void mcr(u32 cp, u32 op1, u32 crn, u32 crm, u32 op2, u32 v) override;

    // CPU modes and banked registers.
    u32 cpsr() const { return ntr_get_cpsr(const_cast<NtrCpu*>(&cpu)); }
    void set_cpsr(u32 value, u32 mask) override;
    u32* spsr_slot() override;
    u32 user_reg(u32 r) override;
    void set_user_reg(u32 r, u32 v) override;
    void exception_return(u32 target) override;

    // Calls guest code at `target` and returns when it returns (LR = kHleCallReturn).
    void call_guest(u32 target);

    // Guest thread (fiber) management, used by the NitroSDK context hooks.
    u32 current_token() const { return kFiberTokenBase + current_fiber_ * 4; }
    void mark_saved() { fibers_[current_fiber_].saved = true; }
    // Continues guest execution at `pc` (bit 0 = Thumb) with the registers already in `cpu`.
    // Returns immediately if `pc` is the current fiber's own token.
    void resume_at(u32 pc);
    // Forgets the fiber whose token is `pc` (its guest thread context was reinitialised).
    void discard_token(u32 pc);
    void cleanup_dead_fibers(std::vector<GuestFiber>& threads);
    template<class Saved>
    void restore_fibers(std::vector<GuestFiber>& threads, const Saved& saved) {
        // Tokens are append-only indices. A different timeline can own a different stack at the same index.
        for (size_t i = 0; i < threads.size(); ++i) {
            Fiber* f = threads[i].fiber;
            if (f && (i >= saved.size() || saved[i].fiber != f)) retired_fibers_.push_back(f);
        }
        for (const auto& slot : saved)
            if (slot.fiber) std::erase(retired_fibers_, slot.fiber);
    }

    NtrCpu cpu{};
    std::unique_ptr<RecompNDS> nds;
    std::unique_ptr<class SchedOwner> sched_owner_;    // native: ntr::Sched decides (declared after nds so it cannot outlive it)
    Host& host;
    RuntimeOptions options;

private:
    void build_function_index(const GameCode& code);
    const NtrFuncEntry* lookup(u32 target);
    bool overlay_resident(const NtrOverlayInfo& ov);
    void map_pages();
    void sync_after_io(u32 addr);
    void advance();
    void end_frame();
    void apply_video(VideoSettings settings);
    void report_perf();
    void trace_cart_write(u32 addr, u32 value, u32 size);
    bool irq_pending() const;
    void take_irq();
    void swap_banks(u32 old_mode, u32 new_mode);
    void collect_retired_fibers();
    void enter_fiber_lr_ring(u32 prev, u32 k);
    static void fiber_main(void* arg);

    std::vector<uint8_t*> read_pages_, write_pages_;
    bool pages_mapped_ = false;
    std::array<uintptr_t, 5> pages_key_{};
    std::unordered_map<u32, std::vector<const NtrFuncEntry*>> functions_;
    std::unordered_map<u32, std::vector<const NtrFuncEntry*>> functions7_;  // the ARM7's (docs/ARM7.md)
public:
    std::unique_ptr<class Arm7Core> arm7_;  // the ARM7 as recompiled code (NTR_ARM7=recomp), else melonDS's interpreter
private:
    std::vector<const NtrOverlayInfo*> overlays_by_id_;
    std::vector<const NtrOverlayInfo*> interpreted_;
    std::unordered_map<u32, const NtrFuncEntry*> call_cache_;

    // Banked registers for modes other than the current one (melonDS layout: r13, r14, spsr).
    u32 bank_usr_[2] = {};
    u32 bank_fiq_[8] = {};  // r8-r14, spsr
    u32 bank_svc_[3] = {}, bank_abt_[3] = {}, bank_irq_[3] = {}, bank_und_[3] = {};
    u32 fiq_usr_[5] = {};   // user r8-r12 while in FIQ mode

    std::vector<GuestFiber> fibers_;
    u32 current_fiber_ = 0;
    // The helper copies suspended stacks. Only live snapshots pin retired stacks, never frame age.
    Fiber* state_fiber_ = nullptr;
    enum class StateTask { None, Save, Load } state_task_ = StateTask::None;
    State* state_save_ = nullptr;
    const State* state_load_ = nullptr;
    Fiber* state_caller_ = nullptr;
    bool state_restored_ = false;
    std::vector<Fiber*> retired_fibers_;
    static void state_main(void* arg);
    void do_save(State& s);
    void do_load(const State& s);
    Fiber* root_fiber_ = nullptr;
    bool quit_ = false;
    int exit_code_ = 0;

    VideoSettings video_;            // in use
    VideoSettings pending_video_;    // requested by set_video()
    bool video_dirty_ = false;
    bool video_applied_ = false;
    int pending_cpu_speed_ = 0;  // requested by set_cpu_speed() (0 = no change)
    void apply_cpu_speed(int multiplier);

    uint32_t buttons_ = 0, presses_ = 0;  // held, and gone down since the last frame (from set_buttons)
    InputLatch latch_;                     // so that the game's 30 Hz reads see every press and release
    bool keys_read_ = false;               // the game read KEYINPUT since the last frame
    int frames_unread_ = 0;
    int touch_x_ = -1, touch_y_ = -1;
    std::vector<int16_t> audio_buf_, native_audio_buf_;
    uint64_t frames_ = 0;
    uint64_t save_retry_after_frame_ = 0;
    bool save_fail_logged_ = false;
    uint64_t interp_calls_ = 0, interp_steps_ = 0;
    struct InterpStat { u64 calls = 0, steps = 0; };
    std::unordered_map<u32, InterpStat> interp_stats_;
    struct FuncProfile { u64 first = 0, last = 0, count = 0, cycles = 0; };
    std::unordered_map<u32, FuncProfile> profile_;  // (node-based: profile_last_ stays valid)
    FuncProfile* profile_last_ = nullptr;
    int64_t profile_last_cycles_ = 0;
    // --trace-files: ROM layout (offset, end, name) and the cartridge command being written.
    struct RomSpan { u32 begin, end; std::string name; };
    std::vector<RomSpan> rom_spans_;
    u8 cart_cmd_[8] = {};
    std::string last_traced_file_;  // per entry address (coverage report)
    // --perf: host time spent emulating (excluding the frontend's frame pacing) since the last report.
    std::chrono::steady_clock::time_point perf_mark_{};
    u64 frame_steps_mark_ = 0;  // interp_steps_ at the last frame (Frame::interp_steps)

    // --fps-probe: per frame, whether a new 3D scene was swapped in, display capture ran, and the 3D engine (engine A)
    // was on the top screen; summarised every 60 frames.
    void probe_frame();
    bool probe_capture_ = false;
    std::string probe_pattern_, probe_busy_, probe_wide_;
    u64 halted_cycles_ = 0, probe_cycles_mark_ = 0, probe_halted_mark_ = 0;  // ARM9 cycles spent halted (all time)
    int probe_new3d_ = 0, probe_capture_frames_ = 0, probe_top_ = 0, probe_swaps_ = 0;
    bool probe_last_top_ = false;

    // GX command streams: frame interpolation, --gx-probe, --gx-check.
    std::unique_ptr<gx::Streams> gx_;
    std::unique_ptr<GlBetween> between_;  // frames between emulated frames (display_rate)
    double perf_host_s_ = 0, perf_max_s_ = 0;
    u64 perf_steps_mark_ = 0, perf_calls_mark_ = 0;
};

namespace nitro { void run_frame_hook(NtrCpu* c); }
void arm7_swi_hle_check_bios(const u8* bios, size_t size);
bool arm7_swi_hle_enabled(u32 num);
void arm7_swi_hle_disable(u32 num, const char* reason);
bool arm7_hle_swi(class RecompNDS& n, u32 num, u32 r[4]);  // (runtime.cpp)
inline GuestCore& core(NtrCpu* c) { return *static_cast<GuestCore*>(c->runtime); }
// The ARM9's runtime (only for the ARM9's NtrCpu; the ARM7's points to its Arm7Core).
inline RuntimeImpl& rt(NtrCpu* c) { return static_cast<RuntimeImpl&>(core(c)); }

}  // namespace ntr
