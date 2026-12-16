// Four Swords Anniversary Edition (KQ9E): the game's hooks (kq9e/config/hooks.txt), looked up by name when the
// recompiled game module is loaded.
#include "kq9e_hooks.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "netplay/wm_net.hpp"
#include "ntr/nitro.h"
#include "ntr/recomp.h"

#ifndef KQ9E_DEV_NET_SWITCHES
#define KQ9E_DEV_NET_SWITCHES 1
#endif

namespace {
const kq9e::GameAddresses* g_addresses = &kq9e::kUsaGameAddresses;

}  // namespace

extern "C" void kq9e_os_irq_handler(NtrCpu* c) { ntr::nitro::irq_handler(c, g_addresses->irq_table, g_addresses->irq_thread_switch); }
// The ARM7's OS_IrqHandler (0x037C3DD0): IRQ tables 0x037E4F84 (IE/IF) and 0x037E4F48 (IE2/IF2), registers saved at
// 0x037FC4C8, OS_IrqHandler_ThreadSwitch at 0x037C3E90 (the addresses in its literal pool).
extern "C" void kq9e_arm7_irq_handler(NtrCpu* c) {
    ntr::arm7::irq_dispatch(c, g_addresses->arm7_irq_ie_if, g_addresses->arm7_irq_ie2_if2,
                            g_addresses->arm7_irq_registers, g_addresses->arm7_irq_thread_switch);
}

// ---- Netplay research: the game's input delay ----
// The link code keeps a 16-frame ring of every player's buttons (0x02134C90, 0x20 bytes per player; 0xC000 = none
// yet). Each frame it checks that every player's entry for frame-2 is there (0x02028944) and uses the entries for
// frame-3 (0x02029650): an input delay of 2 frames, matching the hardware's DataSharing latency. KQ9E_INPUT_DELAY=D
// moves both by D-2 frames.
namespace {
int input_delay() {
    const int nd = kq9e::net::input_delay();
    // Online sessions: always honour the negotiated delay (even 2). The env override
    // is a local testing knob and must not leak into online play.
    if (kq9e::net::client().joined() || nd != 2) return nd;
#if KQ9E_DEV_NET_SWITCHES
    static const int d = [] {
        const char* e = std::getenv("KQ9E_INPUT_DELAY");
        if (!e) return 2;
        int v = std::atoi(e);
        if (v < 2) v = 2;
        if (v > 12) v = 12;
        if (v != 2) std::fprintf(stderr, "link: input delay %d frames\n", v);
        return v;
    }();
    return d;
#else
    return 2;
#endif
}
void guest_call(NtrCpu* c, uint32_t fn) { ntr_call(c, fn); }
}  // namespace

// 0x02028944: are every player's buttons for frame-D in? If not, link mode 2 (wait); else take the frame's data.
extern "C" int kq9e_link_inputs_ready(NtrCpu* c) {
    const int d = input_delay();
    if (d == 2) return 0;
    const uint32_t r4 = c->r[4], r5 = c->r[5];
    guest_call(c, g_addresses->guest_call_0);
    const uint32_t obj = c->r[0];
    guest_call(c, g_addresses->guest_call_1);
    const uint32_t frame = ntr_rd32(c, g_addresses->link_frame);
    const uint32_t players = ntr_rd8(c, g_addresses->link_state + 3);
    const uint32_t idx = (frame - uint32_t(d)) & 0xF;
    // Frames before the session's first count as "no buttons, ready": the game's own init (0x0202877C) marks only
    // the 2 frames before it so, enough for its delay of 2; with more delay the older slots stay "none yet".
    bool ready = true;
    if (int32_t(frame) - d >= 0)
        for (int p = 0; p < 4; p++)
            if ((players & (1u << p)) && ntr_rd16(c, g_addresses->input_ring + p * 0x20 + idx * 2) == 0xC000) ready = false;
    // As the original (0x020289E0..): mode 2 when everyone's buttons for the frame are in (or, in the other branch,
    // when 0x02092190 says 0); otherwise the 0x34-byte copy.
    guest_call(c, g_addresses->guest_call_2);
    bool go;
    if (c->r[0] == 0) {
        go = ready;
    } else {
        c->r[0] = obj;
        guest_call(c, g_addresses->guest_call_3);
        go = c->r[0] == 0;
    }
    if (go) {
        ntr_wr32(c, g_addresses->link_state + 8, 2);
    } else {
        c->r[0] = g_addresses->link_state + 0x44;
        c->r[1] = g_addresses->link_state + 0x10;
        c->r[2] = 0x34;
        guest_call(c, g_addresses->copy8);
    }
    c->r[4] = r4;
    c->r[5] = r5;
    return 1;
}

// 0x02029650: every player's buttons for this frame (frame-D-1 in the ring), and which are newly pressed.
extern "C" int kq9e_link_take_inputs(NtrCpu* c) {
    const int d = input_delay();
    if (d == 2) return 0;
    guest_call(c, g_addresses->guest_call_0);
    const uint32_t frame = ntr_rd32(c, g_addresses->link_frame);
    const int32_t cur_frame = int32_t(frame) - d - 1;
    const uint32_t idx = uint32_t(cur_frame) & 0xF;
    static FILE* log = [] {
        const char* t = std::getenv("KQ9E_LINK_LOG");
        return t ? std::fopen(t, "w") : nullptr;
    }();
    if (log) {
        std::fprintf(log, "%u", frame);
        for (uint32_t p = 0; p < 4; p++)
            std::fprintf(log, " %04x", int32_t(frame) - d - 1 < 0 ? 0 : ntr_rd16(c, g_addresses->input_ring + p * 0x20 + idx * 2) & 0x1FFF);
        std::fprintf(log, "\n");
        std::fflush(log);
    }
    for (uint32_t p = 0; p < 4; p++) {
        // Frames before the session's first are "no buttons" (with delay 2 the first packets' history fills
        // those slots with 0xC000; with more delay they would hold leftovers that differ between consoles).
        const bool before_start = cur_frame < 0;
        const uint32_t now = before_start ? 0 : ntr_rd16(c, g_addresses->input_ring + p * 0x20 + idx * 2) & 0x1FFF;
        // Warmup only: the first few frames have no valid prior state. Do NOT suppress on rollback replay
        // (cur_frame can go backwards) — delay is frozen per session and pad_now is rolled back in RAM.
        const uint32_t trig = (int32_t(frame) < 8) ? 0 : (now & ~ntr_rd16(c, g_addresses->pad_now + p * 2)) & 0xFFFF;
        ntr_wr16(c, g_addresses->pad_trig + p * 2, trig);
        ntr_wr16(c, g_addresses->pad_now + p * 2, now);
    }
    return 1;
}

// ---- Netplay research: WM commands and callbacks (KQ9E_WM_TRACE=file) ----
// ARM9 -> ARM7: PXI_SendWordByFifo(10, command block, 0) (0x0201A1DC); ARM7 -> ARM9: WmReceiveFifo(10, callback
// block, err) (0x0201EEDC), registered for PXI tag 10.
namespace {
FILE* wm_trace() {
    static FILE* f = [] {
        const char* t = std::getenv("KQ9E_WM_TRACE");
        return t ? std::fopen(t, "w") : nullptr;
    }();
    return f;
}
uint64_t g_wm_seq = 0;
void wm_dump(NtrCpu* c, const char* what, uint32_t word, uint32_t block) {
    FILE* f = wm_trace();
    std::fprintf(f, "%llu %s %08x %08x", (unsigned long long)g_wm_seq++, what, word, block);
    for (int i = 0; i < 48; i++) std::fprintf(f, " %08x", ntr_rd32(c, block + i * 4));
    std::fprintf(f, "\n");
    std::fflush(f);
}
}  // namespace

extern "C" int kq9e_pxi_send_word(NtrCpu* c) {
    if (c->r[0] == 10 && wm_trace()) wm_dump(c, "cmd", c->r[1], c->r[1]);
    return kq9e::net::on_pxi_send(c) ? 1 : 0;
}

extern "C" int kq9e_wm_start_datasharing(NtrCpu* c) { return kq9e::net::on_ds_start(c) ? 1 : 0; }
extern "C" int kq9e_wm_end_datasharing(NtrCpu* c) { return kq9e::net::on_ds_end(c) ? 1 : 0; }

extern "C" void kq9e_wm_receive(NtrCpu* c) {
    if (c->r[0] == 10 && c->r[2] == 0 && wm_trace()) {
        wm_dump(c, "cb", c->r[1], c->r[1]);
        if ((ntr_rd32(c, c->r[1]) & 0xFFFF) == 0x26 && ntr_rd16(c, c->r[1] + 8) == 5)
            wm_dump(c, "bss", 0, ntr_rd32(c, c->r[1] + 0x10));
        // WMStatus (address given in the ENABLE command): the words that changed since the last callback.
        static uint32_t prev[0x900 / 4];
        FILE* f = wm_trace();
        std::fprintf(f, "  status");
        for (uint32_t i = 0; i < 0x900 / 4; i++) {
            const uint32_t v = ntr_rd32(c, g_addresses->wm_status + i * 4);
            if (v != prev[i]) std::fprintf(f, " %03x=%08x", i * 4, v);
            prev[i] = v;
        }
        std::fprintf(f, "\n");
    }
}

// ---- Netplay research: WM_StepDataSharing with extra latency ----
// KQ9E_DS_EXTRA=L delays every data set the game receives by L more steps (on top of the hardware's 2), the same
// on every console, to test how the game copes with a longer DataSharing latency.
namespace {
constexpr uint32_t kWmDataSetSize = 512;  // WMDataSet: aidBitmap, receivedBitmap, 508 bytes of data
constexpr uint32_t kWmErrNoDataset = 5;
bool g_in_step = false;
int g_extra = -1;
std::deque<std::vector<uint32_t>> g_sets;
uint64_t g_steps = 0;
}  // namespace

extern "C" int kq9e_wm_step_datasharing(NtrCpu* c) {
    if (kq9e::net::on_ds_step(c)) return 1;
    if (g_in_step) return 0;  // the original, called from below
    if (g_extra < 0) {
        const char* e = std::getenv("KQ9E_DS_EXTRA");
        g_extra = e ? std::atoi(e) : 0;
        if (g_extra) std::fprintf(stderr, "datasharing: %d extra steps of latency\n", g_extra);
    }
    const uint32_t set = c->r[2], send = c->r[1];
    static FILE* trace = [] {
        const char* t = std::getenv("KQ9E_DS_TRACE");
        return t ? std::fopen(t, "w") : nullptr;
    }();
    uint8_t sent[56];
    for (int i = 0; i < 56; i++) sent[i] = uint8_t(ntr_rd8(c, send + i));
    g_in_step = true;
    ntr_call(c, g_addresses->wm_step);
    g_in_step = false;
    uint32_t res = c->r[0];
    if (trace) {
        std::fprintf(trace, "%llu frame %u ret %u send ", (unsigned long long)g_steps,
                     ntr_rd32(c, g_addresses->ds_trace_frame), res);
        for (uint8_t b : sent) std::fprintf(trace, "%02x", b);
    }
    if (!g_extra) {
        if (trace) {
            std::fprintf(trace, " set %04x %04x ", ntr_rd16(c, set), ntr_rd16(c, set + 2));
            for (uint32_t i = 0; i < 4 * 56 && res == 0; i++) std::fprintf(trace, "%02x", ntr_rd8(c, set + 4 + i));
            std::fprintf(trace, "\n");
        }
        g_steps++;
        return 1;
    }
    if (res == 0) {
        std::vector<uint32_t> d(kWmDataSetSize / 4);
        for (uint32_t i = 0; i < d.size(); i++) d[i] = ntr_rd32(c, set + i * 4);
        g_sets.push_back(std::move(d));
        if (g_sets.size() > size_t(g_extra)) {
            const std::vector<uint32_t>& out = g_sets.front();
            for (uint32_t i = 0; i < out.size(); i++) ntr_wr32(c, set + i * 4, out[i]);
            g_sets.pop_front();
        } else {
            res = kWmErrNoDataset;
        }
    }
    if (trace) {
        std::fprintf(trace, " out %u set %04x %04x ", res, ntr_rd16(c, set), ntr_rd16(c, set + 2));
        for (uint32_t i = 0; i < 4 * 56 && res == 0; i++) std::fprintf(trace, "%02x", ntr_rd8(c, set + 4 + i));
        std::fprintf(trace, "\n");
    }
    if (++g_steps % 600 == 0) std::fprintf(stderr, "datasharing: %llu steps, %zu queued\n", (unsigned long long)g_steps, g_sets.size());
    c->r[0] = res;
    return 1;
}


// BIOS call wrappers in the encrypted secure area (hooks.txt): svc N, then return.
static void call_swi(NtrCpu* c, uint8_t swi, uint32_t address, const char* name) {
    if (!address) {
        std::fprintf(stderr, "unmapped secure-area wrapper invoked: %s for this game region\n", name);
        std::abort();
    }
    ntr_swi(c, swi, address);
}
extern "C" void kq9e_svc_BitUnPack(NtrCpu* c) { call_swi(c, 0x10, g_addresses->unmapped_svc_wrappers[0], "BitUnPack"); }
extern "C" void kq9e_svc_Div(NtrCpu* c) { call_swi(c, 0x09, g_addresses->unmapped_svc_wrappers[1], "Div"); }
extern "C" void kq9e_svc_WaitByLoop(NtrCpu* c) { ntr_swi(c, 0x03, g_addresses->svc_wait); }
extern "C" void kq9e_svc_RLUnCompReadByCallbackWrite16bit(NtrCpu* c) { call_swi(c, 0x15, g_addresses->unmapped_svc_wrappers[2], "RLUnCompReadByCallbackWrite16bit"); }
extern "C" void kq9e_svc_CpuSet(NtrCpu* c) { call_swi(c, 0x0b, g_addresses->unmapped_svc_wrappers[3], "CpuSet"); }
extern "C" void kq9e_svc_CpuFastSet(NtrCpu* c) { call_swi(c, 0x0c, g_addresses->unmapped_svc_wrappers[4], "CpuFastSet"); }
extern "C" void kq9e_svc_HuffUnCompReadByCallback(NtrCpu* c) { call_swi(c, 0x13, g_addresses->unmapped_svc_wrappers[5], "HuffUnCompReadByCallback"); }
extern "C" void kq9e_svc_RLUnCompReadNormalWrite8bit(NtrCpu* c) { call_swi(c, 0x14, g_addresses->unmapped_svc_wrappers[6], "RLUnCompReadNormalWrite8bit"); }
extern "C" void kq9e_svc_LZ77UnCompReadByCallbackWrite16bit(NtrCpu* c) { call_swi(c, 0x12, g_addresses->unmapped_svc_wrappers[7], "LZ77UnCompReadByCallbackWrite16bit"); }
extern "C" void kq9e_svc_SoftReset(NtrCpu* c) { call_swi(c, 0x00, g_addresses->unmapped_svc_wrappers[8], "SoftReset"); }
extern "C" void kq9e_svc_GetCRC16(NtrCpu* c) { ntr_swi(c, 0x0e, g_addresses->svc_crc); }
extern "C" void kq9e_svc_Mod(NtrCpu* c) { call_swi(c, 0x09, g_addresses->unmapped_svc_wrappers[9], "Mod"); c->r[0] = c->r[1]; }
extern "C" void kq9e_svc_IntrWait(NtrCpu* c) { call_swi(c, 0x04, g_addresses->unmapped_svc_wrappers[10], "IntrWait"); }
extern "C" void kq9e_svc_IsDebugger(NtrCpu* c) { call_swi(c, 0x0f, g_addresses->unmapped_svc_wrappers[11], "IsDebugger"); }
extern "C" void kq9e_svc_Halt(NtrCpu* c) { call_swi(c, 0x06, g_addresses->unmapped_svc_wrappers[12], "Halt"); }
extern "C" void kq9e_svc_VBlankIntrWait(NtrCpu* c) { c->r[2] = 0; call_swi(c, 0x05, g_addresses->unmapped_svc_wrappers[13], "VBlankIntrWait"); }
extern "C" void kq9e_svc_Sqrt(NtrCpu* c) { call_swi(c, 0x0d, g_addresses->unmapped_svc_wrappers[14], "Sqrt"); }
extern "C" void kq9e_svc_LZ77UnCompReadNormalWrite8bit(NtrCpu* c) { call_swi(c, 0x11, g_addresses->unmapped_svc_wrappers[15], "LZ77UnCompReadNormalWrite8bit"); }

namespace kq9e {

void set_game_code(const char* game_code) {
    if (game_code) g_addresses = &game_addresses_for_code(game_code);
}

const GameAddresses& game_addresses() { return *g_addresses; }

void* find_hook(const char* name) {
    kq9e::net::init_from_env();  // online play's frame clock; KQ9E_NET joins a room for testing
    struct Hook {
        const char* name;
        void* fn;
    };
    static const Hook hooks[] = {
        {"kq9e_os_irq_handler", reinterpret_cast<void*>(&kq9e_os_irq_handler)},
        {"kq9e_wm_step_datasharing", reinterpret_cast<void*>(&kq9e_wm_step_datasharing)},
        {"kq9e_link_inputs_ready", reinterpret_cast<void*>(&kq9e_link_inputs_ready)},
        {"kq9e_link_take_inputs", reinterpret_cast<void*>(&kq9e_link_take_inputs)},
        {"kq9e_pxi_send_word", reinterpret_cast<void*>(&kq9e_pxi_send_word)},
        {"kq9e_wm_start_datasharing", reinterpret_cast<void*>(&kq9e_wm_start_datasharing)},
        {"kq9e_wm_end_datasharing", reinterpret_cast<void*>(&kq9e_wm_end_datasharing)},
        {"kq9e_wm_receive", reinterpret_cast<void*>(&kq9e_wm_receive)},
        {"ntr_nitro_save_context", reinterpret_cast<void*>(&ntr_nitro_save_context)},
        {"ntr_arm7_save_context", reinterpret_cast<void*>(&ntr_arm7_save_context)},
        {"ntr_arm7_load_context", reinterpret_cast<void*>(&ntr_arm7_load_context)},
        {"ntr_arm7_init_context", reinterpret_cast<void*>(&ntr_arm7_init_context)},
        {"kq9e_arm7_irq_handler", reinterpret_cast<void*>(&kq9e_arm7_irq_handler)},
        {"ntr_nitro_load_context", reinterpret_cast<void*>(&ntr_nitro_load_context)},
        {"ntr_nitro_init_context", reinterpret_cast<void*>(&ntr_nitro_init_context)},
        {"kq9e_svc_BitUnPack", reinterpret_cast<void*>(&kq9e_svc_BitUnPack)},
        {"kq9e_svc_Div", reinterpret_cast<void*>(&kq9e_svc_Div)},
        {"kq9e_svc_WaitByLoop", reinterpret_cast<void*>(&kq9e_svc_WaitByLoop)},
        {"kq9e_svc_RLUnCompReadByCallbackWrite16bit", reinterpret_cast<void*>(&kq9e_svc_RLUnCompReadByCallbackWrite16bit)},
        {"kq9e_svc_CpuSet", reinterpret_cast<void*>(&kq9e_svc_CpuSet)},
        {"kq9e_svc_CpuFastSet", reinterpret_cast<void*>(&kq9e_svc_CpuFastSet)},
        {"kq9e_svc_HuffUnCompReadByCallback", reinterpret_cast<void*>(&kq9e_svc_HuffUnCompReadByCallback)},
        {"kq9e_svc_RLUnCompReadNormalWrite8bit", reinterpret_cast<void*>(&kq9e_svc_RLUnCompReadNormalWrite8bit)},
        {"kq9e_svc_LZ77UnCompReadByCallbackWrite16bit", reinterpret_cast<void*>(&kq9e_svc_LZ77UnCompReadByCallbackWrite16bit)},
        {"kq9e_svc_SoftReset", reinterpret_cast<void*>(&kq9e_svc_SoftReset)},
        {"kq9e_svc_GetCRC16", reinterpret_cast<void*>(&kq9e_svc_GetCRC16)},
        {"kq9e_svc_Mod", reinterpret_cast<void*>(&kq9e_svc_Mod)},
        {"kq9e_svc_IntrWait", reinterpret_cast<void*>(&kq9e_svc_IntrWait)},
        {"kq9e_svc_IsDebugger", reinterpret_cast<void*>(&kq9e_svc_IsDebugger)},
        {"kq9e_svc_Halt", reinterpret_cast<void*>(&kq9e_svc_Halt)},
        {"kq9e_svc_VBlankIntrWait", reinterpret_cast<void*>(&kq9e_svc_VBlankIntrWait)},
        {"kq9e_svc_Sqrt", reinterpret_cast<void*>(&kq9e_svc_Sqrt)},
        {"kq9e_svc_LZ77UnCompReadNormalWrite8bit", reinterpret_cast<void*>(&kq9e_svc_LZ77UnCompReadNormalWrite8bit)},
    };
    for (const Hook& h : hooks)
        if (!std::strcmp(h.name, name)) return h.fn;
    return nullptr;
}

}  // namespace kq9e
