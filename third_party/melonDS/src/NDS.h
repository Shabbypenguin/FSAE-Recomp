/*
    Copyright 2016-2026 melonDS team

    This file is part of melonDS.

    melonDS is free software: you can redistribute it and/or modify it under
    the terms of the GNU General Public License as published by the Free
    Software Foundation, either version 3 of the License, or (at your option)
    any later version.

    melonDS is distributed in the hope that it will be useful, but WITHOUT ANY
    WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
    FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with melonDS. If not, see http://www.gnu.org/licenses/.
*/

#ifndef NDS_H
#define NDS_H

#include <memory>
#include <string>
#include <optional>
#include <functional>

#include "Platform.h"
#include "Savestate.h"
#include "types.h"
#include "NDSCart.h"
#include "GBACart.h"
#include "SPU.h"
#include "Mic.h"
#include "SPI.h"
#include "RTC.h"
#include "Wifi.h"
#include "AREngine.h"
#include "GPU.h"
#include "ARMJIT.h"
#include "MemRegion.h"
#include "ARMJIT_Memory.h"
#include "ARM.h"
#include "CRC32.h"
#include "DMA.h"
#include "FreeBIOS.h"

// when touching the main loop/timing code, pls test a lot of shit
// with this enabled, to make sure it doesn't desync
//#define DEBUG_CHECK_DESYNC

namespace melonDS
{
struct NDSArgs;
class Firmware;
enum
{
    Event_LCD = 0,
    Event_SPU,
    Event_Wifi,
    Event_RTC,

    Event_DisplayFIFO,
    Event_CartROMTransfer9,
    Event_CartSPITransfer9,
    Event_CartROMTransfer7,
    Event_CartSPITransfer7,
    Event_SPITransfer,
    Event_Div,
    Event_Sqrt,

    // DSi
    Event_DSi_SDMMCTransfer,
    Event_DSi_SDIOTransfer,
    Event_DSi_NWifi,
    Event_DSi_CamIRQ,
    Event_DSi_CamTransfer,
    Event_DSi_DSP,
    Event_DSi_DSPHLE, // TODO use same event for both flavors of DSP?
    Event_DSi_Cart2ROMTransfer9,
    Event_DSi_Cart2SPITransfer9,
    Event_DSi_Cart2ROMTransfer7,
    Event_DSi_Cart2SPITransfer7,
    Event_DSi_Cart1Power,
    Event_DSi_Cart2Power,

    Event_MAX
};

static constexpr u32 MaxEventFunctions = 3;

typedef void (*EventFunc)(void* that, u32 param);
typedef std::initializer_list<EventFunc> EventFuncList;
#define MakeEventThunk(class, func) [](void* that, u32 param) { static_cast<class*>(that)->func(param); }

// Optional ntr-recomp general-bus census. Null ctx keeps the tap inert.
struct NtrBusCensusTap
{
    void* ctx = nullptr;
    void (*access)(void* ctx, u32 cpu, u32 width, bool write, u32 addr, u32 origin, const char* caller) = nullptr;
    void (*base_forward)(void* ctx) = nullptr;
    void (*map_write)(void* ctx, u32 cpu, u8 old_val, u8 new_val) = nullptr;
    void (*map_write_mbk)(void* ctx, u32 cpu, u8 index, u8 old_val, u8 new_val) = nullptr;
    void (*tcm_write)(void* ctx, u32 cpu, u32 kind, u32 old_base, u32 new_base, u32 old_size, u32 new_size) = nullptr;
    void (*sd_cmd)(void* ctx, u32 host, u32 port, u32 cmd, u32 cmd_type, u32 param, bool has_dev) = nullptr;
    void (*sd_data)(void* ctx, u32 host, bool write, u32 bytes) = nullptr;
    void (*sd_irq)(void* ctx, u32 host, u32 irq, bool raised_irq2) = nullptr;
    void (*aes_start)(void* ctx, u32 mode, u32 key_slot, u32 rem_blocks, u32 rem_extra, u32 in_dma_size, u32 out_dma_size, bool irq_en) = nullptr;
    void (*aes_block)(void* ctx, u32 kind) = nullptr;
    void (*aes_fifo)(void* ctx, bool write) = nullptr;
    void (*aes_done)(void* ctx, u32 mode, bool irq_raised) = nullptr;
    u32 dsi_depth = 0;
    u32 origin = 11; // OTHER; values match ntr::BusOrigin
    u32 origin_depth = 0;
    const char* caller = nullptr;
};
extern NtrBusCensusTap NtrBusCensus;

// Optional interpreter execution attribution. A null context keeps the observer inert.
struct NtrInterpreterCensusTap
{
    void* ctx = nullptr;
    void (*execute)(void* ctx, u32 cpu, u32 entry_pc, u64 instructions) = nullptr;

    void record_execute(u32 cpu, u32 entry_pc, u64 instructions) const
    {
        if (ctx && execute) execute(ctx, cpu, entry_pc, instructions);
    }
};


inline void NtrBusCensusRecordMapWrite(u32 cpu, u8 old_val, u8 new_val)
{
    if (!NtrBusCensus.ctx) return;
    if (NtrBusCensus.map_write) NtrBusCensus.map_write(NtrBusCensus.ctx, cpu, old_val, new_val);
}


inline void NtrBusCensusRecordMbkWrite(u32 cpu, u8 index, u8 old_val, u8 new_val)
{
    if (!NtrBusCensus.ctx) return;
    if (NtrBusCensus.map_write_mbk) NtrBusCensus.map_write_mbk(NtrBusCensus.ctx, cpu, index, old_val, new_val);
}


inline void NtrBusCensusRecordTcmWrite(u32 cpu, u32 kind, u32 old_base, u32 new_base, u32 old_size, u32 new_size)
{
    if (!NtrBusCensus.ctx) return;
    if (NtrBusCensus.tcm_write) NtrBusCensus.tcm_write(NtrBusCensus.ctx, cpu, kind, old_base, new_base, old_size, new_size);
}

// Optional ntr-recomp memory-map observer (bus Stage B). Unlike the census taps above, which fire
// BEFORE a mapping register is applied, this one fires AFTER melonDS has finished updating its own
// mapping structures -- that is the only moment at which a derived map and melonDS's live map can
// be compared. A null context keeps it inert.
enum NtrMapSurface : u32
{
    NtrMapSurface_SharedWram, // WRAMCNT
    NtrMapSurface_NwramBank,  // MBK0-4: which part sits where
    NtrMapSurface_NwramRange, // MBK5-7: the per-CPU address windows
    NtrMapSurface_Dtcm,
    NtrMapSurface_Itcm,
    NtrMapSurface_Restore,    // a savestate load replaced every surface at once
};

struct NtrMemMapTap
{
    void* ctx = nullptr;
    void (*changed)(void* ctx, u32 surface, u32 cpu) = nullptr;
};
extern NtrMemMapTap NtrMemMap;

// ntr-recomp: called for every main-RAM write that goes through the bus (slow CPU stores and DMA).
// addr is masked into main RAM and len is the access size in bytes (1, 2 or 4).
extern void (*NtrMainRAMWriteHook)(u32 addr, u32 len);

inline void NtrMemMapRecordChange(u32 surface, u32 cpu)
{
    if (!NtrMemMap.ctx) return;
    if (NtrMemMap.changed) NtrMemMap.changed(NtrMemMap.ctx, surface, cpu);
}

enum NtrBusOrigin : u32
{
    NtrBusOrigin_CpuSlow, NtrBusOrigin_Dma, NtrBusOrigin_Ndma, NtrBusOrigin_SpuFetch,
    NtrBusOrigin_SpuCapture, NtrBusOrigin_Interp9, NtrBusOrigin_Interp7, NtrBusOrigin_Cp15Fill,
    NtrBusOrigin_Hle7, NtrBusOrigin_Boot, NtrBusOrigin_Dsp, NtrBusOrigin_Other
};

struct NtrBusOriginScope
{
    bool active = false;
    u32 previous = NtrBusOrigin_Other;
    const char* previous_caller = nullptr;
    explicit NtrBusOriginScope(u32 origin, const char* caller = nullptr)
    {
        if (!NtrBusCensus.ctx) return;
        previous = NtrBusCensus.origin;
        previous_caller = NtrBusCensus.caller;
        NtrBusCensus.origin = origin;
        NtrBusCensus.caller = caller;
        ++NtrBusCensus.origin_depth;
        active = true;
    }
    ~NtrBusOriginScope()
    {
        if (!active) return;
        NtrBusCensus.origin = previous;
        NtrBusCensus.caller = previous_caller;
        --NtrBusCensus.origin_depth;
    }
    NtrBusOriginScope(const NtrBusOriginScope&) = delete;
    NtrBusOriginScope& operator=(const NtrBusOriginScope&) = delete;
};

inline void NtrBusCensusRecord(u32 cpu, u32 width, bool write, u32 addr)
{
    if (!NtrBusCensus.ctx) return;
    if (NtrBusCensus.dsi_depth) {
        if (NtrBusCensus.base_forward) NtrBusCensus.base_forward(NtrBusCensus.ctx);
    } else if (NtrBusCensus.access) {
        NtrBusCensus.access(NtrBusCensus.ctx, cpu, width, write, addr, NtrBusCensus.origin, NtrBusCensus.caller);
    }
}

struct NtrBusDsiAccessScope
{
    bool active = false;
    NtrBusDsiAccessScope(u32 cpu, u32 width, bool write, u32 addr)
    {
        if (!NtrBusCensus.ctx) return;
        if (NtrBusCensus.access)
            NtrBusCensus.access(NtrBusCensus.ctx, cpu, width, write, addr, NtrBusCensus.origin, NtrBusCensus.caller);
        active = true;
        ++NtrBusCensus.dsi_depth;
    }
    ~NtrBusDsiAccessScope()
    {
        if (active) --NtrBusCensus.dsi_depth;
    }
    NtrBusDsiAccessScope(const NtrBusDsiAccessScope&) = delete;
    NtrBusDsiAccessScope& operator=(const NtrBusDsiAccessScope&) = delete;
};

// ntr-recomp: tap for the scheduler ledger (NTR_SCHED_LEDGER), the shadow comparator
// (NTR_SCHED=compare) and the native scheduler (NTR_SCHED=native).
//
// The observation half (ctx) is read-only and never changes what the scheduler does.
// The ownership half (own_ctx) does: when own_* is set, ntr::Sched makes the decision --
// the deadline, whether the request is dropped, the next target, which events a pass
// dispatches and in what order -- and the code below only applies it. SchedList and
// SchedListMask then hold a mirror that the runtime pushes and pulls at savestate
// boundaries, because melonDS's savestate layout is still the state of record (S2 moves it).
struct NtrSchedTap
{
    void* ctx = nullptr;      // observation: ntr::SchedLedger / ntr::SchedShadow
    void* own_ctx = nullptr;  // ownership: ntr::SchedOwner

    void (*schedule)(void* ctx, u32 id, bool periodic, s32 delay, u32 funcid, u32 param,
                     u32 curcpu, u64 arm9ts, u64 arm7ts, u64 deadline) = nullptr;
    void (*schedule_dropped)(void* ctx, u32 id, bool periodic, s32 delay, u32 funcid, u32 param,
                             u32 curcpu, u64 arm9ts, u64 arm7ts) = nullptr;
    void (*cancel)(void* ctx, u32 id) = nullptr;
    void (*dispatch)(void* ctx, u32 id, u64 timestamp, u64 deadline, u32 funcid, u32 param) = nullptr;
    void (*pass_begin)(void* ctx, u64 timestamp, u32 mask) = nullptr;
    void (*pass_end)(void* ctx, u32 mask) = nullptr;
    void (*target)(void* ctx, u64 sys_timestamp, u64 result) = nullptr;

    bool (*own_schedule)(void* own_ctx, u32 id, bool periodic, s32 delay, u32 funcid, u32 param,
                         u32 curcpu, u64 arm9ts, u64 arm7ts, u64* deadline, u32* pull_cpu) = nullptr;
    void (*own_cancel)(void* own_ctx, u32 id) = nullptr;
    u64 (*own_next_target)(void* own_ctx, u64 sys_timestamp) = nullptr;
    void (*own_run_system)(void* own_ctx, u64 timestamp) = nullptr;
    void (*own_reset)(void* own_ctx) = nullptr;
    void (*own_register_funcs)(void* own_ctx, u32 id, void* that, const EventFunc* funcs, u32 count) = nullptr;
    void (*own_unregister_funcs)(void* own_ctx, u32 id) = nullptr;
};
extern NtrSchedTap NtrSched;

// ntr-recomp: read-only tap for native timer shadow comparator (NTR_TIMERS=compare|shadow)
// and authority seam for NTR_TIMERS=native.
struct NtrTimerTap
{
    void* ctx = nullptr;
    bool native = false;

    // Compare/shadow mode taps (read-only; used when native == false):
    void (*write_reload)(void* ctx, u32 tid, u16 reload) = nullptr;
    void (*write_cnt)(void* ctx, u32 tid, u16 cnt, u32 ref_counter, u16 ref_reload, u16 ref_cnt) = nullptr;
    void (*irq_raise)(void* ctx, u32 cpu, u32 irq, u64 timestamp) = nullptr;
    void (*run_timers)(void* ctx, u32 cpu, s32 cycles, u64 timestamp,
                       const u32* ref_counters, const u16* ref_reloads, const u16* ref_cnts) = nullptr;

    // Native authority mode hooks (used when native == true; melonDS RunTimer/HandleTimerOverflow are skipped):
    void (*native_write_reload)(void* ctx, u32 tid, u16 reload) = nullptr;
    void (*native_write_cnt)(void* ctx, u32 tid, u16 cnt) = nullptr;
    u16 (*native_get_counter)(void* ctx, u32 tid) = nullptr;
    u16 (*native_get_cnt)(void* ctx, u32 tid) = nullptr;
    void (*native_run_timers)(void* ctx, u32 cpu, s32 cycles, u64 timestamp) = nullptr;

    // Proof counter: incremented whenever melonDS's own RunTimers body executes.
    u64 melonds_run_timer_calls = 0;
};
extern NtrTimerTap NtrTimer;

// ntr-recomp: read-only tap for native IPC (PXI) shadow comparator (NTR_IPC=shadow).
struct NtrIpcState
{
    u16 sync[2];
    u16 fifo_cnt[2];
    u32 fifo_level[2];
    u32 fifo_words[2][16];
};

// ntr-recomp: which IPC register a native hook is being asked about. The IO handlers decode the
// address themselves, so each call site names its own register rather than our module re-deriving
// it: "handled" is then true exactly where melonDS implements that (address, width) combination.
enum
{
    NtrIpcKind_Sync = 0,
    NtrIpcKind_FifoCnt,
    NtrIpcKind_FifoSend,
    NtrIpcKind_FifoRecv,
};

struct NtrIpcTap
{
    void* ctx = nullptr;
    bool native = false;
    void (*irq_raise)(void* ctx, u32 cpu, u32 irq, u64 timestamp) = nullptr;

    // Native authority hooks (used when native == true; melonDS's own IPC logic is skipped).
    // byte_offset is the byte within the register for 8-bit accesses, 0 otherwise. Both return
    // true when they handled the access. The timestamp is whatever melonDS passes its own tap at
    // that site, which is not always the accessing CPU's clock -- see the FIFORECV sites.
    bool (*own_read)(void* ctx, u32 cpu, u32 kind, u32 width, u32 byte_offset, u64 timestamp,
                     u32* out) = nullptr;
    bool (*own_write)(void* ctx, u32 cpu, u32 kind, u32 width, u32 byte_offset, u32 val,
                      u64 timestamp) = nullptr;
    void (*own_reset)(void* ctx) = nullptr;

    // Proof counters: incremented whenever melonDS's own IPC logic executes.
    u64 melonds_read_calls = 0;
    u64 melonds_write_calls = 0;

    // Compare/shadow taps (read-only; used when native == false):
    void (*sync_read)(void* ctx, u32 cpu, u32 width, u32 addr, u32 ref_val, const NtrIpcState* state) = nullptr;
    void (*sync_write)(void* ctx, u32 cpu, u32 width, u32 addr, u32 val, u64 timestamp, const NtrIpcState* state) = nullptr;
    void (*fifo_cnt_read)(void* ctx, u32 cpu, u16 ref_val, const NtrIpcState* state) = nullptr;
    void (*fifo_cnt_write)(void* ctx, u32 cpu, u16 val, u64 timestamp, const NtrIpcState* state) = nullptr;
    void (*fifo_send)(void* ctx, u32 cpu, u32 val, u64 timestamp, const NtrIpcState* state) = nullptr;
    void (*fifo_recv)(void* ctx, u32 cpu, u32 ref_val, u64 timestamp, const NtrIpcState* state) = nullptr;
};
extern NtrIpcTap NtrIpc;

// ntr-recomp: read-only tap for native DMA shadow comparator (NTR_DMA=shadow).
struct NtrDmaState
{
    u32 src_addr;
    u32 dst_addr;
    u32 cnt;
    u32 start_mode;
    u32 cur_src_addr;
    u32 cur_dst_addr;
    u32 rem_count;
    u32 iter_count;
    s32 src_addr_inc;
    s32 dst_addr_inc;
    u32 running;
    bool in_progress;
    bool executing;
    bool stall;
    bool is_gxfifo_dma;
};

struct NtrDmaTap
{
    void* ctx = nullptr;
    bool native = false;

    // Shadow mode taps (read-only; used when native == false):
    void (*write_src)(void* ctx, u32 id, u32 val, const NtrDmaState* state) = nullptr;
    void (*write_dst)(void* ctx, u32 id, u32 val, const NtrDmaState* state) = nullptr;
    void (*write_cnt)(void* ctx, u32 id, u32 val, const NtrDmaState* state) = nullptr;
    void (*start)(void* ctx, u32 id, u64 timestamp, const NtrDmaState* state) = nullptr;
    void (*stop_if_needed)(void* ctx, u32 id, u32 mode, const NtrDmaState* state) = nullptr;
    void (*stall_if_running)(void* ctx, u32 id, const NtrDmaState* state) = nullptr;
    void (*begin_run)(void* ctx, u32 id, const NtrDmaState* state) = nullptr;
    void (*unit_transfer)(void* ctx, u32 id, u32 width_bytes, u32 src_addr, u32 dst_addr, u32 val) = nullptr;
    void (*irq_raise)(void* ctx, u32 cpu, u32 irq, u64 timestamp) = nullptr;
    void (*end_run)(void* ctx, u32 id, u64 timestamp, const NtrDmaState* state) = nullptr;

    // Native authority mode hooks (used when native == true; melonDS DMA Start/Run/WriteCnt bodies are skipped):
    void (*native_write_src)(void* ctx, u32 id, u32 val) = nullptr;
    void (*native_write_dst)(void* ctx, u32 id, u32 val) = nullptr;
    void (*native_write_cnt)(void* ctx, u32 id, u32 val) = nullptr;
    void (*native_start)(void* ctx, u32 id) = nullptr;
    void (*native_stop_if_needed)(void* ctx, u32 id, u32 mode) = nullptr;
    void (*native_stall_if_running)(void* ctx, u32 id) = nullptr;
    void (*native_run)(void* ctx, u32 id) = nullptr;

    // Proof counters: incremented whenever melonDS's own Start / Run9 / Run7 bodies execute.
    u64 melonds_start_calls = 0;
    u64 melonds_run_calls = 0;
};
extern NtrDmaTap NtrDma;

struct SchedEvent
{
    std::array<EventFunc, MaxEventFunctions> Funcs;
    void* That;
    u64 Timestamp;
    u32 FuncID;
    u32 Param;
};
enum
{
    IRQ_VBlank = 0,
    IRQ_HBlank,
    IRQ_VCount,
    IRQ_Timer0,
    IRQ_Timer1,
    IRQ_Timer2,
    IRQ_Timer3,
    IRQ_RTC,
    IRQ_DMA0,
    IRQ_DMA1,
    IRQ_DMA2,
    IRQ_DMA3,
    IRQ_Keypad,
    IRQ_GBASlot,
    IRQ_Unused14,
    IRQ_Unused15,
    IRQ_IPCSync,
    IRQ_IPCSendDone,
    IRQ_IPCRecv,
    IRQ_CartXferDone,
    IRQ_CartIREQMC,   // IRQ triggered by game cart (example: Pokémon Typing Adventure, BT controller)
    IRQ_GXFIFO,
    IRQ_LidOpen,
    IRQ_SPI,
    IRQ_Wifi,

    // DSi IRQs
    IRQ_DSi_DSP = 24,
    IRQ_DSi_Camera,
    IRQ_DSi_Cart2XferDone,
    IRQ_DSi_Cart2IREQMC,
    IRQ_DSi_NDMA0,
    IRQ_DSi_NDMA1,
    IRQ_DSi_NDMA2,
    IRQ_DSi_NDMA3,
};

enum
{
    // DSi ARM7-side IE2/IF2
    IRQ2_DSi_GPIO18_0 = 0,
    IRQ2_DSi_GPIO18_1,
    IRQ2_DSi_GPIO18_2,
    IRQ2_DSi_Unused3,
    IRQ2_DSi_GPIO33_0,
    IRQ2_DSi_Headphone,
    IRQ2_DSi_BPTWL,
    IRQ2_DSi_GPIO33_3, // "sound enable input"
    IRQ2_DSi_SDMMC,
    IRQ2_DSi_SD_Data1,
    IRQ2_DSi_SDIO,
    IRQ2_DSi_SDIO_Data1,
    IRQ2_DSi_AES,
    IRQ2_DSi_I2C,
    IRQ2_DSi_MicExt
};

enum
{
    CPUStop_DMA9_0 = (1<<0),
    CPUStop_DMA9_1 = (1<<1),
    CPUStop_DMA9_2 = (1<<2),
    CPUStop_DMA9_3 = (1<<3),
    CPUStop_NDMA9_0 = (1<<4),
    CPUStop_NDMA9_1 = (1<<5),
    CPUStop_NDMA9_2 = (1<<6),
    CPUStop_NDMA9_3 = (1<<7),
    CPUStop_DMA9 = 0xFFF,

    CPUStop_DMA7_0 = (1<<16),
    CPUStop_DMA7_1 = (1<<17),
    CPUStop_DMA7_2 = (1<<18),
    CPUStop_DMA7_3 = (1<<19),
    CPUStop_NDMA7_0 = (1<<20),
    CPUStop_NDMA7_1 = (1<<21),
    CPUStop_NDMA7_2 = (1<<22),
    CPUStop_NDMA7_3 = (1<<23),
    CPUStop_DMA7 = (0xFFF<<16),

    CPUStop_Wakeup = (1<<29),
    CPUStop_Sleep = (1<<30),
    CPUStop_GXStall = (1<<31),
};

struct Timer
{
    u16 Reload;
    u16 Cnt;
    u32 Counter;
    u32 CycleShift;
};

enum
{
    Mem9_ITCM       = 0x00000001,
    Mem9_DTCM       = 0x00000002,
    Mem9_BIOS       = 0x00000004,
    Mem9_MainRAM    = 0x00000008,
    Mem9_WRAM       = 0x00000010,
    Mem9_IO         = 0x00000020,
    Mem9_Pal        = 0x00000040,
    Mem9_OAM        = 0x00000080,
    Mem9_VRAM       = 0x00000100,
    Mem9_GBAROM     = 0x00020000,
    Mem9_GBARAM     = 0x00040000,

    Mem7_BIOS       = 0x00000001,
    Mem7_MainRAM    = 0x00000002,
    Mem7_WRAM       = 0x00000004,
    Mem7_IO         = 0x00000008,
    Mem7_Wifi0      = 0x00000010,
    Mem7_Wifi1      = 0x00000020,
    Mem7_VRAM       = 0x00000040,
    Mem7_GBAROM     = 0x00000100,
    Mem7_GBARAM     = 0x00000200,

    // TODO: add DSi regions!
};

// supported GBA slot addon types
enum
{
    GBAAddon_RAMExpansion = 1,
    GBAAddon_RumblePak = 2,
    // Each game in the GBA Boktai trilogy uses the same solar sensor,
    // but Lunar Knights (the only NDS game to use the solar sensor)
    // applies slightly different effects depending on the game.
    GBAAddon_SolarSensorBoktai1 = 3,
    GBAAddon_SolarSensorBoktai2 = 4,
    GBAAddon_SolarSensorBoktai3 = 5,
    GBAAddon_MotionPakHomebrew = 6,
    GBAAddon_MotionPakRetail = 7,
    GBAAddon_GuitarGrip = 8,
};

class SPU;
class SPIHost;
class RTC;
class Wifi;

class AREngine;
class GPU;
class ARMJIT;

class NDS
{
private:
#ifdef JIT_ENABLED
    bool EnableJIT;
#endif
#ifdef GDBSTUB_ENABLED
    bool EnableGDBStub = false;
#endif

public: // TODO: Encapsulate the rest of these members
    void* UserData;
    NtrInterpreterCensusTap InterpreterCensus;

    int ConsoleType;
    int CurCPU;

    SchedEvent SchedList[Event_MAX] {};
    u8 ARM9MemTimings[0x40000][8];
    u32 ARM9Regions[0x40000];
    u8 ARM7MemTimings[0x20000][4];
    u32 ARM7Regions[0x20000];

    u32 NumFrames;
    u32 NumLagFrames;
    bool LagFrameFlag;

    // no need to worry about those overflowing, they can keep going for atleast 4350 years
    u64 ARM9Timestamp, ARM9Target;
    u64 ARM7Timestamp, ARM7Target;
    u32 ARM9ClockShift;

    u32 IME[2];
    u32 IE[2];
    u32 IF[2];
    u32 IE2;
    u32 IF2;
    Timer Timers[8];

    u32 CPUStop;

    u16 PowerControl9;

    u16 ExMemCnt[2];

protected:
    // These BIOS arrays should be declared *before* the component objects (JIT, SPI, etc.)
    // so that they're initialized before the component objects' constructors run.
    std::array<u8, ARM9BIOSSize> ARM9BIOS;
    std::array<u8, ARM7BIOSSize> ARM7BIOS;
    bool ARM9BIOSNative;
    bool ARM7BIOSNative;
public: // TODO: Encapsulate the rest of these members
    u16 ARM7BIOSProt;

    u8* MainRAM;
    u32 MainRAMMask;

    const u32 MainRAMMaxSize = 0x1000000;

    const u32 SharedWRAMSize = 0x8000;
    u8* SharedWRAM;

    MemRegion SWRAM_ARM9;
    MemRegion SWRAM_ARM7;

    u32 KeyInput;
    u16 RCnt;

    // JIT MUST be declared before all other component objects,
    // as they'll need the memory that it allocates in its constructor!
    // (Reminder: C++ fields are initialized in the order they're declared,
    // regardless of what the constructor's initializer list says.)
    melonDS::ARMJIT JIT;
    ARMv5 ARM9;
    ARMv4 ARM7;
    melonDS::SPU SPU;
    melonDS::Mic Mic;
    SPIHost SPI;
    melonDS::RTC RTC;
    melonDS::Wifi Wifi;
    NDSCart::NDSCartSlot NDSCartSlot;
    GBACart::GBACartSlot GBACartSlot;
    melonDS::GPU GPU;
    melonDS::AREngine AREngine;

    const u32 ARM7WRAMSize = 0x10000;
    u8* ARM7WRAM;

    // provision for DSi second cart slot
    NDSCart::NDSCartSlot* NDSCartSlots[2];

    virtual void Reset();
    void Start();

    /// Stop the emulator.
    virtual void Stop(Platform::StopReason reason = Platform::StopReason::External);

    bool DoSavestate(Savestate* file);

    void SetARM9RegionTimings(u32 addrstart, u32 addrend, u32 region, int buswidth, int nonseq, int seq);
    void SetARM7RegionTimings(u32 addrstart, u32 addrend, u32 region, int buswidth, int nonseq, int seq);

    void LoadBIOS();

    /// @return \c true if the loaded ARM9 BIOS image is a known dump
    /// of a native DS-compatible ARM9 BIOS.
    [[nodiscard]] bool IsLoadedARM9BIOSKnownNative() const noexcept { return ARM9BIOSNative; }
    [[nodiscard]] const std::array<u8, ARM9BIOSSize>& GetARM9BIOS() const noexcept { return ARM9BIOS; }
    void SetARM9BIOS(const std::array<u8, ARM9BIOSSize>& bios) noexcept;

    [[nodiscard]] const std::array<u8, ARM7BIOSSize>& GetARM7BIOS() const noexcept { return ARM7BIOS; }
    void SetARM7BIOS(const std::array<u8, ARM7BIOSSize>& bios) noexcept;

    /// @return \c true if the loaded ARM7 BIOS image is a known dump
    /// of a native DS-compatible ARM9 BIOS.
    [[nodiscard]] bool IsLoadedARM7BIOSKnownNative() const noexcept { return ARM7BIOSNative; }

    [[nodiscard]] NDSCart::CartCommon* GetNDSCart() { return NDSCartSlot.GetCart(); }
    [[nodiscard]] const NDSCart::CartCommon* GetNDSCart() const { return NDSCartSlot.GetCart(); }
    virtual void SetNDSCart(std::unique_ptr<NDSCart::CartCommon>&& cart);
    [[nodiscard]] bool CartInserted() const noexcept { return NDSCartSlot.GetCart() != nullptr; }
    virtual std::unique_ptr<NDSCart::CartCommon> EjectCart() { return NDSCartSlot.EjectCart(); }

    [[nodiscard]] u8* GetNDSSave() { return NDSCartSlot.GetSaveMemory(); }
    [[nodiscard]] const u8* GetNDSSave() const { return NDSCartSlot.GetSaveMemory(); }
    [[nodiscard]] u32 GetNDSSaveLength() const { return NDSCartSlot.GetSaveMemoryLength(); }
    void SetNDSSave(const u8* savedata, u32 savelen);

    const Firmware& GetFirmware() const { return SPI.GetFirmwareMem()->GetFirmware(); }
    Firmware& GetFirmware() { return SPI.GetFirmwareMem()->GetFirmware(); }
    void SetFirmware(Firmware&& firmware) { SPI.GetFirmwareMem()->SetFirmware(std::move(firmware)); }

    const Renderer& GetRenderer() const noexcept { return GPU.GetRenderer(); }
    Renderer& GetRenderer() noexcept { return GPU.GetRenderer(); }
    void SetRenderer(std::unique_ptr<Renderer>&& renderer) noexcept
    {
        if (renderer != nullptr)
            GPU.SetRenderer(std::move(renderer));
    }

    virtual bool NeedsDirectBoot() const;
    void SetupDirectBoot(const std::string& romname);
    virtual void SetupDirectBoot();

    [[nodiscard]] GBACart::CartCommon* GetGBACart() { return (ConsoleType == 1) ? nullptr : GBACartSlot.GetCart(); }
    [[nodiscard]] const GBACart::CartCommon* GetGBACart() const {  return (ConsoleType == 1) ? nullptr : GBACartSlot.GetCart(); }

    /// Inserts a GBA cart into the emulated console's Slot-2.
    ///
    /// @param cart The GBA cart, most likely (but not necessarily) returned from GBACart::ParseROM.
    /// To insert an accessory that doesn't use a ROM image
    /// (e.g. the Expansion Pak), create it manually and pass it here.
    /// If \c nullptr, the existing cart is ejected.
    /// If this is a DSi, this method does nothing.
    ///
    /// @post \c cart is \c nullptr and this NDS takes ownership
    /// of the cart object it held, if any.
    void SetGBACart(std::unique_ptr<GBACart::CartCommon>&& cart) { if (ConsoleType == 0) GBACartSlot.SetCart(std::move(cart)); }

    u8* GetGBASave() { return GBACartSlot.GetSaveMemory(); }
    const u8* GetGBASave() const { return GBACartSlot.GetSaveMemory(); }
    u32 GetGBASaveLength() const { return GBACartSlot.GetSaveMemoryLength(); }
    void SetGBASave(const u8* savedata, u32 savelen);

    std::unique_ptr<GBACart::CartCommon> EjectGBACart() { return GBACartSlot.EjectCart(); }

    u32 RunFrame();

    bool IsRunning() const noexcept { return Running; }

    void TouchScreen(u16 x, u16 y);
    void ReleaseScreen();

    void SetKeyMask(u32 mask);

    bool IsLidClosed() const;
    void SetLidClosed(bool closed);

    void RegisterEventFuncs(u32 id, void* that, const EventFuncList& funcs);
    void UnregisterEventFuncs(u32 id);
    void ScheduleEvent(u32 id, bool periodic, s32 delay, u32 funcid, u32 param);
    void CancelEvent(u32 id);

    void debug(u32 p);

    void Halt();

    void MapSharedWRAM(u8 val);

    void UpdateIRQ(u32 cpu);
    // ntr-recomp (NTR_IPC=native): entry dispatchers for the IPC registers. True = ntr::Ipc handled
    // the access and the caller must return immediately. The (address, width) pairs they accept are
    // exactly the ones melonDS implements inline; the cases that merely delegate to a narrower
    // handler (a 32-bit read of IPCFIFOCNT, a 32-bit write of IPCSYNC/IPCFIFOCNT) are deliberately
    // absent, so they still re-enter the 16-bit path and get handled there.
    bool NtrIpcNativeRead(u32 cpu, u32 addr, u32 width, u32* out);
    bool NtrIpcNativeWrite(u32 cpu, u32 addr, u32 width, u32 val);

    void SetIRQ(u32 cpu, u32 irq);
    void ClearIRQ(u32 cpu, u32 irq);
    void SetIRQ2(u32 irq);
    void ClearIRQ2(u32 irq);
    bool HaltInterrupted(u32 cpu) const;
    void StopCPU(u32 cpu, u32 mask);
    void ResumeCPU(u32 cpu, u32 mask);
    void GXFIFOStall();
    void GXFIFOUnstall();

    u32 GetPC(u32 cpu) const;
    u64 GetSysClockCycles(int num);
    u64 GetSysTimestamp() const noexcept { return SysTimestamp; }
    void NocashPrint(u32 cpu, u32 addr, bool appendNewline = true);

    void MonitorARM9Jump(u32 addr);

    virtual bool DMAsInMode(u32 cpu, u32 mode) const;
    virtual bool DMAsRunning(u32 cpu) const;
    virtual void CheckDMAs(u32 cpu, u32 mode);
    virtual void StopDMAs(u32 cpu, u32 mode);

    void RunTimers(u32 cpu);

    virtual u8 ARM9Read8(u32 addr);
    virtual u16 ARM9Read16(u32 addr);
    virtual u32 ARM9Read32(u32 addr);
    virtual void ARM9Write8(u32 addr, u8 val);
    virtual void ARM9Write16(u32 addr, u16 val);
    virtual void ARM9Write32(u32 addr, u32 val);

    virtual bool ARM9GetMemRegion(u32 addr, bool write, MemRegion* region);

    virtual u8 ARM7Read8(u32 addr);
    virtual u16 ARM7Read16(u32 addr);
    virtual u32 ARM7Read32(u32 addr);
    virtual void ARM7Write8(u32 addr, u8 val);
    virtual void ARM7Write16(u32 addr, u16 val);
    virtual void ARM7Write32(u32 addr, u32 val);

    virtual bool ARM7GetMemRegion(u32 addr, bool write, MemRegion* region);

    virtual u8 ARM9IORead8(u32 addr);
    virtual u16 ARM9IORead16(u32 addr);
    virtual u32 ARM9IORead32(u32 addr);
    virtual void ARM9IOWrite8(u32 addr, u8 val);
    virtual void ARM9IOWrite16(u32 addr, u16 val);
    virtual void ARM9IOWrite32(u32 addr, u32 val);

    virtual u8 ARM7IORead8(u32 addr);
    virtual u16 ARM7IORead16(u32 addr);
    virtual u32 ARM7IORead32(u32 addr);
    virtual void ARM7IOWrite8(u32 addr, u8 val);
    virtual void ARM7IOWrite16(u32 addr, u16 val);
    virtual void ARM7IOWrite32(u32 addr, u32 val);

#ifdef JIT_ENABLED
    [[nodiscard]] bool IsJITEnabled() const noexcept { return EnableJIT; }
    void SetJITArgs(std::optional<JITArgs> args) noexcept;
#else
    [[nodiscard]] bool IsJITEnabled() const noexcept { return false; }
    void SetJITArgs(std::optional<JITArgs> args) noexcept {}
#endif

#ifdef GDBSTUB_ENABLED
    void SetGdbArgs(std::optional<GDBArgs> args) noexcept;
#else
    void SetGdbArgs(std::optional<GDBArgs> args) noexcept {}
#endif

protected:
    void InitTimings();
    u32 SchedListMask;
    u64 SysTimestamp;
    u8 WRAMCnt;
    u8 PostFlag9;
    u8 PostFlag7;
    u16 PowerControl7;
    u16 WifiWaitCnt;
    u8 TimerCheckMask[2];
    u64 TimerTimestamp[2];
    DMA DMAs[8];
    u32 DMA9Fill[4];
    u16 IPCSync9, IPCSync7;
    u16 IPCFIFOCnt9, IPCFIFOCnt7;
    FIFO<u32, 16> IPCFIFO9; // FIFO in which the ARM9 writes
    FIFO<u32, 16> IPCFIFO7;
    u16 DivCnt;
    alignas(u64) u32 DivNumerator[2];
    alignas(u64) u32 DivDenominator[2];
    alignas(u64) u32 DivQuotient[2];
    alignas(u64) u32 DivRemainder[2];
    u16 SqrtCnt;
    alignas(u64) u32 SqrtVal[2];
    u32 SqrtRes;
    u16 KeyCnt[2];
    bool Running;
    bool RunningGame;
    u64 LastSysClockCycles;
    u64 FrameStartTimestamp;
    u64 NextTarget();
    u64 NextTargetSleep();
    void CheckKeyIRQ(u32 cpu, u32 oldkey, u32 newkey);
    void Reschedule(u64 target);
    void RescheduleFor(u32 cpu, u64 target);  // ntr-recomp: Reschedule with the CPU chosen by the caller
    void RunSystemSleep(u64 timestamp);
    void RunSystem(u64 timestamp);
    void HandleTimerOverflow(u32 tid);
    u16 TimerGetCounter(u32 timer);
    u16 TimerGetCnt(u32 timer) const;
    void TimerSetReload(u32 id, u16 val);
    void TimerStart(u32 id, u16 cnt);
    void StartDiv();
    void DivDone(u32 param);
    void SqrtDone(u32 param);
    void StartSqrt();
    void RunTimer(u32 tid, s32 cycles);
    void UpdateWifiTimings();
    void SetWifiWaitCnt(u16 val);
    void SetExMemCnt(u32 cpu, u16 val, u16 mask);
    void SetGBASlotTimings();
    void EnterSleepMode();
    template <CPUExecuteMode cpuMode>
    u32 RunFrame();

public:
    NDS(NDSArgs&& args, void* userdata = nullptr) noexcept : NDS(std::move(args), 0, userdata) {}
    NDS() noexcept;
    virtual ~NDS() noexcept;
    NDS(const NDS&) = delete;
    NDS& operator=(const NDS&) = delete;
    NDS(NDS&&) = delete;
    NDS& operator=(NDS&&) = delete;

    static thread_local NDS* Current;
protected:
    explicit NDS(NDSArgs&& args, int type, void* userdata) noexcept;
    virtual u32 GetSavestateConfig();
    virtual void DoSavestateExtra(Savestate* file) {}
};

}
#endif // NDS_H
