// Core of the runtime: guest memory, the system scheduler, IRQ delivery, CPU modes and guest threads.
//
// Execution model: the recompiled ARM9 code is the master. It counts ARM9 cycles in NtrCpu::cycles (the same
// time base as melonDS's ARM9Timestamp) and calls ntr_poll() once that passes the next scheduled event. poll()
// then lets melonDS catch up: timers, the 3D engine, the ARM7 interpreter and every scheduled event up to now.
// IRQs are delivered by emulating the BIOS IRQ entry at a high level on top of the recompiled game handler.
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <set>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <mutex>

#include "Args.h"
#include "DSi_NAND.h"
#include "dsi_swi.hpp"
#include "dsiware_boot.hpp"
#include "vnand.hpp"
#include "GPU.h"
#include "GPU_OpenGL.h"
#include "GPU_Soft.h"
#include "NDSCart.h"
#include "native2d.hpp"
#include "ntr/log_redaction.hpp"
#include "arm7core.hpp"
#include "Wifi.h"
#include "SPI.h"
#include "SPU.h"
#include "gx_hook.hpp"
#include "local_wireless.hpp"
#include "ntr/nitro.h"
#include "ntr/hash.hpp"
#include "ntr/rom.hpp"
#include "runtime_internal.hpp"
#include "RTC.h"

#include <type_traits>
#include "Savestate.h"

namespace ntr {

using melonDS::CPUExecuteMode;

namespace {
// Handler for NtrMainRAMWriteHook: marks the written page dirty and restores the fast-path
// bit that the bus hook cleared. Used by incremental main-RAM save (NTR_ABI_VERSION 2).
static RuntimeImpl* g_runtime_instance = nullptr;
void mainram_write_hook(u32 addr, u32 /*len*/) {
    if (g_runtime_instance) {
        g_runtime_instance->mainram_mark_dirty(addr);
        g_runtime_instance->mainram_restore_fast_path(addr);
        if (g_runtime_instance->arm7_) {
            g_runtime_instance->arm7_->mainram_mark_dirty(addr);
            g_runtime_instance->arm7_->mainram_restore_fast_path(addr);
        }
    }
}

void bus_census_access(void* ctx, u32 cpu, u32 width, bool write, u32 address, u32 origin, const char* caller) {
    static_cast<BusCensus*>(ctx)->record_access(cpu == 9 ? BusCpu::Arm9 : BusCpu::Arm7, uint8_t(width),
                                                 write ? BusDirection::Write : BusDirection::Read, address,
                                                 static_cast<BusOrigin>(origin), caller ? caller : "");
}

void bus_census_base_forward(void* ctx) { static_cast<BusCensus*>(ctx)->record_base_forward(); }
void bus_census_map_write(void* ctx, u32 /*cpu*/, u8 old_val, u8 new_val) { static_cast<BusCensus*>(ctx)->record_map_write(0, old_val, new_val); }
void bus_census_mbk_write(void* ctx, u32 /*cpu*/, u8 index, u8 old_val, u8 new_val) { static_cast<BusCensus*>(ctx)->record_mbk_write(0, index, old_val, new_val); }
void bus_census_tcm_write(void* ctx, u32 /*cpu*/, u32 kind, u32 old_base, u32 new_base, u32 old_size, u32 new_size) { static_cast<BusCensus*>(ctx)->record_tcm_write(0, kind, old_base, new_base, old_size, new_size); }
void bus_census_sd_cmd(void* ctx, u32 host, u32 port, u32 cmd, u32 cmd_type, u32 param, bool has_dev) {
    static_cast<BusCensus*>(ctx)->record_sd_cmd(host, port, cmd, cmd_type, param, has_dev);
}
void bus_census_sd_data(void* ctx, u32 host, bool write, u32 bytes) {
    static_cast<BusCensus*>(ctx)->record_sd_data(host, write, bytes);
}
void bus_census_sd_irq(void* ctx, u32 host, u32 irq, bool raised_irq2) {
    static_cast<BusCensus*>(ctx)->record_sd_irq(host, irq, raised_irq2);
}
void bus_census_aes_start(void* ctx, u32 mode, u32 key_slot, u32 rem_blocks, u32 rem_extra, u32 in_dma_size, u32 out_dma_size, bool irq_en) {
    static_cast<BusCensus*>(ctx)->record_aes_start(mode, key_slot, rem_blocks, rem_extra, in_dma_size, out_dma_size, irq_en);
}
void bus_census_aes_block(void* ctx, u32 kind) {
    static_cast<BusCensus*>(ctx)->record_aes_block(kind);
}
void bus_census_aes_fifo(void* ctx, bool write) {
    static_cast<BusCensus*>(ctx)->record_aes_fifo(write);
}
void bus_census_aes_done(void* ctx, u32 mode, bool irq_raised) {
    static_cast<BusCensus*>(ctx)->record_aes_done(mode, irq_raised);
}
void aes_shadow_reset_slots(void* ctx, const u8 kn[4][16], const u8 kx[4][16], const u8 ky[4][16], const u8 ck[16]) {
    static_cast<AesShadow*>(ctx)->reset_slots(kn, kx, ky, ck);
}
void aes_shadow_write_iv(void* ctx, u32 offset, u32 val, u32 mask) {
    static_cast<AesShadow*>(ctx)->write_iv(offset, val, mask);
}
void aes_shadow_write_blkcnt(void* ctx, u32 val) {
    static_cast<AesShadow*>(ctx)->write_blkcnt(val);
}
void aes_shadow_write_key_normal(void* ctx, u32 slot, u32 offset, u32 val, u32 mask) {
    static_cast<AesShadow*>(ctx)->write_key_normal(slot, offset, val, mask);
}
void aes_shadow_write_key_x(void* ctx, u32 slot, u32 offset, u32 val, u32 mask) {
    static_cast<AesShadow*>(ctx)->write_key_x(slot, offset, val, mask);
}
void aes_shadow_write_key_y(void* ctx, u32 slot, u32 offset, u32 val, u32 mask) {
    static_cast<AesShadow*>(ctx)->write_key_y(slot, offset, val, mask);
}
void aes_shadow_write_cnt(void* ctx, u32 val) {
    static_cast<AesShadow*>(ctx)->write_cnt(val);
}
void aes_shadow_write_input_fifo(void* ctx, u32 val) {
    static_cast<AesShadow*>(ctx)->write_input_fifo(val);
}
void aes_shadow_ctr_out_block(void* ctx, const u32 words[4]) {
    static_cast<AesShadow*>(ctx)->melonds_ctr_out_block(words);
}
void aes_shadow_read_output_fifo(void* ctx, u32 val) {
    static_cast<AesShadow*>(ctx)->read_output_fifo(val);
}
void aes_shadow_op_done(void* ctx, u32 mode, u32 rem_blocks, u32 rem_extra) {
    static_cast<AesShadow*>(ctx)->op_done(mode, rem_blocks, rem_extra);
}

void interpreter_census_execute(void* ctx, u32 cpu, u32 entry_pc, u64 instructions) {
    static_cast<InterpCensus*>(ctx)->record_execute(cpu == 9 ? BusCpu::Arm9 : BusCpu::Arm7, entry_pc, instructions);
}
} // namespace

// Where diagnostics go besides stderr. The GUI is a WIN32 subsystem binary with no console, so
// stderr is discarded there and these lines -- the mode lines, the fallbacks, the interpreter
// tripwire, the reason for a fatal error -- would otherwise exist nowhere a player could send them.
// Set once, at the top of RuntimeImpl's constructor, before anything can log or fail.
static Host* g_diag_host = nullptr;
static std::string g_diag_dir;   // where ntr-fatal.log goes; empty means the working directory
static std::mutex g_diag_mutex;  // melonDS makes threads, and the sink is a frontend's file

void set_diag_sink(Host* host, const std::string& dir) {
    std::lock_guard<std::mutex> lock(g_diag_mutex);
    g_diag_host = host;
    g_diag_dir = dir;
}

namespace {
// One formatted line to the frontend's sink, split on newlines so a multi-line message does not
// arrive as one run-on entry. Serialised: on_log reaches a file the frontend also writes to.
void diag_sink(const char* text) {
    std::lock_guard<std::mutex> lock(g_diag_mutex);
    if (!g_diag_host) return;
    const char* p = text;
    while (*p) {
        const char* nl = std::strchr(p, '\n');
        const size_t len = nl ? size_t(nl - p) : std::strlen(p);
        if (len) {
            std::string line(p, len);
            g_diag_host->on_log(line.c_str());
        }
        if (!nl) break;
        p = nl + 1;
    }
}
}  // namespace

void log(const char* fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    // vsnprintf truncates rather than overflowing; a truncated diagnostic is still worth having.
    const auto safe = redact_log_line(buf);
    std::fputs(safe.c_str(), stderr);
    if (n >= int(sizeof buf)) std::fputs(" [truncated]\n", stderr);
    std::fflush(stderr);
    diag_sink(safe.c_str());
}

[[noreturn]] void fatal(const char* fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    const auto safe = redact_log_line(msg);
    std::fprintf(stderr, "fatal: %s\n", safe.c_str());
    std::fflush(stderr);
    // The frontend's log file first: it is the one record a player can actually send.
    {
        std::string line = "fatal: ";
        line += safe;
        diag_sink(line.c_str());
    }
    // And on disk, beside that log file rather than in the working directory -- a shortcut or
    // Start-menu launch can leave the working directory somewhere unwritable, which used to mean
    // no crash record at all. Best-effort: a failure here must not replace the real reason.
    {
        std::time_t now = std::time(nullptr);
        std::tm* tm = std::localtime(&now);
        char ts[32] = "1970-01-01T00:00:00";
        if (tm) std::strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%S", tm);
        std::string path;
        {
            std::lock_guard<std::mutex> lock(g_diag_mutex);
            path = g_diag_dir;
        }
        if (!path.empty() && path.back() != '/' && path.back() != '\\') path += '/';
        path += "ntr-fatal.log";
        if (FILE* f = std::fopen(path.c_str(), "a")) {
            std::fprintf(f, "%s fatal: %s\n", ts, safe.c_str());
            std::fflush(f);
            std::fclose(f);
        }
    }
    std::abort();
}

static bool is_token(u32 pc) { return (pc & kFiberTokenMask) == kFiberTokenBase; }

static constexpr int kWrtraceMaxPages = 32;
struct WrtraceRange {
    uint32_t begin;
    uint32_t end;
};
static bool g_wrtrace_on = false;
static uint32_t g_wrtrace_pages[kWrtraceMaxPages] = {};
static int g_wrtrace_count = 0;
static WrtraceRange g_wrtrace_ranges[kWrtraceMaxPages] = {};
static int g_wrtrace_range_count = 0;
static uint64_t g_wrtrace_from = 0;
static uint64_t g_wrtrace_to = UINT64_MAX;
static uint64_t g_wrtrace_frame = 0;
static bool g_wrtrace_exact = false;
static bool g_wrtrace_changes = false;

static void add_wrtrace_page(uint32_t page) {
    if (g_wrtrace_count >= kWrtraceMaxPages) return;
    for (int i = 0; i < g_wrtrace_count; ++i) {
        if (g_wrtrace_pages[i] == page) return;
    }
    g_wrtrace_pages[g_wrtrace_count++] = page;
}

static void add_wrtrace_range(uint32_t begin, uint32_t end) {
    if (g_wrtrace_range_count >= kWrtraceMaxPages || begin > end) return;
    g_wrtrace_ranges[g_wrtrace_range_count++] = {begin, end};
}

static void init_wrtrace() {
    static bool inited = false;
    if (inited) return;
    inited = true;
    if (const char* from = std::getenv("KQ9E_NET_WRTRACE_FROM"); from && *from) {
        g_wrtrace_from = std::strtoull(from, nullptr, 10);
    }
    if (const char* to = std::getenv("KQ9E_NET_WRTRACE_TO"); to && *to) {
        g_wrtrace_to = std::strtoull(to, nullptr, 10);
    }
    if (const char* ex = std::getenv("KQ9E_NET_WRTRACE_EXACT"); ex && *ex && *ex != '0') {
        g_wrtrace_exact = true;
    }
    if (const char* ch = std::getenv("KQ9E_NET_WRTRACE_CHANGES"); ch && *ch && *ch != '0') {
        g_wrtrace_changes = true;
    }
    const char* env = std::getenv("KQ9E_NET_WRTRACE");
    if (!env || !*env) return;
    const char* p = env;
    while (*p && g_wrtrace_count < kWrtraceMaxPages) {
        while (*p == ',' || *p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        char* end = nullptr;
        const unsigned long addr = std::strtoul(p, &end, 16);
        if (end == p) break;
        uint32_t end_addr = uint32_t(addr);
        const uint32_t start_page = uint32_t(addr) >> 12;
        uint32_t end_page = start_page;
        const char* q = end;
        while (*q == ' ' || *q == '\t') ++q;
        if (*q == '-') {
            ++q;
            while (*q == ' ' || *q == '\t') ++q;
            char* end2 = nullptr;
            const unsigned long addr2 = std::strtoul(q, &end2, 16);
            if (end2 == q) break;
            end_addr = uint32_t(addr2);
            end_page = end_addr >> 12;
            p = end2;
        } else {
            p = end;
        }
        if (start_page <= end_page) {
            add_wrtrace_range(uint32_t(addr), end_addr);
            for (uint32_t page = start_page; g_wrtrace_count < kWrtraceMaxPages; ++page) {
                add_wrtrace_page(page);
                if (page == end_page) break;
            }
        }
        while (*p && *p != ',') ++p;
        if (*p == ',') ++p;
    }
    g_wrtrace_on = g_wrtrace_count > 0;
}

namespace {
// Function entries recorded by generated code built with NTR_TRACE_ENTRY (fiber, address, lr, sp).
struct EntryRecord { u32 fiber, addr, lr, sp; };
EntryRecord g_entries[64];
u32 g_entry_pos = 0;
}  // namespace

static inline void maybe_wrtrace(const NtrCpu* c, uint32_t a, uint32_t v, uint32_t size) {
    if (!g_wrtrace_on) return;
    if (g_wrtrace_frame < g_wrtrace_from || g_wrtrace_frame > g_wrtrace_to) return;
    const uint32_t page = a >> 12;
    bool page_hit = false;
    for (int i = 0; i < g_wrtrace_count; ++i) {
        if (g_wrtrace_pages[i] == page) {
            page_hit = true;
            break;
        }
    }
    if (!page_hit) return;
    if (g_wrtrace_exact) {
        const uint64_t a_end = uint64_t(a) + size - 1u;
        bool range_hit = false;
        for (int i = 0; i < g_wrtrace_range_count; ++i) {
            if (a_end >= g_wrtrace_ranges[i].begin && a <= g_wrtrace_ranges[i].end) {
                range_hit = true;
                break;
            }
        }
        if (!range_hit) return;
    }
    if (g_wrtrace_changes && c) {
        const uint8_t* rp = c->read_pages[page];
        if (rp && (a & 0xFFFu) + size <= 0x1000u) {
            uint32_t old_v = 0;
            std::memcpy(&old_v, rp + (a & 0xFFFu), size);
            const uint32_t mask = size == 4 ? 0xFFFFFFFFu : ((1u << (size * 8u)) - 1u);
            if (old_v == (v & mask)) return;
        }
    }
    const uint32_t fn = g_entry_pos ? g_entries[(g_entry_pos - 1) % 64].addr : 0u;
    const uint32_t lr = c ? c->r[14] : 0u;
    const uint32_t r0 = c ? c->r[0] : 0u;
    const uint32_t r1 = c ? c->r[1] : 0u;
    const uint32_t r2 = c ? c->r[2] : 0u;
    const uint32_t r3 = c ? c->r[3] : 0u;
    const uint32_t lrd = c ? c->lr_depth : 0u;
    char chain[8 * 9 + 2];
    if (c && c->lr_ring && lrd > 0u) {
        const uint32_t count = lrd < 8u ? lrd : 8u;
        size_t pos = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t ring_lr = c->lr_ring[(lrd - count + i) & (NTR_LR_RING - 1)];
            pos += size_t(std::snprintf(chain + pos, sizeof(chain) - pos, i ? ",%08x" : "%08x", ring_lr));
        }
    } else {
        std::snprintf(chain, sizeof(chain), "-");
    }
    std::fprintf(stderr,
                 "wrtrace frame=%llu fn=%08x lr=%08x addr=%08x val=%08x sz=%u r0=%08x r1=%08x r2=%08x r3=%08x lrd=%u chain=%s\n",
                 (unsigned long long)g_wrtrace_frame, fn, lr, a, v, size, r0, r1, r2, r3, lrd, chain);
    std::fflush(stderr);
}

// ---------------------------------------------------------------------------------------------------------------
// Setup

bool verify_module_identity(const GameCode& code, const std::string& expected_rom_sha1,
                            std::string* out_error) {
    if (expected_rom_sha1.empty()) return true;
    if (code.rom_sha1.empty()) {
        if (out_error)
            *out_error = "The compiled game module carries no ROM identity; please rebuild it from your ROM.";
        return false;
    }
    if (code.rom_sha1 != expected_rom_sha1) {
        if (out_error)
            *out_error = "The compiled game module does not match this ROM (module " + code.rom_sha1 +
                         (code.config_id.empty() ? "" : ", config " + code.config_id) + ", expected " +
                         expected_rom_sha1 + "). Please rebuild it from your ROM.";
        return false;
    }
    return true;
}

std::unique_ptr<Runtime> Runtime::create(std::vector<uint8_t> rom, const GameCode& code, Host& host,
                                         RuntimeOptions options) {
    std::string err;
    if (!verify_module_identity(code, options.expected_rom_sha1, &err))
        throw std::runtime_error(err);
    return std::make_unique<RuntimeImpl>(std::move(rom), code, host, std::move(options));
}

RuntimeImpl::RuntimeImpl(std::vector<uint8_t> rom, const GameCode& code, Host& h, RuntimeOptions opts)
    : host(h), options(std::move(opts)) {
    // Before anything can log or fail: from here on every diagnostic also reaches the frontend.
    set_diag_sink(&host, options.diag_dir);
    g_runtime_instance = this;
    g_wrtrace_frame = 0;
    build_function_index(code);
    if (options.trace_files) {
        const Rom r = Rom::from_bytes(rom);
        for (const NitroFile& f : r.files()) rom_spans_.push_back({f.offset, f.offset + f.size, f.path});
        for (const OverlayEntry& ov : r.overlays9()) {
            const auto bytes = r.fat_file(ov.file_id);
            const u32 off = u32(bytes.data() - r.bytes().data());
            rom_spans_.push_back({off, off + u32(bytes.size()), "overlay " + std::to_string(ov.id)});
        }
    }

    set_fast_cart(options.fast_cart);
    melonDS::NtrDSWifiTimer = options.ds_wifi_timer;  // (before the console is made: its reset starts the timer)
    melonDS::DSiArgs args;
    args.JIT = std::nullopt;
    // No console dumps: FreeBIOS's DS and DSi images. The DSi SWIs it lacks are handled in dsi_swi.cpp
    // (ARM9: swi.cpp; ARM7: the SWI hook installed below).
    args.ARM9iBIOS = std::make_unique<melonDS::DSiBIOSImage>(melonDS::FreeBIOSGetTwlArm9());
    args.ARM7iBIOS = std::make_unique<melonDS::DSiBIOSImage>(melonDS::FreeBIOSGetTwlArm7());
    args.OutputSampleRate = 48000.0;
    // Local wireless with other instances on this PC: each console needs a MAC address of its own (melonDS's scheme
    // for its instances; the first instance keeps the default).
    if (LocalWireless* w = LocalWireless::get(); w && w->slot() > 0) {
        auto& header = args.Firmware.GetHeader();
        const int n = w->slot();
        header.MacAddr[3] += n;
        header.MacAddr[4] += n * 0x44;
        header.MacAddr[5] += n * 0x10;
        header.MacAddr[0] &= 0xFC;
        header.UpdateChecksum();
        args.Firmware.UpdateChecksums();
    }
    {
        // Mirror the selected language in both firmware user records. A one-source-at-a-time boot test showed the
        // game follows TWLCFG0 at 0x02000406 (see docs/research/kq9e-eu-port.md); keep this firmware copy consistent.
        for (auto& user : args.Firmware.GetUserData()) {
            user.Settings = u16((user.Settings & ~7u) | (options.language & 7u));
            user.UpdateChecksum();
        }
        args.Firmware.UpdateChecksums();
    }
    if (!options.console_name.empty()) {
        // The nickname other players see (online and local wireless lobbies): both copies of the firmware's user data.
        char16_t nick[10] = {};
        unsigned n = 0;
        for (size_t i = 0; i < options.console_name.size() && n < 10;) {
            const unsigned char c = (unsigned char)options.console_name[i];
            const int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
            unsigned cp = len == 1 ? c : c & (0xFF >> (len + 1));
            for (int k = 1; k < len && i + k < options.console_name.size(); k++)
                cp = (cp << 6) | ((unsigned char)options.console_name[i + k] & 0x3F);
            nick[n++] = cp < 0x10000 ? char16_t(cp) : u'?';
            i += len;
        }
        for (auto& user : args.Firmware.GetUserData()) {
            std::memcpy(user.Nickname, nick, sizeof nick);
            user.NameLength = u16(n);
            user.UpdateChecksum();
        }
        args.Firmware.UpdateChecksums();
    }
    if (options.wifi_settings.size() == 0x300) {
        // The Wi-Fi Connection user ID and password of each connection, at 0xF0 (the rest is melonDS's access point,
        // set up below).
        auto& aps = args.Firmware.GetAccessPoints();
        for (size_t i = 0; i < aps.size(); i++) {
            std::memcpy(&aps[i].Bytes[0xF0], &options.wifi_settings[i * 256 + 0xF0], 14);
            aps[i].UpdateChecksum();
        }
        args.Firmware.UpdateChecksums();
    }
    if (options.online_dns != std::array<uint8_t, 4>{}) {
        auto& ap = args.Firmware.GetAccessPoints()[0];  // melonDS's access point, which the console connects through
        ap.PrimaryDns = ap.SecondaryDns = options.online_dns;
        ap.UpdateChecksum();
        args.Firmware.UpdateChecksums();
    }
    // DSiWare: the title lives on the console's NAND (its files and public.sav are read from there), so it gets a
    // virtual one built around the ROM (vnand.cpp); the save is public.sav instead of cartridge save memory.
    const bool dsiware = vnand::init(rom, options.save_data);
    if (dsiware) {
        const melonDS::DSi_NAND::DSiKey no_es_key{};  // only for installing titles (ES), which never happens here
        args.NANDImage.emplace(
            melonDS::Platform::OpenFile(vnand::kVirtualNandPath, melonDS::Platform::FileMode::ReadWrite), no_es_key);
        if (!*args.NANDImage) fatal("virtual NAND could not be opened");
    }
    nds = std::make_unique<RecompNDS>(std::move(args), this);
    melonDS::NtrMainRAMWriteHook = &mainram_write_hook;
    cpu.mainram_dirty = mainram_dirty.data();
    if (const char* path = std::getenv("NTR_BUS_CENSUS"); path) {
        if (!path[0]) fatal("NTR_BUS_CENSUS is set but the output path is empty");
        bus_census_path_ = path;
        bus_census_ = std::make_unique<BusCensus>();
        melonDS::NtrBusCensus.ctx = bus_census_.get();
        melonDS::NtrBusCensus.access = &bus_census_access;
        melonDS::NtrBusCensus.base_forward = &bus_census_base_forward;
        melonDS::NtrBusCensus.map_write = &bus_census_map_write;
        melonDS::NtrBusCensus.map_write_mbk = &bus_census_mbk_write;
        melonDS::NtrBusCensus.tcm_write = &bus_census_tcm_write;
        melonDS::NtrBusCensus.sd_cmd = &bus_census_sd_cmd;
        melonDS::NtrBusCensus.sd_data = &bus_census_sd_data;
        melonDS::NtrBusCensus.sd_irq = &bus_census_sd_irq;
        melonDS::NtrBusCensus.aes_start = &bus_census_aes_start;
        melonDS::NtrBusCensus.aes_block = &bus_census_aes_block;
        melonDS::NtrBusCensus.aes_fifo = &bus_census_aes_fifo;
        melonDS::NtrBusCensus.aes_done = &bus_census_aes_done;
        vnand::set_stats_enabled(true);
    }
    if (const char* path = std::getenv("NTR_INTERP_CENSUS"); path) {
        if (!path[0]) fatal("NTR_INTERP_CENSUS is set but the output path is empty");
        interp_census_path_ = path;
    }
    // Always installed so the exit summary can report ARM7 interpreted execution too.
    interp_census_ = std::make_unique<InterpCensus>();
    nds->InterpreterCensus.ctx = interp_census_.get();
    nds->InterpreterCensus.execute = &interpreter_census_execute;
    nds->ARM7.SWIHook = [](melonDS::ARM* arm, u32 num, void* ud) -> bool {
        auto* n = static_cast<RecompNDS*>(ud);
        if (static const bool trace = std::getenv("NTR_SWI7_LOG") != nullptr; trace)
            log("ARM7 SWI %02x at %08x r0 %08x r1 %08x r2 %08x r3 %08x lr %08x\n", num, arm->R[15], arm->R[0], arm->R[1],
                arm->R[2], arm->R[3], arm->R[14]);
        u32 r[4] = {arm->R[0], arm->R[1], arm->R[2], arm->R[3]};
        const bool handled = arm7_hle_swi(*n, num, r);
        if (handled) for (int i = 0; i < 4; i++) arm->R[i] = r[i];
        return handled;
    };
    nds->ARM7.SWIHookUserdata = nds.get();

    melonDS::NDSCart::NDSCartArgs cart_args;
    if (!options.save_data.empty() && !dsiware) {
        cart_args.SRAMLength = u32(options.save_data.size());
        cart_args.SRAM = std::make_unique<u8[]>(options.save_data.size());
        std::memcpy(cart_args.SRAM.get(), options.save_data.data(), options.save_data.size());
    }
    auto cart = melonDS::NDSCart::ParseROM(rom.data(), u32(rom.size()), this, std::move(cart_args));
    if (!cart) fatal("melonDS could not parse the ROM");
    nds->SetNDSCart(std::move(cart));
    {
        melonDS::NtrBusOriginScope boot(melonDS::NtrBusOrigin_Boot);
        nds->Reset();
        apply_cpu_speed(options.cpu_speed);
        nds->melonDS::NDS::SetupDirectBoot("game.nds");  // runs DSi::SetupDirectBoot() through the virtual
        if (dsiware) setup_dsiware_boot(*nds, rom, options.language);
    }
    // NTR_LEGACY: resolve once. 1 -> every subsystem behaves as NTR_<X>=melonds unless that
    // subsystem is explicitly set. Unknown value fails loudly.
    if (const char* leg = std::getenv("NTR_LEGACY"); leg && leg[0]) {
        const std::string l = leg;
        if (l == "1") legacy_mode_ = true;
        else if (l == "0") legacy_mode_ = false;
        else fatal("unknown NTR_LEGACY value: %s (expected 0 or 1)", leg);
    }

    if (nds->ConsoleType == 1)
        arm7_swi_hle_check_bios(nds->ARM7iBIOS.data(), nds->ARM7iBIOS.size());
    // Optional LCD shadow comparator (NTR_LCD=shadow) or cycle-stamped timing ledger (NTR_LCD_LEDGER=<file>).
    // Installed before Start() so frame 1's initial StartScanline(0) is captured. NTR_LCD=native is
    // the default; melonds and shadow stay selectable.
    if (const char* lm = std::getenv("NTR_LCD"); lm && lm[0]) {
        lcd_mode_ = lm;
        lcd_mode_explicit_ = true;
        if (lcd_mode_ != "melonds" && lcd_mode_ != "shadow" && lcd_mode_ != "native")
            fatal("unknown NTR_LCD mode: %s (expected melonds, shadow or native)", lm);
    } else {
        lcd_mode_ = legacy_mode_ ? "melonds" : "native";  // native is now the default
    }
    {
        const std::string& mode = lcd_mode_;
        if (mode == "shadow") {
            if (const char* st = std::getenv("NTR_STATE_TEST"); st && st[0])
                fatal("NTR_LCD=shadow cannot be used with NTR_STATE_TEST (shadow state is not rewound on replay)");
            if (const char* rb = std::getenv("KQ9E_NET_ROLLBACK"); rb && std::string(rb) != "0")
                fatal("NTR_LCD=shadow cannot be used with KQ9E_NET_ROLLBACK enabled (shadow state is not rewound on rollback)");
            lcd_shadow_ = std::make_unique<LcdShadow>();
            lcd_shadow_->seed(nds->GPU.DispStat[0], nds->GPU.DispStat[1], nds->GPU.VCount);
            melonDS::NtrLcd.ctx = lcd_shadow_.get();
            melonDS::NtrLcd.start_frame = &LcdShadow::on_start_frame;
            melonDS::NtrLcd.irq_raise = &LcdShadow::on_irq_raise;
            melonDS::NtrLcd.dma_check = &LcdShadow::on_dma_check;
            melonDS::NtrLcd.dma_stop = &LcdShadow::on_dma_stop;
            melonDS::NtrLcd.dispstat_write_raw = &LcdShadow::on_dispstat_write_raw;
            melonDS::NtrLcd.vcount_write = &LcdShadow::on_vcount_write;
            melonDS::NtrLcd.start_scanline = &LcdShadow::on_start_scanline;
            melonDS::NtrLcd.start_hblank = &LcdShadow::on_start_hblank;
            melonDS::NtrLcd.display_fifo = &LcdShadow::on_display_fifo;
            melonDS::NtrLcd.finish_frame = &LcdShadow::on_finish_frame;
            log("lcd shadow: enabled\n");
        }
        // NTR_LCD=native takes over the Event_LCD bodies, which needs ntr::Sched to exist first,
        // so it is installed below rather than here. The ledger is installed for every mode but
        // shadow, which claims the same observation tap.
    }
    if (lcd_mode_ != "shadow") if (const char* lp = std::getenv("NTR_LCD_LEDGER"); lp && lp[0]) {
        lcd_ledger_ = std::make_unique<LcdLedger>(lp);
        if (lcd_ledger_->is_open()) {
            melonDS::NtrLcd.ctx = lcd_ledger_.get();
            melonDS::NtrLcd.start_frame = &LcdLedger::on_start_frame;
            melonDS::NtrLcd.irq_raise = &LcdLedger::on_irq_raise;
            melonDS::NtrLcd.dma_start = &LcdLedger::on_dma_start;
            melonDS::NtrLcd.dispstat_write = &LcdLedger::on_dispstat_write;
            melonDS::NtrLcd.finish_frame = &LcdLedger::on_finish_frame;
            log("lcd ledger: recording to %s\n", lp);
        } else {
            lcd_ledger_.reset();
        }
    }
    // Optional cycle-stamped scheduler ledger (NTR_SCHED_LEDGER=<file>). Installed before Start().
    // Default: off, no tap.
    if (const char* sp = std::getenv("NTR_SCHED_LEDGER"); sp && sp[0]) {
        sched_ledger_ = std::make_unique<SchedLedger>(sp);
        if (sched_ledger_->is_open()) {
            melonDS::NtrSched.ctx = sched_ledger_.get();
            melonDS::NtrSched.schedule = &SchedLedger::on_schedule;
            melonDS::NtrSched.schedule_dropped = &SchedLedger::on_schedule_dropped;
            melonDS::NtrSched.cancel = &SchedLedger::on_cancel;
            melonDS::NtrSched.dispatch = &SchedLedger::on_dispatch;
            log("sched ledger: recording to %s\n", sp);
        } else {
            sched_ledger_.reset();
        }
    }
    // Timer authority: NTR_TIMERS=melonds | compare (or shadow) | native (default).
    {
        const char* tm_env = std::getenv("NTR_TIMERS");
        const char* tm = (tm_env && tm_env[0]) ? tm_env : (legacy_mode_ ? "melonds" : "native");
        const std::string mode = tm;
        if (mode == "melonds") {
            // default melonDS authority
        } else if (mode == "compare" || mode == "shadow") {
            if (const char* st = std::getenv("NTR_STATE_TEST"); st && st[0])
                fatal("NTR_TIMERS=%s cannot be used with NTR_STATE_TEST (shadow state is not rewound on replay)", tm);
            if (const char* rb = std::getenv("KQ9E_NET_ROLLBACK"); rb && std::string(rb) != "0")
                fatal("NTR_TIMERS=%s cannot be used with KQ9E_NET_ROLLBACK enabled (shadow state is not rewound on rollback)", tm);
            melonDS::NtrTimer.melonds_run_timer_calls = 0;
            melonDS::NtrTimer.native = false;
            timer_shadow_ = std::make_unique<TimerShadow>(&frames_);
            melonDS::NtrTimer.ctx = timer_shadow_.get();
            melonDS::NtrTimer.write_reload = &TimerShadow::on_write_reload;
            melonDS::NtrTimer.write_cnt = &TimerShadow::on_write_cnt;
            melonDS::NtrTimer.irq_raise = &TimerShadow::on_irq_raise;
            melonDS::NtrTimer.run_timers = &TimerShadow::on_run_timers;
            log("timer shadow: enabled (%s)\n", tm);
        } else if (mode == "native") {
            melonDS::NtrTimer.melonds_run_timer_calls = 0;
            timer_native_ = std::make_unique<TimerNative>(nds.get());
            timer_native_->sync_from_nds();
            melonDS::NtrTimer.ctx = timer_native_.get();
            melonDS::NtrTimer.native = true;
            melonDS::NtrTimer.native_write_reload = &TimerNative::on_write_reload;
            melonDS::NtrTimer.native_write_cnt = &TimerNative::on_write_cnt;
            melonDS::NtrTimer.native_get_counter = &TimerNative::on_get_counter;
            melonDS::NtrTimer.native_get_cnt = &TimerNative::on_get_cnt;
            melonDS::NtrTimer.native_run_timers = &TimerNative::on_run_timers;
            log("timer native: ntr::Timers owns both CPUs' timers\n");
        } else {
            fatal("unknown NTR_TIMERS mode: %s (expected melonds|compare|native)", tm);
        }
    }
    // IPC (PXI) authority: NTR_IPC=native (default) | melonds | shadow (comparator).
    // NTR_IPC defaults to native; melonds and the comparators stay selectable.
    {
        const char* im_env = std::getenv("NTR_IPC");
        const char* im = (im_env && im_env[0]) ? im_env : (legacy_mode_ ? "melonds" : "native");
        const std::string mode = im;
        melonDS::NtrIpc.melonds_read_calls = 0;
        melonDS::NtrIpc.melonds_write_calls = 0;
        melonDS::NtrIpc.native = false;
        if (mode == "melonds") {
            // melonDS keeps the IPC handlers; nothing to install.
        } else if (mode == "shadow") {
            if (const char* st = std::getenv("NTR_STATE_TEST"); st && st[0])
                fatal("NTR_IPC=shadow cannot be used with NTR_STATE_TEST (shadow state is not rewound on replay)");
            if (const char* rb = std::getenv("KQ9E_NET_ROLLBACK"); rb && std::string(rb) != "0")
                fatal("NTR_IPC=shadow cannot be used with KQ9E_NET_ROLLBACK enabled (shadow state is not rewound on rollback)");
            ipc_shadow_ = std::make_unique<IpcShadow>(&frames_);
            melonDS::NtrIpc.ctx = ipc_shadow_.get();
            melonDS::NtrIpc.irq_raise = &IpcShadow::on_irq_raise;
            melonDS::NtrIpc.sync_read = &IpcShadow::on_sync_read;
            melonDS::NtrIpc.sync_write = &IpcShadow::on_sync_write;
            melonDS::NtrIpc.fifo_cnt_read = &IpcShadow::on_fifo_cnt_read;
            melonDS::NtrIpc.fifo_cnt_write = &IpcShadow::on_fifo_cnt_write;
            melonDS::NtrIpc.fifo_send = &IpcShadow::on_fifo_send;
            melonDS::NtrIpc.fifo_recv = &IpcShadow::on_fifo_recv;
            log("ipc shadow: enabled\n");
        } else if (mode == "native") {
            // ntr::Ipc is the authority; melonDS's IPC handler bodies never run and its registers
            // become a one-way mirror written through after every access.
            ipc_native_ = std::make_unique<IpcNative>(nds.get());
            ipc_native_->sync_from_nds();  // adopt the post-Reset registers
            melonDS::NtrIpc.ctx = ipc_native_.get();
            melonDS::NtrIpc.native = true;
            melonDS::NtrIpc.own_read = &IpcNative::on_read;
            melonDS::NtrIpc.own_write = &IpcNative::on_write;
            melonDS::NtrIpc.own_reset = &IpcNative::on_reset;
            log("ipc mode: native (ntr::Ipc owns IPCSYNC, IPCFIFOCNT and both FIFOs)\n");
        } else {
            fatal("unknown NTR_IPC mode: %s (expected melonds|shadow|native)", im);
        }
    }
    // DMA authority: NTR_DMA=native (default, ntr::Dma owns decisions/IRQs) | melonds | shadow (or compare).
    // NTR_DMA defaults to native; melonds and the comparators stay selectable.
    {
        const char* dm_env = std::getenv("NTR_DMA");
        const char* dm = (dm_env && dm_env[0]) ? dm_env : (legacy_mode_ ? "melonds" : "native");
        const std::string mode = dm;
        if (mode == "melonds") {
            // default melonDS authority
        } else if (mode == "shadow" || mode == "compare") {
            if (const char* st = std::getenv("NTR_STATE_TEST"); st && st[0])
                fatal("NTR_DMA=%s cannot be used with NTR_STATE_TEST (shadow state is not rewound on replay)", dm);
            if (const char* rb = std::getenv("KQ9E_NET_ROLLBACK"); rb && std::string(rb) != "0")
                fatal("NTR_DMA=%s cannot be used with KQ9E_NET_ROLLBACK enabled (shadow state is not rewound on rollback)", dm);
            melonDS::NtrDma.melonds_start_calls = 0;
            melonDS::NtrDma.melonds_run_calls = 0;
            melonDS::NtrDma.native = false;
            dma_shadow_ = std::make_unique<DmaShadow>(&frames_);
            melonDS::NtrDma.ctx = dma_shadow_.get();
            melonDS::NtrDma.write_src = &DmaShadow::on_write_src;
            melonDS::NtrDma.write_dst = &DmaShadow::on_write_dst;
            melonDS::NtrDma.write_cnt = &DmaShadow::on_write_cnt;
            melonDS::NtrDma.start = &DmaShadow::on_start;
            melonDS::NtrDma.stop_if_needed = &DmaShadow::on_stop_if_needed;
            melonDS::NtrDma.stall_if_running = &DmaShadow::on_stall_if_running;
            melonDS::NtrDma.begin_run = &DmaShadow::on_begin_run;
            melonDS::NtrDma.unit_transfer = &DmaShadow::on_unit_transfer;
            melonDS::NtrDma.irq_raise = &DmaShadow::on_irq_raise;
            melonDS::NtrDma.end_run = &DmaShadow::on_end_run;
            log("dma shadow: enabled (%s)\n", dm);
        } else if (mode == "native") {
            melonDS::NtrDma.melonds_start_calls = 0;
            melonDS::NtrDma.melonds_run_calls = 0;
            dma_native_ = std::make_unique<DmaNative>(nds.get());
            dma_native_->sync_from_nds();
            melonDS::NtrDma.ctx = dma_native_.get();
            melonDS::NtrDma.native = true;
            melonDS::NtrDma.native_write_src = &DmaNative::on_write_src;
            melonDS::NtrDma.native_write_dst = &DmaNative::on_write_dst;
            melonDS::NtrDma.native_write_cnt = &DmaNative::on_write_cnt;
            melonDS::NtrDma.native_start = &DmaNative::on_start;
            melonDS::NtrDma.native_stop_if_needed = &DmaNative::on_stop_if_needed;
            melonDS::NtrDma.native_stall_if_running = &DmaNative::on_stall_if_running;
            melonDS::NtrDma.native_run = &DmaNative::on_run;
            log("dma native: ntr::Dma owns both CPUs' DMA channels\n");
        } else {
            fatal("unknown NTR_DMA mode: %s (expected melonds|shadow|compare|native)", dm);
        }
    }
    // SPI authority: NTR_SPI=native (default) | melonds | shadow (comparator).
    // Seeded AFTER nds->Reset() so ntr::Spi reads the edited firmware image the guest actually sees
    // (runtime MAC/language/nickname/wifi/DNS rewrites plus FirmwareMem::Reset's touch calibration & checksums).
    // NTR_SPI defaults to native; melonds and the comparators stay selectable.
    {
        const char* sp_env = std::getenv("NTR_SPI");
        const char* sp = (sp_env && sp_env[0]) ? sp_env : (legacy_mode_ ? "melonds" : "native");
        const std::string mode = sp;
        melonDS::NtrSpi.melonds_write_cnt_calls = 0;
        melonDS::NtrSpi.melonds_write_data_calls = 0;
        melonDS::NtrSpi.melonds_read_data_calls = 0;
        melonDS::NtrSpi.melonds_transfer_done_calls = 0;
        melonDS::NtrSpi.native = false;
        if (mode == "melonds") {
            // default melonDS authority
        } else if (mode == "shadow") {
            if (const char* st = std::getenv("NTR_STATE_TEST"); st && st[0])
                fatal("NTR_SPI=shadow cannot be used with NTR_STATE_TEST (shadow state is not rewound on replay)");
            if (const char* rb = std::getenv("KQ9E_NET_ROLLBACK"); rb && std::string(rb) != "0")
                fatal("NTR_SPI=shadow cannot be used with KQ9E_NET_ROLLBACK enabled (shadow state is not rewound on rollback)");
            const auto& fw = nds->SPI.GetFirmware();
            spi_shadow_ = std::make_unique<SpiShadow>(&frames_, nds->ConsoleType == 1, fw.Buffer(), fw.Length());
            melonDS::NtrSpi.ctx = spi_shadow_.get();
            melonDS::NtrSpi.read_cnt = &SpiShadow::on_read_cnt;
            melonDS::NtrSpi.write_cnt = &SpiShadow::on_write_cnt;
            melonDS::NtrSpi.read_data = &SpiShadow::on_read_data;
            melonDS::NtrSpi.write_data = &SpiShadow::on_write_data;
            melonDS::NtrSpi.transfer_done = &SpiShadow::on_transfer_done;
            log("spi shadow: enabled (is_dsi=%d fw_size=%u)\n", nds->ConsoleType == 1 ? 1 : 0, (unsigned)fw.Length());
        } else if (mode == "native") {
            // ntr::Spi is the authority; melonDS's SPIHost logic never runs (its proof counters
            // stay at zero) and its register fields become a one-way mirror written through after
            // every decision, so DoSavestate is unchanged.
            const auto& fw = nds->SPI.GetFirmware();
            spi_native_ = std::make_unique<SpiNative>(nds.get(), nds->ConsoleType == 1,
                                                      fw.Buffer(), fw.Length());
            spi_native_->sync_from_nds();  // adopt the devices' post-Reset state
            melonDS::NtrSpi.ctx = spi_native_.get();
            melonDS::NtrSpi.native = true;
            melonDS::NtrSpi.native_write_cnt = &SpiNative::on_write_cnt;
            melonDS::NtrSpi.native_write_data = &SpiNative::on_write_data;
            melonDS::NtrSpi.native_read_data = &SpiNative::on_read_data;
            melonDS::NtrSpi.native_transfer_done = &SpiNative::on_transfer_done;
            melonDS::NtrSpi.native_reset = &SpiNative::on_reset;
            log("spi mode: native (ntr::Spi owns SPICNT, device selection and completion; "
                "is_dsi=%d fw_size=%u)\n", nds->ConsoleType == 1 ? 1 : 0, (unsigned)fw.Length());
        } else {
            fatal("unknown NTR_SPI mode: %s (expected melonds|shadow|native)", sp);
        }
    }

    // AES shadow comparator: NTR_AES=shadow | native (unimplemented). Default: unset (inert).
    if (const char* aes_env = std::getenv("NTR_AES"); aes_env && aes_env[0]) {
        const std::string mode = aes_env;
        if (mode == "shadow" || mode == "compare") {
            if (const char* st = std::getenv("NTR_STATE_TEST"); st && st[0])
                fatal("NTR_AES=%s cannot be used with NTR_STATE_TEST (shadow state is not rewound on replay)", aes_env);
            if (const char* rb = std::getenv("KQ9E_NET_ROLLBACK"); rb && std::string(rb) != "0")
                fatal("NTR_AES=%s cannot be used with KQ9E_NET_ROLLBACK enabled (shadow state is not rewound on rollback)", aes_env);
            aes_shadow_ = std::make_unique<AesShadow>(&frames_);
            melonDS::NtrAes.ctx = aes_shadow_.get();
            melonDS::NtrAes.reset_slots = &aes_shadow_reset_slots;
            melonDS::NtrAes.write_iv = &aes_shadow_write_iv;
            melonDS::NtrAes.write_blkcnt = &aes_shadow_write_blkcnt;
            melonDS::NtrAes.write_key_normal = &aes_shadow_write_key_normal;
            melonDS::NtrAes.write_key_x = &aes_shadow_write_key_x;
            melonDS::NtrAes.write_key_y = &aes_shadow_write_key_y;
            melonDS::NtrAes.write_cnt = &aes_shadow_write_cnt;
            melonDS::NtrAes.write_input_fifo = &aes_shadow_write_input_fifo;
            melonDS::NtrAes.ctr_out_block = &aes_shadow_ctr_out_block;
            melonDS::NtrAes.read_output_fifo = &aes_shadow_read_output_fifo;
            melonDS::NtrAes.op_done = &aes_shadow_op_done;
            static_cast<melonDS::DSi*>(nds.get())->AES.SyncShadow();
            log("aes mode: %s (ntr::Aes CTR shadow comparator active)\n", aes_env);
        } else if (mode == "native") {
            fatal("NTR_AES=native is not implemented yet");
        } else {
            fatal("unknown NTR_AES mode: %s (expected shadow|native)", aes_env);
        }
    }

    // RTC authority: NTR_RTC=native (default, ntr::Rtc owns decisions and writes through to melonDS's RTC) | melonds | compare/shadow.
    // NTR_RTC defaults to native; melonds and the comparators stay selectable.
    {
        const char* rm_env = std::getenv("NTR_RTC");
        const char* rm = (rm_env && rm_env[0]) ? rm_env : (legacy_mode_ ? "melonds" : "native");
        const std::string mode = rm;
        if (mode == "melonds") {
            // default melonDS authority
        } else if (mode == "compare" || mode == "shadow") {
            if (const char* st = std::getenv("NTR_STATE_TEST"); st && st[0])
                fatal("NTR_RTC=%s cannot be used with NTR_STATE_TEST (shadow state is not rewound on replay)", rm);
            if (const char* rb = std::getenv("KQ9E_NET_ROLLBACK"); rb && std::string(rb) != "0")
                fatal("NTR_RTC=%s cannot be used with KQ9E_NET_ROLLBACK enabled (shadow state is not rewound on rollback)", rm);
            melonDS::NtrRtc.melonds_write_calls = 0;
            melonDS::NtrRtc.melonds_clock_timer_calls = 0;
            melonDS::NtrRtc.native = false;
            rtc_shadow_ = std::make_unique<RtcShadow>(&frames_);
            {
                const auto& r = nds->RTC;
                melonDS::RTC::StateData st;
                r.GetState(st);
                rtc_shadow_->seed_from_ref(r.GetIO(), r.GetInput(), r.GetInputBit(), r.GetInputPos(),
                                           r.GetOutput(), r.GetOutputBit(), r.GetOutputPos(),
                                           r.GetCurCmd(), &st, (uint32_t)sizeof(st),
                                           r.GetTimerError(), r.GetClockCount());
            }
            melonDS::NtrRtc.ctx = rtc_shadow_.get();
            melonDS::NtrRtc.write = &RtcShadow::on_write;
            melonDS::NtrRtc.clock_timer = &RtcShadow::on_clock_timer;
            melonDS::NtrRtc.irq_raise = &RtcShadow::on_irq_raise;
            log("rtc shadow: enabled (%s)\n", rm);
        } else if (mode == "native") {
            melonDS::NtrRtc.melonds_write_calls = 0;
            melonDS::NtrRtc.melonds_clock_timer_calls = 0;
            rtc_native_ = std::make_unique<RtcNative>(nds.get());
            rtc_native_->sync_from_nds();
            melonDS::NtrRtc.ctx = rtc_native_.get();
            melonDS::NtrRtc.native = true;
            melonDS::NtrRtc.native_write = &RtcNative::on_write;
            melonDS::NtrRtc.native_clock_timer = &RtcNative::on_clock_timer;
            melonDS::NtrRtc.native_reset = &RtcNative::on_reset;
            log("rtc native: ntr::Rtc owns RTC (writes through to melonDS storage)\n");
        } else {
            fatal("unknown NTR_RTC mode: %s (expected melonds|compare|shadow|native)", rm);
        }
    }
    // Who owns event scheduling: NTR_SCHED=melonds | compare | native (default).
    // Installed after nds->Reset() and the direct-boot setup, so both modes start from the state
    // melonDS already has (the bodies its subsystems registered, and the SPU and RTC events its
    // reset armed), and before Start() so nothing is scheduled behind our back.
    if (const char* sm = std::getenv("NTR_SCHED"); sm && sm[0]) {
        const std::string m = sm;
        if (m == "melonds" || m == "compare" || m == "native") sched_mode_ = m;
        else fatal("unknown NTR_SCHED mode: %s (expected melonds, compare or native)", sm);
    } else {
        sched_mode_ = legacy_mode_ ? "melonds" : "native";  // native is now the default
    }
    if (sched_mode_ == "native") {
        sched_owner_ = std::make_unique<SchedOwner>(nds->SchedList, nds->sched_mask());
        log("sched mode: native (ntr::Sched owns the list, the deadlines, the target and dispatch)\n");
    } else if (sched_mode_ == "compare") {
        if (const char* st = std::getenv("NTR_STATE_TEST"); st && st[0])
            fatal("NTR_SCHED=compare cannot be used with NTR_STATE_TEST (shadow state is not rewound on replay)");
        if (const char* rb = std::getenv("KQ9E_NET_ROLLBACK"); rb && std::string(rb) != "0")
            fatal("NTR_SCHED=compare cannot be used with KQ9E_NET_ROLLBACK enabled (shadow state is not rewound on rollback)");
        sched_shadow_ = std::make_unique<SchedShadow>();
        sched_shadow_->seed(nds->SchedList, *nds->sched_mask());
        log("sched mode: compare (melonDS authoritative, ntr::Sched shadowing)\n");
    }
    // Native memory views (bus Stage B): NTR_MEMMAP=compare derives both CPUs' page maps from the
    // raw mapping registers and checks every page against melonDS's live mapping. Default off, and
    // nothing consumes the map yet -- this slice only proves it, so no mode changes behaviour.
    if (const char* mm = std::getenv("NTR_MEMMAP"); mm && mm[0]) {
        const std::string mode = mm;
        if (mode == "off") {
            // explicit default
        } else if (mode == "compare" || mode == "shadow") {
            mem_map_shadow_ = std::make_unique<MemMapShadow>(nds.get(), &frames_);
            melonDS::NtrMemMap.ctx = mem_map_shadow_.get();
            melonDS::NtrMemMap.changed = &MemMapShadow::on_changed;
            // Build once from the state boot already left behind; the taps carry it from here.
            mem_map_shadow_->poll();
            log("memmap mode: compare (ntr::MemMap derives both CPU maps; melonDS stays authoritative)\n");
        } else {
            fatal("unknown NTR_MEMMAP mode: %s (expected off|compare)", mm);
        }
    }
    // NTR_LCD=native: ntr::LcdState owns the LCD registers and ntr::LcdNative executes its
    // decisions. Installed after the scheduler owner, because the Event_LCD bodies are substituted
    // in ntr::Sched's mirrored table, and before Start(), so frame 1's StartScanline(0) is ours.
    // The native LCD body needs ntr::Sched, because the Event_LCD bodies are substituted in its
    // mirrored table. Asking for it explicitly against another scheduler is a contradiction and
    // stays fatal; getting it by default is not, because pinning NTR_SCHED=melonds is how the
    // scheduler gets bisected, and that must not be made to fail by a change to the LCD default.
    if (lcd_mode_ == "native" && sched_mode_ != "native") {
        if (lcd_mode_explicit_)
            fatal("NTR_LCD=native requires NTR_SCHED=native. It substitutes the Event_LCD bodies in "
                  "ntr::Sched's function table, which melonDS's scheduler does not read, so with "
                  "NTR_SCHED=melonds or =compare melonDS's own LCD body would run and NTR_LCD=native "
                  "would be silently ignored. Either drop NTR_SCHED, or use NTR_LCD=shadow to compare "
                  "the LCD decisions without taking over the bodies.");
        log("lcd mode: melonds (the native default needs NTR_SCHED=native, and NTR_SCHED=%s was "
            "asked for; set NTR_LCD=native to make this a hard error instead)\n",
            sched_mode_.c_str());
        lcd_mode_ = "melonds";
    }
    if (lcd_mode_ == "native") {
        lcd_native_ = std::make_unique<LcdNative>(*nds, nds->GPU, sched_owner_->sched());
        // The seed() replacement: our power-on reset plus the DSi init flag must already equal what
        // melonDS arrived at, checked while melonDS still owns the registers. A mismatch means the
        // boot path produced registers our model does not predict -- a different BIOS or firmware
        // image, say. Asked for explicitly that is a contradiction and stays fatal; arrived at by
        // default it must not be, because native is the default and a player with a different boot
        // image would otherwise get an abort at launch instead of a game.
        if (!lcd_native_->boot_state_matches()) {
            char detail[256];
            lcd_native_->describe_boot_mismatch(detail, sizeof detail);
            if (lcd_mode_explicit_)
                fatal("lcd native: the boot model does not reproduce melonDS's post-boot LCD registers "
                      "(%s)", detail);
            log("lcd mode: melonds (the native default could not reproduce melonDS's post-boot LCD "
                "registers: %s; set NTR_LCD=native to make this a hard error instead)\n", detail);
            lcd_native_.reset();  // nothing is attached or registered yet
            lcd_mode_ = "melonds";
        }
    }
    if (lcd_mode_ == "native") {
        lcd_native_->attach();
        log("lcd mode: native (ntr::LcdState owns DISPSTAT, VCOUNT and VMATCH; melonDS renders)\n");
    }
    nds->Start();
    if (bus_census_) bus_census_->set_phase(BusPhase::Running);
    // Something re-registered Event_LCD between attach() and Start(), so melonDS's own LCD body is
    // in the table while our tap still intercepts the register writes -- a hybrid that is wrong
    // either way. Explicit stays fatal; defaulted hands the whole LCD back to melonDS.
    if (lcd_native_ && !lcd_native_->bodies_installed()) {
        if (lcd_mode_explicit_)
            fatal("lcd native: Event_LCD was re-registered over our bodies before Start()");
        log("lcd mode: melonds (Event_LCD was re-registered over the native bodies before Start(); "
            "set NTR_LCD=native to make this a hard error instead)\n");
        // Only drop the table entry if it is still ours: a re-registration replaced all three at
        // once, and unregistering someone else's bodies would break the LCD outright.
        if (sched_owner_ && sched_owner_->sched().body_ctx(melonDS::Event_LCD) == lcd_native_.get())
            sched_owner_->sched().unregister_funcs(melonDS::Event_LCD);
        lcd_native_->detach();
        lcd_native_.reset();
        lcd_mode_ = "melonds";
    }
    if (legacy_mode_ && !(std::getenv("NTR_RENDERER") && std::getenv("NTR_RENDERER")[0]))
        options.video.renderer = Renderer::Software;  // legacy: melonDS renderer
    apply_video(options.video);
    if ((options.gx_probe || options.gx_check || options.gx_dump_at_frame) && !gx_) gx_ = std::make_unique<gx::Streams>(nds->GPU.GPU3D);
    if (gx_) {
        gx_->probe = options.gx_probe;
        gx_->check = options.gx_check;
        gx_->dump_at_vblank = options.gx_dump_at_frame;
        gx_->interpolate = video_.interpolate && !video_.display_rate && !options.gx_check;
        gx_->display_rate = video_.display_rate && !options.gx_check;
    }

    read_pages_.assign(1u << 20, nullptr);
    write_pages_.assign(1u << 20, nullptr);
    cpu.read_pages = read_pages_.data();
    cpu.write_pages = write_pages_.data();
    cpu.mainram_dirty = mainram_dirty.data();
    cpu.runtime = static_cast<GuestCore*>(this);
    map_pages();
    // [ARM7-WIN] Enable recompiled ARM7 by default when ARM7 functions are present in the module.
    // Set NTR_ARM7=interp to fall back to melonDS's ARM7 interpreter for debugging/bisection
    // (NTR_ARM7_INTERP=lo-hi also remains available in Arm7Core::lookup for per-function bisection).
    // NTR_LEGACY=1 selects the interpreter path too.
    const char* a7_env = std::getenv("NTR_ARM7");
    std::string a7_mode = (a7_env && a7_env[0]) ? a7_env : (legacy_mode_ ? "interp" : "native");
    if (a7_mode != "interp" && !functions7_.empty())
        arm7_ = std::make_unique<Arm7Core>(*this, *nds, functions7_);

    // ARM9 state after the firmware hands over to the cartridge (see melonDS NDS::SetupDirectBoot).
    const u32 entry = nds->NDSCartSlot.GetCart()->GetHeader().ARM9EntryAddress;
    cpu.cpsr_ctrl = 0xD3;
    cpu.r[12] = entry;
    cpu.r[13] = 0x03002F7C;
    cpu.r[14] = entry;
    bank_usr_[0] = 0x03003FC0;
    bank_irq_[0] = 0x03003F80;
    bank_svc_[2] = bank_irq_[2] = bank_abt_[2] = bank_und_[2] = bank_fiq_[7] = 0x10;

    cpu.cycles = int64_t(nds->ARM9Timestamp);
    if (lcd_native_) lcd_native_->start_frame(); else nds->GPU.StartFrame();
    nds->ARM9Target = nds->next_target() << nds->ARM9ClockShift;
    cpu.next_event = int64_t(nds->ARM9Target);

    // Native SPU mode: melonds (default, authoritative) | native (our mixer produces output) | compare (shadow oracle).
    if (const char* spu = std::getenv("NTR_SPU"); spu) {
        std::string m = spu;
        if (m == "melonds" || m == "native" || m == "compare") spu_mode_ = m;
    } else {
        spu_mode_ = legacy_mode_ ? "melonds" : "native";  // native is now the default
    }
    if (spu_mode_ == "native" || spu_mode_ == "compare") {
        int ch = 0;
        bool mix = (spu_mode_ == "native");  // native mode always uses the full mix
        if (spu_mode_ == "compare") {
            if (const char* c = std::getenv("NTR_SPU_CHANNEL")) ch = std::atoi(c);
            if (const char* m = std::getenv("NTR_SPU_MIX")) mix = (std::string(m) == "1" || std::string(m) == "true");
        }
        if (mix) ch = -1;
        if (ch != -1 && (ch < 0 || ch > 15)) ch = 0;
        spu_shadow_ = std::make_unique<SpuShadow>(nds.get(), &frames_, ch);
        if (spu_mode_ == "native") spu_shadow_->collect_output(true);
        melonDS::NtrSpu.ctx = spu_shadow_.get();
        melonDS::NtrSpu.channel = ch;
        melonDS::NtrSpu.pre_run = &SpuShadow::pre_run;
        melonDS::NtrSpu.post_run = &SpuShadow::post_run;
        if (spu_mode_ == "native") {
            melonDS::NtrSpu.channel_control = &SpuShadow::channel_control;
            spu_shadow_->set_audio_gains(options.music_volume, options.sfx_volume, options.low_health_volume);
        }
        if (ch == -1) {
            melonDS::NtrSpu.post_mix = &SpuShadow::post_mix;
            log("spu shadow: %s full 16-channel mix\n", spu_mode_.c_str());
        } else {
            log("spu shadow: %s %s channel %d\n", spu_mode_.c_str(), (ch >= 8 && ch <= 13) ? "pulse" : "ADPCM", ch);
        }
        log("spu mode: %s\n", spu_mode_.c_str());
        if (spu_mode_ == "native")
            log("spu native: our mixer owns the host stream (%.3f Hz -> %.0f Hz, band-limited via blip-buf)\n",
                kSpuMixRate, kHostSampleRate);
    }

    fibers_.push_back({nullptr, entry, true, false});
}

RuntimeImpl::~RuntimeImpl() {
    for (State* s : states_) if (s) s->owner = nullptr;
    states_.clear();
    g_runtime_instance = nullptr;
    if (interp_census_ && !interp_census_path_.empty()) {
        std::ofstream out(interp_census_path_, std::ios::binary | std::ios::trunc);
        if (!out) fatal("interpreter census: cannot open output sink");
        std::string error;
        if (!interp_census_->write_summary(out, error)) fatal("interpreter census: %s", error.c_str());
        out.close();
        if (!out) fatal("interpreter census: output sink write failed");
        if (nds && nds->InterpreterCensus.ctx == interp_census_.get()) nds->InterpreterCensus = {};
    melonDS::NtrMainRAMWriteHook = nullptr;
    }
    if (bus_census_) {
        if (melonDS::NtrBusCensus.origin_depth != 0 || melonDS::NtrBusCensus.dsi_depth != 0)
            fatal("bus census: unbalanced melonDS bus scopes");
        std::ofstream out(bus_census_path_, std::ios::binary | std::ios::trunc);
        if (!out) fatal("bus census: cannot open output sink");
        std::string error;
        bus_census_->set_vnand_stats(vnand::get_stats());
        if (!bus_census_->write_summary(out, error)) fatal("bus census: %s", error.c_str());
        out.close();
        if (!out) fatal("bus census: output sink write failed");
        if (melonDS::NtrBusCensus.ctx == bus_census_.get()) melonDS::NtrBusCensus = {};
    }
    if (melonDS::NtrSpu.ctx == spu_shadow_.get()) {
        melonDS::NtrSpu.ctx = nullptr;
        melonDS::NtrSpu.pre_run = nullptr;
        melonDS::NtrSpu.post_run = nullptr;
        melonDS::NtrSpu.post_mix = nullptr;
        melonDS::NtrSpu.channel_control = nullptr;
        melonDS::NtrSpu.channel = -1;
    }
    // No shadow comparator reports from here: run() does it, where the verdict can still reach the
    // exit code (and reporting twice would double-count). Scheduling is handed back explicitly:
    // sched_owner_ is now declared after nds, so it is destroyed before nds, but we reset it here
    // anyway to make the ordering unambiguous and to detach the tap before nds's destructor runs.
    lcd_native_.reset();  // holds the Sched& the owner owns, so it goes first
    sched_owner_.reset();
    if (lcd_ledger_) {
        lcd_ledger_->finish();
    }
    if (sched_ledger_) {
        sched_ledger_->finish();
    }
    if (!options.profile_path.empty()) {
        if (FILE* f = std::fopen(options.profile_path.c_str(), "w")) {
            std::fprintf(f, "# address first_frame last_frame calls cycles (%llu frames)\n", (unsigned long long)frames_);
            std::vector<std::pair<u32, FuncProfile>> v(profile_.begin(), profile_.end());
            std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
            for (auto& [a, p] : v)
                std::fprintf(f, "%08x %llu %llu %llu %llu\n", a, (unsigned long long)p.first, (unsigned long long)p.last,
                             (unsigned long long)p.count, (unsigned long long)p.cycles);
            std::fclose(f);
        }
    }
    const bool quiet = std::getenv("NTR_INTERP_QUIET") != nullptr;
    const uint64_t arm7_calls = interp_census_ ? interp_census_->calls(BusCpu::Arm7) : 0;
    const uint64_t arm7_instr = interp_census_ ? interp_census_->instructions(BusCpu::Arm7) : 0;
    const uint64_t arm7_distinct = interp_census_ ? interp_census_->distinct(BusCpu::Arm7) : 0;
    log("interpreter summary: ARM9 %zu distinct addresses, %llu calls, %llu instructions; "
        "ARM7 %llu distinct, %llu calls, %llu instructions\n",
        interp_stats_.size(), (unsigned long long)interp_calls_, (unsigned long long)interp_steps_,
        (unsigned long long)arm7_distinct, (unsigned long long)arm7_calls, (unsigned long long)arm7_instr);
    if (!quiet && !interp_stats_.empty()) {
        std::vector<std::pair<u32, InterpStat>> v(interp_stats_.begin(), interp_stats_.end());
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.steps > b.second.steps; });
        for (auto& [a, st] : v)
            log("  %08x  %10llu calls  %12llu instructions\n", a, (unsigned long long)st.calls, (unsigned long long)st.steps);
    }
    for (GuestFiber& f : fibers_)
        if (f.fiber) fiber_destroy(f.fiber);
    for (Fiber* f : retired_fibers_) fiber_destroy(f);
    if (state_fiber_) fiber_destroy(state_fiber_);
    // Last: a fatal() after this point has no frontend to deliver to, and the Host may be gone.
    set_diag_sink(nullptr, std::string());
}

void RuntimeImpl::build_function_index(const GameCode& code) {
    // The ARM7's functions in their own index: the two CPUs see different memory at some addresses.
    for (size_t i = 0; i < code.function_count; i++) {
        const NtrFuncEntry& f = code.functions[i];
        (NTR_MODULE_IS_ARM7(f.module) ? functions7_ : functions_)[f.addr].push_back(&f);
    }
    for (size_t i = 0; i < code.overlay_count; i++) {
        const NtrOverlayInfo& ov = code.overlays[i];
        if (ov.id >= overlays_by_id_.size()) overlays_by_id_.resize(ov.id + 1, nullptr);
        overlays_by_id_[ov.id] = &ov;
        if (ov.flags & NTR_OVERLAY_INTERPRET) interpreted_.push_back(&ov);
    }
}

void RuntimeImpl::map_pages() {
    melonDS::NDS& n = *nds;
    // The tables (1M entries each) only depend on these; rollback loads call this every few frames.
    const std::array<uintptr_t, 5> key = {uintptr_t(n.MainRAM), n.MainRAMMask, n.ARM9.DTCMBase, n.ARM9.DTCMMask,
                                          n.ARM9.ITCMSize};
    if (pages_mapped_ && key == pages_key_) return;
    pages_mapped_ = true;
    pages_key_ = key;
    std::fill(read_pages_.begin(), read_pages_.end(), nullptr);
    // Main RAM, mirrored across 0x02000000-0x02FFFFFF.
    for (u32 a = 0x02000000; a < 0x03000000; a += 0x1000) read_pages_[a >> 12] = n.MainRAM + (a & n.MainRAMMask);
    // DTCM and ITCM take priority over the bus (as in ARMv5::DataRead32).
    melonDS::ARMv5& arm9 = n.ARM9;
    if (arm9.DTCMMask) {
        u32 size = ~arm9.DTCMMask + 1;
        for (u32 off = 0; off < size; off += 0x1000)
            read_pages_[(arm9.DTCMBase + off) >> 12] = arm9.DTCM + (off & (melonDS::DTCMPhysicalSize - 1));
    }
    for (u32 a = 0; a < std::min<u32>(arm9.ITCMSize, 0x02000000); a += 0x1000)
        read_pages_[a >> 12] = arm9.ITCM + (a & (melonDS::ITCMPhysicalSize - 1));
    write_pages_ = read_pages_;
    cpu.read_pages = read_pages_.data();
    cpu.write_pages = write_pages_.data();
    cpu.mainram_dirty = mainram_dirty.data();
    init_wrtrace();
    if (g_wrtrace_on) {
        for (int i = 0; i < g_wrtrace_count; ++i) {
            const uint32_t page = g_wrtrace_pages[i];
            if (page < write_pages_.size()) write_pages_[page] = nullptr;
        }
    }
}

void RuntimeImpl::mainram_mark_dirty(u32 addr) {
    u32 off = addr;
    if (addr >= 0x02000000u && addr < 0x03000000u) off = addr - 0x02000000u;
    if (off >= 0x01000000u) return;
    const u32 page = off >> 12;
    if (page >= 4096) return;
    mainram_dirty[page >> 3] |= (uint8_t)(1u << (page & 7));
}
bool RuntimeImpl::mainram_page_dirty(u32 page) const {
    if (page >= 4096) return false;
    return (mainram_dirty[page >> 3] >> (page & 7)) & 1u;
}
void RuntimeImpl::mainram_restore_fast_path(u32 addr) {
    u32 off = addr;
    if (addr >= 0x02000000u && addr < 0x03000000u) off = addr - 0x02000000u;
    if (off >= 0x01000000u) return;
    const u32 vpage = 0x2000u + (off >> 12);
    if (vpage >= write_pages_.size()) return;
    if (write_pages_[vpage] == nullptr) write_pages_[vpage] = nds->MainRAM + (off & nds->MainRAMMask);
}
void RuntimeImpl::mainram_invalidate_fast_path() {
    for (u32 a = 0x02000000u; a < 0x03000000u; a += 0x1000u) write_pages_[a >> 12] = nullptr;
}


// ---------------------------------------------------------------------------------------------------------------
// Memory slow paths (I/O, VRAM, WRAM, BIOS, ...)

u32 RuntimeImpl::bus_read32(u32 a) {
    melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_CpuSlow);
    if (bus_census_) bus_census_->record_slow_path(BusCpu::Arm9, 4, BusDirection::Read, a);
    if ((a & ~3u) == 0x04000130u) keys_read_ = true;
    nds->ARM9Timestamp = u64(cpu.cycles);
    return nds->ARM9Read32(a);
}
u32 RuntimeImpl::bus_read16(u32 a) {
    melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_CpuSlow);
    if (bus_census_) bus_census_->record_slow_path(BusCpu::Arm9, 2, BusDirection::Read, a);
    if ((a & ~3u) == 0x04000130u) keys_read_ = true;
    nds->ARM9Timestamp = u64(cpu.cycles);
    return nds->ARM9Read16(a);
}
u32 RuntimeImpl::bus_read8(u32 a) {
    melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_CpuSlow);
    if (bus_census_) bus_census_->record_slow_path(BusCpu::Arm9, 1, BusDirection::Read, a);
    if ((a & ~3u) == 0x04000130u) keys_read_ = true;
    nds->ARM9Timestamp = u64(cpu.cycles);
    return nds->ARM9Read8(a);
}
void RuntimeImpl::bus_write32(u32 a, u32 v) {
    melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_CpuSlow);
    if (bus_census_) bus_census_->record_slow_path(BusCpu::Arm9, 4, BusDirection::Write, a);
    if (options.trace_files && (a & ~0xFu) == 0x040001A0u) trace_cart_write(a, v, 4);
    if (static const bool dma_log = std::getenv("NTR_DMA_LOG") != nullptr; dma_log && a >= 0x040000B0 && a < 0x040000E0)
        log("frame %llu: DMA%u %s = %08x\n", (unsigned long long)frames_, (a - 0x040000B0) / 12,
            ((a - 0x040000B0) % 12) == 0 ? "SAD" : ((a - 0x040000B0) % 12) == 4 ? "DAD" : "CNT", v);
    nds->ARM9Timestamp = u64(cpu.cycles);
    nds->ARM9Write32(a, v);
    sync_after_io(a);
}
void RuntimeImpl::bus_write16(u32 a, u32 v) {
    melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_CpuSlow);
    if (bus_census_) bus_census_->record_slow_path(BusCpu::Arm9, 2, BusDirection::Write, a);
    if (options.trace_files && (a & ~0xFu) == 0x040001A0u) trace_cart_write(a, v, 2);
    nds->ARM9Timestamp = u64(cpu.cycles);
    nds->ARM9Write16(a, u16(v));
    sync_after_io(a);
}
void RuntimeImpl::bus_write8(u32 a, u32 v) {
    melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_CpuSlow);
    if (bus_census_) bus_census_->record_slow_path(BusCpu::Arm9, 1, BusDirection::Write, a);
    if (options.trace_files && (a & ~0xFu) == 0x040001A0u) trace_cart_write(a, v, 1);
    nds->ARM9Timestamp = u64(cpu.cycles);
    nds->ARM9Write8(a, u8(v));
    sync_after_io(a);
}

void RuntimeImpl::trace_cart_write(u32 a, u32 v, u32 size) {
    bool start = false;
    for (u32 i = 0; i < size; i++) {
        const u32 b = a + i;
        const u8 byte = u8(v >> (8 * i));
        if (b >= 0x040001A8u && b < 0x040001B0u) cart_cmd_[b - 0x040001A8u] = byte;
        if (b == 0x040001A7u && (byte & 0x80)) start = true;  // ROMCTRL bit 31: start the transfer
    }
    if (!start || cart_cmd_[0] != 0xB7) return;
    const u32 off = u32(cart_cmd_[1]) << 24 | u32(cart_cmd_[2]) << 16 | u32(cart_cmd_[3]) << 8 | cart_cmd_[4];
    std::string name = "?";
    for (const RomSpan& s : rom_spans_)
        if (off >= s.begin && off < s.end) {
            name = s.name;
            break;
        }
    if (name == last_traced_file_) return;
    last_traced_file_ = name;
    log("frame %llu: cart read %08x  %s\n", (unsigned long long)frames_, off, name.c_str());
}

void RuntimeImpl::sync_after_io(u32 addr) {
    melonDS::NDS& n = *nds;
    // A started DMA or a full GX FIFO stalls the ARM9 until it is done: run the system until then.
    if (n.CPUStop & (melonDS::CPUStop_DMA9 | melonDS::CPUStop_GXStall)) {
        cpu.next_event = 0;
        advance();
    }
    cpu.cycles = int64_t(n.ARM9Timestamp);
    // Writes may have scheduled an earlier event (melonDS lowers ARM9Target) or unmasked an IRQ.
    cpu.next_event = std::min<int64_t>(cpu.next_event, int64_t(n.ARM9Target));
    if ((addr & 0xFFFFF000) == 0x04000000 && (addr & 0xFFF) >= 0x208 && (addr & 0xFFF) < 0x218) cpu.next_event = 0;
}

// ---------------------------------------------------------------------------------------------------------------
// Scheduler

namespace {
// Profiling (NTR_PROF_SPLIT=1): where each frame's time goes, averaged over 300 frames.
struct ProfSplit {
    bool on = std::getenv("NTR_PROF_SPLIT") != nullptr;
    double arm7 = 0, system = 0, gpu3d = 0, timers = 0, frame_end = 0, total = 0;
    std::chrono::steady_clock::time_point last{};
    int frames = 0;
};
ProfSplit g_prof;
inline double prof_ms(std::chrono::steady_clock::time_point a, std::chrono::steady_clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}
}  // namespace

namespace {
// Standard CRC-16/Modbus 4-bit lookup table (poly 0xA001).
constexpr u16 kCrc16ModbusTab[16] = {
    0x0000, 0xCC01, 0xD801, 0x1400, 0xF001, 0x3C00, 0x2800, 0xE401,
    0xA001, 0x6C00, 0x7800, 0xB401, 0x5000, 0x9C01, 0x8801, 0x4400
};

bool g_swi_0e_enabled = false;
bool g_swi_1c_enabled = false;

u32 rd_le32(const u8* b, size_t sz, size_t off) {
    if (!b || off + 4 > sz) return 0u;
    return u32(b[off]) | (u32(b[off + 1]) << 8) | (u32(b[off + 2]) << 16) | (u32(b[off + 3]) << 24);
}
u16 rd_le16(const u8* b, size_t sz, size_t off) {
    if (!b || off + 2 > sz) return 0u;
    return u16(b[off]) | u16(u16(b[off + 1]) << 8);
}
u32 arm_b_target(u32 addr, u32 insn) {
    const int32_t simm = (int32_t(insn << 8)) >> 6;
    return u32(int32_t(addr + 8u) + simm);
}
u32 arm_rot_imm(u32 insn) {
    const u32 imm = insn & 0xFFu;
    const u32 rot = ((insn >> 8) & 0xFu) * 2u;
    return rot ? ((imm >> rot) | (imm << (32u - rot))) : imm;
}
}  // namespace

void arm7_swi_hle_disable(u32 num, const char* reason) {
    if (num == 0x0Eu && g_swi_0e_enabled) {
        g_swi_0e_enabled = false;
        log("ARM7 SWI HLE: DISABLING SWI 0x0E (falling back to interpreter): %s\n", reason);
    } else if (num == 0x1Cu && g_swi_1c_enabled) {
        g_swi_1c_enabled = false;
        log("ARM7 SWI HLE: DISABLING SWI 0x1C (falling back to interpreter): %s\n", reason);
    }
}

bool arm7_swi_hle_enabled(u32 num) {
    if (num == 0x0Eu) return g_swi_0e_enabled;
    if (num == 0x1Cu) return g_swi_1c_enabled;
    return false;
}

void arm7_swi_hle_check_bios(const u8* bios, size_t size) {
    g_swi_0e_enabled = false;
    g_swi_1c_enabled = false;
    if (!bios || size < 0x2030u) {
        log("ARM7 SWI HLE: FreeBIOS image too small (%zu bytes); SWI 0x0E/0x1C HLE disabled, using interpreter\n", size);
        return;
    }
    const u32 vec08 = rd_le32(bios, size, 0x0008u);
    const bool disp_ok = ((vec08 & 0xFF000000u) == 0xEA000000u && arm_b_target(0x0008u, vec08) == 0x1080u) &&
                         (rd_le32(bios, size, 0x1080u) == 0xE92D5010u) &&  // stmdb sp!, {r4, r12, lr}
                         (rd_le32(bios, size, 0x1088u) == 0xE92D0010u) &&  // stmdb sp!, {r4} (spsr)
                         (rd_le32(bios, size, 0x109Cu) == 0xE92D4000u) &&  // stmdb sp!, {lr}
                         (rd_le32(bios, size, 0x1154u) == 0xE8BD4000u);    // ldmia sp!, {lr}
    if (!disp_ok) {
        log("ARM7 SWI HLE: FreeBIOS dispatcher signature mismatch (vec08=%08x); SWI 0x0E/0x1C HLE disabled, using interpreter\n", vec08);
        return;
    }

    // Verify SWI 0x1C (GetVolumeTable): sub r1, pc, #imm -> 0x1D08; ldrb r0, [r1, r0]; b 0x1154
    const u32 i2020 = rd_le32(bios, size, 0x2020u);
    const u32 i2024 = rd_le32(bios, size, 0x2024u);
    const u32 i2028 = rd_le32(bios, size, 0x2028u);
    const bool swi1c_sub_ok = (i2020 & 0xFFFFF000u) == 0xE24F1000u && (0x2020u + 8u - arm_rot_imm(i2020)) == 0x1D08u;
    const bool swi1c_ok = swi1c_sub_ok && (i2024 == 0xE7D10000u) &&
                          ((i2028 & 0xFF000000u) == 0xEA000000u && arm_b_target(0x2028u, i2028) == 0x1154u) &&
                          (0x1D08u + 0x100u <= size);
    if (swi1c_ok) {
        g_swi_1c_enabled = true;
    } else {
        log("ARM7 SWI HLE: FreeBIOS SWI 0x1C signature mismatch (2020=%08x 2024=%08x 2028=%08x); HLE disabled, using interpreter\n",
            i2020, i2024, i2028);
    }

    // Verify SWI 0x0E (GetCRC16): CRC table at 0x1384, push {r5} at 0x13A4, beq 0x143C at 0x13BC, pop {r5} + b 0x1154
    bool tab_ok = true;
    for (size_t i = 0; i < 16; ++i) {
        if (rd_le16(bios, size, 0x1384u + i * 2) != kCrc16ModbusTab[i]) {
            tab_ok = false;
            break;
        }
    }
    const u32 i13a4 = rd_le32(bios, size, 0x13A4u);
    const u32 i13bc = rd_le32(bios, size, 0x13BCu);
    const u32 i143c = rd_le32(bios, size, 0x143Cu);
    const u32 i1440 = rd_le32(bios, size, 0x1440u);
    const u32 i1444 = rd_le32(bios, size, 0x1444u);
    const u32 i1448 = rd_le32(bios, size, 0x1448u);
    const bool swi0e_ok = tab_ok && (i13a4 == 0xE92D0020u) &&
                          ((i13bc & 0xFF000000u) == 0x0A000000u && arm_b_target(0x13BCu, i13bc) == 0x143Cu) &&
                          (i143c == 0xE8BD0020u) &&
                          ((i1440 & 0xFF000000u) == 0xEA000000u && arm_b_target(0x1440u, i1440) == 0x1154u) &&
                          (i1444 == 0xE3A00000u) &&
                          ((i1448 & 0xFF000000u) == 0xEA000000u && arm_b_target(0x1448u, i1448) == 0x1154u);
    if (swi0e_ok) {
        g_swi_0e_enabled = true;
    } else {
        log("ARM7 SWI HLE: FreeBIOS SWI 0x0E signature mismatch (tab_ok=%d 13a4=%08x 13bc=%08x 143c=%08x 1440=%08x 1444=%08x 1448=%08x); HLE disabled, using interpreter\n",
            int(tab_ok), i13a4, i13bc, i143c, i1440, i1444, i1448);
    }
}

// DSi BIOS calls melonDS's BIOS doesn't have (the crypto ones, SHA-1/RSA, and the sound pitch table), done here for
// the ARM7 whether it is interpreted (melonDS's SWI hook) or recompiled (Arm7Core::swi). False: not one of those.
bool arm7_hle_swi(RecompNDS& n, u32 num, u32 r[4]) {
    if (num == 0x0E && n.ConsoleType == 1) {
        if (!g_swi_0e_enabled) return false;
        // FreeBIOS TWL ARM7 SWI 0x0E (GetCRC16) at 0x13a4..0x1448:
        //   r0 = initial CRC (masked to 16 bits), r1 = src addr, r2 = byte count (halfwords = r2 >> 1).
        //   Table at 0x1384 (16-entry CRC-16/Modbus, poly 0xA001, 4 bits at a time).
        //   If halfwords == 0, returns r0 = 0 (matches FreeBIOS 0x13bc -> 0x1444).
        const u32 halfwords = r[2] >> 1;
        if (halfwords == 0) {
            r[0] = 0;
            r[2] = 0;
            return true;
        }
        u32 crc = r[0] & 0xFFFFu;
        u32 addr = r[1];
        u32 last_hw = 0;
        melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_Hle7);
        for (u32 i = 0; i < halfwords; ++i) {
            const u32 hw = n.ARM7Read16(addr);
            addr += 2;
            last_hw = hw;
            crc = (crc >> 4) ^ kCrc16ModbusTab[(crc & 0xFu) ^ (hw & 0xFu)];
            crc = (crc >> 4) ^ kCrc16ModbusTab[(crc & 0xFu) ^ ((hw >> 4) & 0xFu)];
            crc = (crc >> 4) ^ kCrc16ModbusTab[(crc & 0xFu) ^ ((hw >> 8) & 0xFu)];
            crc = (crc >> 4) ^ kCrc16ModbusTab[(crc & 0xFu) ^ ((hw >> 12) & 0xFu)];
        }
        r[0] = crc & 0xFFFFu;
        r[1] = addr;
        r[2] = 0;
        r[3] = last_hw;
        return true;
    }
    if (num == 0x1B) return dsi::pitch_table_arm7(r);
    if (num == 0x1C && n.ConsoleType == 1) {
        if (!g_swi_1c_enabled) return false;
        // FreeBIOS TWL ARM7 SWI 0x1C (GetVolumeTable):
        //   0x2020: sub  r1, pc, #0x320   ; r1 = 0x1D08
        //   0x2024: ldrb r0, [r1, r0]     ; zero-extended lookup into FreeBIOS's table at 0x1D08
        //   0x2028: b    0x1154           ; return (r1 not saved by SWI dispatcher)
        constexpr u32 kTableBase = 0x1D08u;
        const u32 addr = kTableBase + r[0];
        r[1] = kTableBase;
        r[0] = (addr < n.ARM7iBIOS.size()) ? u32(n.ARM7iBIOS[addr]) : 0u;
        return true;
    }
    const dsi::Mem mem{&n, [](void* x, u32 a) {
                           melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_Hle7);
                           return static_cast<RecompNDS*>(x)->ARM7Read8(a);
                       },
                       [](void* x, u32 a, u8 v) {
                           melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_Hle7);
                           static_cast<RecompNDS*>(x)->ARM7Write8(a, v);
                       }};
    return dsi::crypto_swi(mem, num, r);
}

void RuntimeImpl::advance() {
    melonDS::NDS& n = *nds;
    RecompNDS& r = *nds;
    if (u64(cpu.cycles) > n.ARM9Timestamp) n.ARM9Timestamp = u64(cpu.cycles);
    const u32 arm9_stall = melonDS::CPUStop_DMA9 | melonDS::CPUStop_GXStall;
    while (n.ARM9Timestamp >= n.ARM9Target || (n.CPUStop & arm9_stall)) {
        if (n.CPUStop & melonDS::CPUStop_GXStall) {
            int32_t cycles = n.GPU.GPU3D.CyclesToRunFor();
            n.ARM9Timestamp = std::min(n.ARM9Target, n.ARM9Timestamp + (u64(cycles) << n.ARM9ClockShift));
        } else if (n.CPUStop & melonDS::CPUStop_DMA9) {
            for (int i = 0; i < 4; i++)
                if (!(n.CPUStop & melonDS::CPUStop_GXStall)) r.dma(i).Run();
            r.RunNDMAs(0);  // DSi NDMA (as melonDS's RunFrame does on DSi)
        }
        const auto p0 = g_prof.on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        n.RunTimers(0);
        const auto p1 = g_prof.on ? std::chrono::steady_clock::now() : p0;
        n.GPU.GPU3D.Run();
        const auto p2 = g_prof.on ? std::chrono::steady_clock::now() : p0;

        u64 target = n.ARM9Timestamp >> n.ARM9ClockShift;
        n.CurCPU = 1;
        while (n.ARM7Timestamp < target) {
            n.ARM7Target = target;
            if (n.CPUStop & melonDS::CPUStop_DMA7) {
                for (int i = 4; i < 8; i++) r.dma(i).Run();
                r.RunNDMAs(1);
            } else if (arm7_) {
                arm7_->run_until(target, fibers_[current_fiber_].fiber);
            } else {
                static const bool samp = std::getenv("NTR_ARM7_PCS") != nullptr;
                const u32 pc_before = n.ARM7.R[15];
                const auto t_before = samp ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                if (n.InterpreterCensus.ctx)
                    n.ARM7.Execute<CPUExecuteMode::Interpreter, true>();
                else
                    n.ARM7.Execute<CPUExecuteMode::Interpreter>();
                if (samp) {  // where the ARM7's time goes (host time per call, by the page it started in)
                    static std::map<u32, u64> hist;
                    static u64 count = 0, calls = 0;
                    const u64 ns = u64(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t_before).count());
                    hist[pc_before >> 12] += ns;
                    count += ns;
                    if (++calls % 2000000 == 0) {
                        std::vector<std::pair<u64, u32>> v;
                        for (auto& [pg, c] : hist) v.push_back({c, pg});
                        std::sort(v.rbegin(), v.rend());
                        std::string out;
                        for (size_t i = 0; i < std::min<size_t>(v.size(), 14); i++)
                            out += " " + std::to_string(v[i].second << 12 >> 12) + "", out += "";
                        log("ARM7 PCs by 4K page (top):");
                        for (size_t i = 0; i < std::min<size_t>(v.size(), 16); i++)
                            log(" %08x:%.1f%%", v[i].second << 12, 100.0 * double(v[i].first) / double(count));
                        log("\n");
                    }
                }
            }
            n.RunTimers(1);
        }
        const auto p3 = g_prof.on ? std::chrono::steady_clock::now() : p0;
        r.run_system(target);
        const auto p4 = g_prof.on ? std::chrono::steady_clock::now() : p0;
        if (g_prof.on) {
            g_prof.timers += prof_ms(p0, p1);
            g_prof.gpu3d += prof_ms(p1, p2);
            g_prof.arm7 += prof_ms(p2, p3);
            g_prof.system += prof_ms(p3, p4);
        }
        n.CurCPU = 0;
        if (n.GPU.CaptureEnable) probe_capture_ = true;  // cleared by the hardware when the capture ends

        if (n.GPU.TotalScanlines != 0) {
            const auto f0 = g_prof.on ? std::chrono::steady_clock::now() : p0;
            end_frame();
            if (lcd_native_) lcd_native_->start_frame(); else n.GPU.StartFrame();
            if (g_prof.on) {
                const auto f1 = std::chrono::steady_clock::now();
                g_prof.frame_end += prof_ms(f0, f1);
                if (g_prof.last.time_since_epoch().count()) g_prof.total += prof_ms(g_prof.last, f1);
                g_prof.last = f1;
                if (++g_prof.frames == 300) {
                    const double k = 1.0 / 300;
                    const double other = g_prof.total - g_prof.arm7 - g_prof.system - g_prof.gpu3d - g_prof.timers - g_prof.frame_end;
                    // [ARM7-WIN] Report whether ARM7 is running recompiled or interpreted in --perf output.
                    log("prof (ms/frame): total %.2f | ARM9 recompiled + bus %.2f | %s %.2f | system events (2D GPU, "
                        "SPU, DMA...) %.2f | 3D %.2f | timers %.2f | frame end (audio, video out) %.2f\n",
                        g_prof.total * k, other * k, arm7_ ? "ARM7 recomp" : "ARM7 interp", g_prof.arm7 * k,
                        g_prof.system * k, g_prof.gpu3d * k, g_prof.timers * k, g_prof.frame_end * k);
                    g_prof = ProfSplit{};
                    g_prof.last = f1;
                }
            }
        }
        n.ARM9Target = r.next_target() << n.ARM9ClockShift;
        // While stalled the ARM9 makes no progress, so time jumps to the next event.
        if ((n.CPUStop & melonDS::CPUStop_GXStall) == 0 && (n.CPUStop & melonDS::CPUStop_DMA9) == 0) break;
    }
    cpu.cycles = int64_t(n.ARM9Timestamp);
    cpu.next_event = int64_t(n.ARM9Target);
}

void RuntimeImpl::end_frame() {
    melonDS::NDS& n = *nds;
    frames_++;
    if (options.debug_low_hp_value >= 0 && options.debug_low_hp_value <= 255)
        n.MainRAM[0x012C600u] = static_cast<u8>(options.debug_low_hp_value);
    g_wrtrace_frame = frames_;
    if (bus_census_) bus_census_->set_frame(frames_);
    // Catches a mapping register that moved without any tapped function running, i.e. a hole in the
    // tap set. Compares a register snapshot and nothing else when the map is unchanged.
    if (mem_map_shadow_) mem_map_shadow_->poll();
    if (static const char* t = std::getenv("NTR_ARM7_TRACE"); t && frames_ % std::strtoull(t, nullptr, 10) == 0) {
        if (arm7_) arm7_->report();
        log("ARM9 (frame %llu): IPCSYNC9 %04x IPCSYNC7 %04x\n", (unsigned long long)frames_, n.ARM9IORead16(0x04000180), n.ARM7IORead16(0x04000180));
        for (u32 d = 0; d < 4; d++)
            log("  DMA%u %08x %08x %08x\n", d, n.ARM9IORead32(0x040000B0 + 12 * d), n.ARM9IORead32(0x040000B4 + 12 * d), n.ARM9IORead32(0x040000B8 + 12 * d));
        log("  ARM9 IE %08x IF %08x IME %u, CPUStop %08x\n", n.IE[0], n.IF[0], n.IME[0], n.CPUStop);
        dump_state();
    }
    if (static const char* d = std::getenv("NTR_ARM7_DUMP"); d && frames_ == std::strtoull(d, nullptr, 10)) {
        // Research: what the ARM7 sees (main RAM, DSi work RAM, ARM7 work RAM), for finding its code.
        const std::pair<u32, u32> ranges[] = {{0x02000000, 0x03000000}, {0x03000000, 0x03810000}};
        for (auto [lo, hi] : ranges) {
            std::vector<uint8_t> buf(hi - lo);
            melonDS::NtrBusOriginScope other(melonDS::NtrBusOrigin_Other, "RuntimeImpl::ARM7Dump");
            for (u32 a = lo; a < hi; a += 4) {
                const u32 v = n.ARM7Read32(a);
                std::memcpy(&buf[a - lo], &v, 4);
            }
            char name[64];
            std::snprintf(name, sizeof name, "/tmp/arm7_%08x.bin", lo);
            if (FILE* f = std::fopen(name, "wb")) {
                std::fwrite(buf.data(), 1, buf.size(), f);
                std::fclose(f);
            }
        }
        log("ARM7 memory dumped at frame %llu (PC %08x)\n", (unsigned long long)frames_, n.ARM7.R[15]);
    }
    if (native2d_ && !native_check_active_ && !native2d_->unsupported().empty()) {  // the game used something it does not draw
        log("video: going back to the software renderer (the native 2D renderer does not draw %s)\n",
            native2d_->unsupported().c_str());
        native2d_ = nullptr;
        n.SetRenderer(std::make_unique<melonDS::SoftRenderer>(n));
        video_.renderer = Renderer::Software;
    }
    if (static const bool g2 = std::getenv("NTR_PROBE_2D") != nullptr; g2) {
        // Which 2D features the game uses (to size a native renderer): OR'd over the run, printed every 600 frames.
        // Renderer-owned fields (DISPCNT/BGCNT/BLDCNT/OAM/master brightness) come from the active native renderer
        // whenever native2d_ != nullptr -- including check mode, where native still draws alongside the software
        // renderer that is displayed -- and otherwise from melonDS hardware (GPU2D regs/OAM). Hardware-only state
        // (capture, DISPSTAT IRQs, ARM9 DMA modes) always comes from melonDS hardware, not the renderer.
        const bool use_native = native2d_ != nullptr;
        const char* src = use_native ? "native regs/OAM" : "melonDS hardware regs/OAM";
        static u32 disp[2], bgcnt_or[2], blend[2], win[2], dmamodes = 0, irqs = 0, bright = 0, cap = 0;
        static u32 objflags[2];
        static u64 hblank_dma_frames = 0;
        for (int e = 0; e < 2; e++) {
            melonDS::u32 dcnt;
            const melonDS::u16* bgcntp;
            melonDS::u16 bcnt;
            if (use_native) {
                dcnt = native2d_->probe_dispcnt(e);
                bgcntp = native2d_->probe_bgcnt(e);
                bcnt = native2d_->probe_blendcnt(e);
            } else {
                const melonDS::GPU2D& g = e ? n.GPU.GPU2D_B : n.GPU.GPU2D_A;
                dcnt = g.DispCnt;
                bgcntp = g.BGCnt;
                bcnt = g.BlendCnt;
            }
            disp[e] |= dcnt;
            for (int b = 0; b < 4; b++) bgcnt_or[e] |= bgcntp[b];
            blend[e] |= bcnt;
            win[e] |= (dcnt >> 13) & 7;
            const u8* oam = use_native ? (native2d_->probe_oam() + e * 0x400) : (n.GPU.OAM + e * 0x400);
            for (int o = 0; o < 128; o++) {
                const u16 a0 = u16(oam[o * 8] | oam[o * 8 + 1] << 8);
                if ((a0 & 0x300) == 0x200) continue;  // hidden
                objflags[e] |= (a0 & 0x100) ? 1 : 0;           // affine
                objflags[e] |= ((a0 >> 10) & 3) == 1 ? 2 : 0;  // semi-transparent
                objflags[e] |= ((a0 >> 10) & 3) == 2 ? 4 : 0;  // window
                objflags[e] |= ((a0 >> 10) & 3) == 3 ? 8 : 0;  // bitmap
                objflags[e] |= (a0 & 0x1000) ? 16 : 0;         // mosaic
                objflags[e] |= (a0 & 0x2000) ? 32 : 0;         // 256 colours
            }
        }
        bool hd = false;
        for (int i = 0; i < 4; i++) {
            const u32 c = static_cast<RecompNDS&>(n).dma(i).Cnt;
            if (c & 0x80000000) {
                dmamodes |= 1u << ((c >> 27) & 7);
                hd |= ((c >> 27) & 7) == 2;
            }
        }
        hblank_dma_frames += hd;
        irqs |= n.GPU.DispStat[0] & 0x38;
        if (use_native) bright |= (native2d_->probe_master(0) | native2d_->probe_master(1)) ? 1 : 0;
        else bright |= (n.GPU.MasterBrightnessA | n.GPU.MasterBrightnessB) ? 1 : 0;
        cap |= (n.GPU.CaptureCnt & 0x80000000) ? 1 : 0;
        if (frames_ % 600 == 0)
            log("probe 2D frame %llu: src=%s DISPCNT A|%08x B|%08x BGCNT A|%04x B|%04x BLDCNT A|%04x B|%04x windows A%x B%x "
                "OBJ A%02x B%02x, ARM9 DMA modes %02x (HBlank-DMA frames %llu), DISPSTAT IRQs %02x, brightness %u, capture %u\n",
                (unsigned long long)frames_, src, disp[0], disp[1], bgcnt_or[0], bgcnt_or[1], blend[0], blend[1], win[0], win[1],
                objflags[0], objflags[1], dmamodes, (unsigned long long)hblank_dma_frames, irqs, bright, cap);
    }
    const auto emulated_until = std::chrono::steady_clock::now();

    static const bool no_audio = std::getenv("NTR_NOAUDIO") != nullptr;
    if (!no_audio) {
        const bool native_audio = (spu_mode_ == "native" && spu_shadow_);
        int avail = n.SPU.GetOutputSize();
        if (native_audio) {
            // Drain melonDS's buffer and keep its samples: they are the fallback for whole-buffer
            // switches (unsupported voice, rollback) and for any frame where our mixer has nothing.
            // Draining keeps melonDS's ring-buffer state evolving exactly as in melonds mode.
            if (avail > 0) {
                audio_buf_.resize(size_t(avail) * 2);
                n.SPU.ReadOutput(audio_buf_.data(), avail);
            } else {
                audio_buf_.clear();
            }
            // Decide the source for this whole buffer at the frame boundary (no mid-buffer splice).
            bool use_native = true;
            if (use_native && !spu_shadow_->supported()) {
                ++spu_native_fallback_frames_;
                ++spu_native_unsupported_frames_;
                if (!spu_native_unsupported_logged_) {
                    spu_native_unsupported_logged_ = true;
                    log("spu native: unsupported format seen; falling back to melonDS audio for the rest of the session\n");
                }
                use_native = false;
            }
            if (use_native) {
                const auto& fifo = spu_shadow_->out_fifo();
                auto& native_buf = native_audio_buf_;
                native_buf.clear();
                native_buf.reserve(fifo.size() * 2);
                size_t consumed = 0;
                spu_out_.process(fifo.data(), fifo.size(), consumed, [&native_buf](std::int16_t l, std::int16_t r) {
                    native_buf.push_back(l);
                    native_buf.push_back(r);
                });
                spu_shadow_->out_consume(consumed);
                if (!native_buf.empty()) {
                    audio_buf_.swap(native_buf);
                } else {
                    ++spu_native_fallback_frames_;
                    ++spu_native_empty_frames_;
                    use_native = false; // keep melonDS samples
                }
            }
            if (!audio_buf_.empty()) host.on_audio(audio_buf_.data(), audio_buf_.size() / 2);
        } else if (avail > 0) {
            audio_buf_.resize(size_t(avail) * 2);
            int got = n.SPU.ReadOutput(audio_buf_.data(), avail);
            if (got > 0) host.on_audio(audio_buf_.data(), size_t(got));
        }
    }

    if (options.perf) report_perf();
    if (options.fps_probe) probe_frame();
    if (gx_) gx_->report(frames_);
    if (options.dump_at_frame && frames_ == options.dump_at_frame) dump_state();
    for (const auto& d : options.ram_dumps) {
        if (d.first != frames_) continue;
        std::string path = d.second;  // a frame run again after a state was loaded: a second file
        if (FILE* e = std::fopen(path.c_str(), "rb")) {
            std::fclose(e);
            path += ".2";
        }
        if (FILE* f = std::fopen(path.c_str(), "wb")) {
            std::fwrite(n.MainRAM, 1, size_t(n.MainRAMMask) + 1, f);
            std::fclose(f);
        }
    }

    Frame frame;
    void* top = nullptr;
    void* bottom = nullptr;
    if (n.GPU.GetFramebuffers(&top, &bottom)) {
        frame.top = static_cast<const uint32_t*>(top);
        frame.bottom = static_cast<const uint32_t*>(bottom);
    } else {
        frame.gl_texture = *static_cast<const GLuint*>(top);
        frame.scale = video_.scale;
        frame.wide_extra = video_.wide_extra;
    }
    if (perf_mark_ != std::chrono::steady_clock::time_point{})
        frame.emu_ms = std::chrono::duration<double, std::milli>(emulated_until - perf_mark_).count();
    frame.interp_steps = interp_steps_ - frame_steps_mark_;
    frame_steps_mark_ = interp_steps_;
    if (options.frame_hash) {
        // The main RAM and the two work RAMs hold everything the game computes; the clock catches a run that is
        // late or early without any memory differing yet.
        uint64_t h = ntr::hash64(n.MainRAM, size_t(n.MainRAMMask) + 1);
        h = ntr::hash64(n.SharedWRAM, n.SharedWRAMSize, h);
        h = ntr::hash64(n.ARM7WRAM, n.ARM7WRAMSize, h);
        const uint64_t clock[2] = {uint64_t(cpu.cycles), frames_};
        frame.state_hash = ntr::hash64(clock, sizeof clock, h);
    }
    if (static const bool arm7_pc = std::getenv("NTR_ARM7_PC") != nullptr; arm7_pc && (frames_ < 20 || frames_ % 60 == 0)) {
        auto& a7 = nds->ARM7;
        log("frame %llu: ARM7 pc %08x lr %08x sp %08x cpsr %08x r0 %08x r1 %08x | ARM9 IME %x IE %08x IF %08x | ARM7 IME %x IE %08x IF %08x\n",
            (unsigned long long)frames_, a7.R[15], a7.R[14], a7.R[13], a7.CPSR, a7.R[0], a7.R[1], nds->IME[0], nds->IE[0],
            nds->IF[0], nds->IME[1], nds->IE[1], nds->IF[1]);
    }
    vnand::flush_pending_save(host, frames_, save_retry_after_frame_, save_fail_logged_);
    // Debugging rollback (NTR_STATE_DUMP=frame[,frame...]): melonDS's whole state at those frames (a frame run again
    // after a load writes a second file).
    if (static const char* sd = std::getenv("NTR_STATE_DUMP"); sd) {
        for (const char* p = sd; *p;) {
            const uint64_t want = std::strtoull(p, nullptr, 10);
            if (want == frames_) {
                std::vector<uint8_t> buf(40u * 1024 * 1024);
                if (sched_owner_) sched_owner_->push_mirror();  // (see do_save)
                if (lcd_native_) lcd_native_->push_mirror();
                melonDS::Savestate st(buf.data(), u32(buf.size()), true);
                nds->melonDS::NDS::DoSavestate(&st);
                std::string path = "/tmp/state_" + std::to_string(want) + ".bin";
                if (FILE* e = std::fopen(path.c_str(), "rb")) {
                    std::fclose(e);
                    path += ".2";
                }
                if (FILE* f = std::fopen(path.c_str(), "wb")) {
                    std::fwrite(buf.data(), 1, st.Length(), f);
                    std::fwrite(&cpu, 1, sizeof cpu, f);
                    std::fclose(f);
                }
            }
            p = std::strchr(p, ',');
            if (!p) break;
            p++;
        }
    }
    nitro::run_frame_hook(&cpu);
    if (!host.on_frame(frame)) {
        quit_ = true;
        fiber_switch(fibers_[current_fiber_].fiber, root_fiber_);
    }
    // The input the host set during on_frame, which ends when the next frame is due: the freshest sample for the
    // frame about to run.
    // (Half a second without the game reading the keys counts as a read, so that no button can stay stuck.)
    const bool read = keys_read_ || ++frames_unread_ >= 30;
    if (read) frames_unread_ = 0;
    keys_read_ = false;
    const uint32_t keys = latch_.step(buttons_ & 0xFFF, presses_ & 0xFFF, read);
    presses_ = 0;
    n.SetKeyMask(~keys & 0xFFF);
    if (touch_x_ >= 0) {
        n.TouchScreen(u16(touch_x_), u16(touch_y_));
        if (spi_shadow_) spi_shadow_->set_touch_coords(u16(touch_x_), u16(touch_y_));
        if (spi_native_) spi_native_->set_touch_coords(u16(touch_x_), u16(touch_y_));
    } else {
        n.ReleaseScreen();
        if (spi_shadow_) spi_shadow_->set_touch_coords(0x000, 0xFFF);
        if (spi_native_) spi_native_->set_touch_coords(0x000, 0xFFF);
    }
    if (video_dirty_) {
        video_dirty_ = false;
        apply_video(pending_video_);
    }
    if (pending_cpu_speed_) {
        apply_cpu_speed(pending_cpu_speed_);
        pending_cpu_speed_ = 0;
    }
    perf_mark_ = std::chrono::steady_clock::now();  // the frontend's frame pacing is not emulation time
}

// The widescreen state the geometry engine keeps (third_party/CMakeLists.txt patch): a scene is drawn wide only while
// kq9e_wide_scene is counting down and kq9e_wide_block (a scene of orthographic geometry only) is not.
extern "C" int kq9e_wide_scene;
extern "C" int kq9e_wide_block;

void RuntimeImpl::probe_frame() {
    melonDS::NDS& n = *nds;
    probe_wide_ += kq9e_wide_block > 0 ? 'B' : kq9e_wide_scene > 0 ? 'W' : '4';
    // RenderFrameIdentical is false when this frame's VBlank swapped in a new polygon list (a geometry flush).
    const bool new3d = !n.GPU.GPU3D.RenderFrameIdentical;
    const bool top = n.GPU.ScreenSwap;  // POWCNT1 bit 15: engine A (the 3D one) on the top screen
    probe_pattern_ += new3d ? (probe_capture_ ? 'C' : '#') : (probe_capture_ ? 'c' : '.');
    // How busy the ARM9 was this frame (0-9, tenths of the frame not spent halted): a frame without a new scene and
    // a low digit is the game waiting on purpose, a high one is the game running out of time.
    const u64 now_cycles = u64(cpu.cycles);
    if (probe_cycles_mark_ && now_cycles > probe_cycles_mark_) {
        const double busy = 1.0 - double(halted_cycles_ - probe_halted_mark_) / double(now_cycles - probe_cycles_mark_);
        probe_busy_ += char('0' + std::clamp(int(busy * 10), 0, 9));
    }
    probe_cycles_mark_ = now_cycles;
    probe_halted_mark_ = halted_cycles_;
    probe_new3d_ += new3d;
    probe_capture_frames_ += probe_capture_;
    probe_top_ += top;
    probe_swaps_ += frames_ > 1 && top != probe_last_top_;
    probe_last_top_ = top;
    probe_capture_ = false;
    if (frames_ % 60) return;
    log("fps-probe: frame %llu: new 3D %d/60, capture %d/60, 3D on top %d/60, screen swaps %d  %s\n",
        (unsigned long long)frames_, probe_new3d_, probe_capture_frames_, probe_top_, probe_swaps_,
        probe_pattern_.c_str());
    log("fps-probe: frame %llu: ARM9 busy (tenths) %s\n", (unsigned long long)frames_, probe_busy_.c_str());
    log("fps-probe: frame %llu: 3D width (W wide, 4 = 4:3, B held at 4:3) %s\n", (unsigned long long)frames_,
        probe_wide_.c_str());
    probe_pattern_.clear();
    probe_busy_.clear();
    probe_wide_.clear();
    probe_new3d_ = probe_capture_frames_ = probe_top_ = probe_swaps_ = 0;
}

void RuntimeImpl::report_perf() {
    const auto now = std::chrono::steady_clock::now();
    if (perf_mark_ != std::chrono::steady_clock::time_point{}) {
        const double s = std::chrono::duration<double>(now - perf_mark_).count();
        perf_host_s_ += s;
        perf_max_s_ = std::max(perf_max_s_, s);
        // A frame that took most of a DS frame to emulate shows as a hitch: name it.
        if (s > 0.010) log("perf: frame %llu: slow, %.2f ms emulating\n", (unsigned long long)frames_, s * 1000.0);
    }
    constexpr u64 kFrames = 60;
    if (frames_ % kFrames) return;
    const double ms = perf_host_s_ * 1000.0 / kFrames;
    log("perf: frame %llu: %.2f ms/frame emulating (%.0f%% of a DS frame, slowest %.2f ms), interpreter %llu calls, "
        "%llu instructions/frame\n",
        (unsigned long long)frames_, ms, ms / (1000.0 / 59.8261) * 100.0, perf_max_s_ * 1000.0,
        (unsigned long long)(interp_calls_ - perf_calls_mark_), (unsigned long long)((interp_steps_ - perf_steps_mark_) / kFrames));
    perf_host_s_ = 0;
    perf_max_s_ = 0;
    perf_calls_mark_ = interp_calls_;
    perf_steps_mark_ = interp_steps_;
}

void RuntimeImpl::poll() {
    advance();
    if (irq_pending()) take_irq();
}

void RuntimeImpl::halt() {
    // CP15 wait-for-interrupt: sleep until an enabled IRQ is raised (IME is not required to wake up).
    melonDS::NDS& n = *nds;
    while (!(n.IE[0] & n.IF[0])) {
        const int64_t before = cpu.cycles;
        cpu.cycles = std::max<int64_t>(cpu.cycles, int64_t(n.ARM9Target));
        halted_cycles_ += u64(cpu.cycles - before);
        advance();
    }
    cpu.next_event = 0;
}

bool RuntimeImpl::irq_pending() const {
    const melonDS::NDS& n = *nds;
    return (n.IME[0] & 1) && (n.IE[0] & n.IF[0]) && !(cpu.cpsr_ctrl & 0x80);
}

// BIOS IRQ entry at a high level:
//   stmfd sp!, {r0-r3, r12, lr}; r0 = DTCM end; lr = return; ldr pc, [r0, #-4]
//   ldmfd sp!, {r0-r3, r12, lr}; subs pc, lr, #4
// The interrupted "PC" is the current fiber's token, so if the game's handler switches threads (it rewrites
// this frame), the PC it returns to names the fiber to resume.
void RuntimeImpl::take_irq() {
    const u32 old = cpsr();
    swap_banks(old & 0x1F, 0x12);
    cpu.cpsr_ctrl = 0x92 | (old & 0x40);
    bank_irq_[2] = old;
    fibers_[current_fiber_].saved = true;
    cpu.r[14] = current_token() + 4;

    u32 sp = cpu.r[13] - 24;
    const u32 frame[6] = {cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3], cpu.r[12], cpu.r[14]};
    for (int i = 0; i < 6; i++) ntr_wr32(&cpu, sp + 4 * i, frame[i]);
    cpu.r[13] = sp;

    const u32 dtcm_end = (nds->ARM9.DTCMSetting & 0xFFFFF000) + 0x4000;
    cpu.r[0] = dtcm_end;
    cpu.r[14] = kBiosIrqReturn;
    call(ntr_rd32(&cpu, dtcm_end - 4));

    if ((cpu.cpsr_ctrl & 0x1F) != 0x12) fatal("IRQ handler returned in mode %02x", cpu.cpsr_ctrl & 0x1F);
    sp = cpu.r[13];
    cpu.r[0] = ntr_rd32(&cpu, sp);
    cpu.r[1] = ntr_rd32(&cpu, sp + 4);
    cpu.r[2] = ntr_rd32(&cpu, sp + 8);
    cpu.r[3] = ntr_rd32(&cpu, sp + 12);
    cpu.r[12] = ntr_rd32(&cpu, sp + 16);
    cpu.r[14] = ntr_rd32(&cpu, sp + 20);
    cpu.r[13] = sp + 24;
    const u32 pc = cpu.r[14] - 4;
    const u32 spsr = bank_irq_[2];
    set_cpsr(spsr, 0xFFFFFFFF);
    resume_at(pc | ((spsr >> 5) & 1));
}

// ---------------------------------------------------------------------------------------------------------------
// CPU modes

void RuntimeImpl::swap_banks(u32 old_mode, u32 new_mode) {
    old_mode &= 0x1F;
    new_mode &= 0x1F;
    if (old_mode == new_mode) return;
    auto bank = [&](u32 mode) -> u32* {
        switch (mode) {
        case 0x11: return &bank_fiq_[5];
        case 0x12: return bank_irq_;
        case 0x13: return bank_svc_;
        case 0x17: return bank_abt_;
        case 0x1B: return bank_und_;
        default: return bank_usr_;
        }
    };
    if (old_mode == 0x11)
        for (int i = 0; i < 5; i++) {
            bank_fiq_[i] = cpu.r[8 + i];
            cpu.r[8 + i] = fiq_usr_[i];
        }
    u32* ob = bank(old_mode);
    ob[0] = cpu.r[13];
    ob[1] = cpu.r[14];
    u32* nb = bank(new_mode);
    cpu.r[13] = nb[0];
    cpu.r[14] = nb[1];
    if (new_mode == 0x11)
        for (int i = 0; i < 5; i++) {
            fiq_usr_[i] = cpu.r[8 + i];
            cpu.r[8 + i] = bank_fiq_[i];
        }
}

void RuntimeImpl::set_cpsr(u32 value, u32 mask) {
    const u32 old = cpsr();
    const u32 nv = (old & ~mask) | (value & mask);
    cpu.n = nv >> 31;
    cpu.z = (nv >> 30) & 1;
    cpu.c = (nv >> 29) & 1;
    cpu.v = (nv >> 28) & 1;
    cpu.q = (nv >> 27) & 1;
    swap_banks(old & 0x1F, nv & 0x1F);
    cpu.cpsr_ctrl = nv & 0xFF;
    if ((old & 0x80) && !(nv & 0x80)) cpu.next_event = 0;  // IRQs unmasked: check for pending ones
}

u32* RuntimeImpl::spsr_slot() {
    static u32 dummy;
    switch (cpu.cpsr_ctrl & 0x1F) {
    case 0x11: return &bank_fiq_[7];
    case 0x12: return &bank_irq_[2];
    case 0x13: return &bank_svc_[2];
    case 0x17: return &bank_abt_[2];
    case 0x1B: return &bank_und_[2];
    default: dummy = cpsr(); return &dummy;
    }
}

u32 RuntimeImpl::user_reg(u32 r) {
    const u32 mode = cpu.cpsr_ctrl & 0x1F;
    if (mode == 0x10 || mode == 0x1F) return cpu.r[r];
    if (r >= 13 && r <= 14) return bank_usr_[r - 13];
    if (mode == 0x11 && r >= 8 && r <= 12) return fiq_usr_[r - 8];
    return cpu.r[r];
}

void RuntimeImpl::set_user_reg(u32 r, u32 v) {
    const u32 mode = cpu.cpsr_ctrl & 0x1F;
    if (mode == 0x10 || mode == 0x1F)
        cpu.r[r] = v;
    else if (r >= 13 && r <= 14)
        bank_usr_[r - 13] = v;
    else if (mode == 0x11 && r >= 8 && r <= 12)
        fiq_usr_[r - 8] = v;
    else
        cpu.r[r] = v;
}

void RuntimeImpl::exception_return(u32 target) {
    fatal("exception return to %08x from mode %02x is not supported", target, cpu.cpsr_ctrl & 0x1F);
}

// ---------------------------------------------------------------------------------------------------------------
// Calls

bool RuntimeImpl::overlay_resident(const NtrOverlayInfo& ov) {
    for (u32 i = 0; i < ov.nprobes; i++)
        if (ntr_rd32(&cpu, ov.probe_addr[i]) != ov.probe_val[i]) return false;
    return true;
}

const NtrFuncEntry* RuntimeImpl::lookup(u32 target) {
    for (const NtrOverlayInfo* ov : interpreted_)
        if ((target & ~1u) - ov->base < ov->size && overlay_resident(*ov)) return nullptr;
    auto it = functions_.find(target);
    if (it == functions_.end()) return nullptr;
    const auto& cands = it->second;
    if (cands.size() == 1) return cands[0];
    // A resident overlay (or code region copied over static code) wins over the static module beneath it.
    const NtrFuncEntry* fixed = nullptr;
    for (const NtrFuncEntry* e : cands) {
        if (e->module < NTR_MODULE_OVERLAY(0)) {
            fixed = e;
            continue;
        }
        u32 id = e->module - NTR_MODULE_OVERLAY(0);
        if (id < overlays_by_id_.size() && overlays_by_id_[id] && overlay_resident(*overlays_by_id_[id])) return e;
    }
    return fixed;
}

void RuntimeImpl::call(u32 target) {
    if (is_token(target)) fatal("call to suspended-thread token %08x (lr %08x)", target, cpu.r[14]);
    // Pre-autoload NitroSDK CRT0 boot stubs copied temporarily into ITCM by Entry (0x02004800..0x02004a27).
    // Guarded by Entry's exact return addresses so post-autoload callers at the same ITCM addresses can never match.
    const u32 lr = cpu.r[14];
    if (target == 0x01ff8000u && lr == 0x02004888u) {
        // Wait-for-ARM7-increment stub (0x01ff8000..0x01ff8024, 25 steps, 868 cycles on interpreter).
        const u32 r0 = cpu.r[0];
        const u32 r1 = cpu.r[1];
        const auto step_cyc = [&](int64_t n) {
            cpu.cycles += n;
            if (cpu.cycles >= cpu.next_event) poll();
        };
        const u32 r2 = ntr_rd16(&cpu, r1);
        step_cyc(66);
        u32 r3 = ntr_rd16(&cpu, r0);
        step_cyc(64);
        u32 r12 = r2;
        for (;;) {
            r3 = (r3 + 1u) & 0xFFFFu;
            step_cyc(1);
            ntr_wr16(&cpu, r0, u16(r3));
            step_cyc(64);
            r12 = ntr_rd16(&cpu, r1);
            step_cyc(64);
            step_cyc(1);  // cmp r2, r12
            if (r12 != r2) {
                step_cyc(1);  // beq not taken
                break;
            }
            step_cyc(2);  // beq taken
        }
        r3 = (r3 + 1u) & 0xFFFFu;
        step_cyc(1);
        ntr_wr16(&cpu, r0, u16(r3));
        step_cyc(64);
        step_cyc(146);  // bx lr
        cpu.r[2] = r2;
        cpu.r[3] = r3;
        cpu.r[12] = r12;
        return;
    }
    if (target == 0x01ff8000u && lr == 0x020048bcu) {
        // Poll-and-delay loop stub (0x01ff8000..0x01ff8018, 28 bytes copied from 0x02004fc8).
        // Normal ldrh costs 64 cycles (116 cycles/iter). Entry and each poll() resume call
        // ARMv5::JumpTo(), whose pipeline refill adds +2 cycles to the next instruction.
        const u32 r0 = cpu.r[0];
        const u32 r1 = cpu.r[1];
        bool refilled = true;
        const auto step_cyc = [&](int64_t n) {
            cpu.cycles += n + (refilled ? 2 : 0);
            refilled = false;
            if (cpu.cycles >= cpu.next_event) {
                poll();
                refilled = true;
            }
        };
        u32 r2 = 0;
        u32 r3 = cpu.r[3];
        for (;;) {
            r2 = ntr_rd16(&cpu, r0);
            step_cyc(64);  // ldrh r2, [r0]
            step_cyc(1);   // cmp r1, r2
            if (r2 == r1) {
                step_cyc(144);  // bxeq lr back to Main RAM (same 144-cycle return as Call 1)
                break;
            }
            step_cyc(1);  // bxeq not taken
            r3 = 16;
            step_cyc(1);  // mov r3, #16
            while (r3 > 0) {
                r3--;
                step_cyc(1);           // subs r3, r3, #1
                step_cyc(r3 ? 2 : 1);  // bne 01ff8010
            }
            step_cyc(2);  // b 01ff8000
        }
        cpu.r[2] = r2;
        cpu.r[3] = r3;
        cpu.n = 0;
        cpu.z = 1;
        cpu.c = 1;
        cpu.v = 0;
        return;
    }
    if (target == 0x01ff801cu && lr == 0x020048f0u) {
        // SCFG_SetARM9Clock stub (0x01ff801c..0x01ff804f, 52 bytes copied from 0x02005030).
        const u32 r0 = cpu.r[0];
        u32 r1 = cpu.r[1];
        const u32 r3 = 0x04004004u;  // REG_SCFG_CLK
        const u32 old = ntr_rd16(&cpu, r3);
        const u32 want = (r0 != 0) ? (old | 1u) : (old & ~1u);
        if (old == want) {
            cpu.cycles += 184;
        } else {
            ntr_wr16(&cpu, r3, u16(want));
            while (int32_t(r1) >= 0) r1 -= 4u;
            cpu.cycles += 184;
        }
        cpu.r[0] = old & 1u;
        cpu.r[1] = r1;
        cpu.r[2] = old;
        cpu.r[3] = r3;
        if (cpu.cycles >= cpu.next_event) poll();
        return;
    }
    const NtrFuncEntry* e = lookup(target);
    if (!e) {
        if (target == kBiosIrqReturn || target == kHleCallReturn)
            fatal("unbalanced return to %08x (sp %08x)", target, cpu.r[13]);
        if (!can_interpret(target)) {
            dump_state();
            fatal("no recompiled function at %08x (lr %08x, sp %08x)", target, cpu.r[14], cpu.r[13]);
        }
        interpret(target, cpu.r[14]);
        return;
    }
    if (options.trace_calls) log("call %08x\n", target);
    e->fn(&cpu);
}

void RuntimeImpl::dump_state() {
    log("thread %u, cpsr %08x, cycles %lld, frame %llu\n", current_fiber_, cpsr(), (long long)cpu.cycles, (unsigned long long)frames_);
    for (int i = 0; i < 16; i += 4)
        log("  r%-2d %08x  r%-2d %08x  r%-2d %08x  r%-2d %08x\n", i, cpu.r[i], i + 1, cpu.r[i + 1], i + 2, cpu.r[i + 2], i + 3, cpu.r[i + 3]);
    log("  banks: usr sp/lr %08x %08x  irq %08x %08x spsr %08x  svc %08x %08x spsr %08x\n", bank_usr_[0], bank_usr_[1],
        bank_irq_[0], bank_irq_[1], bank_irq_[2], bank_svc_[0], bank_svc_[1], bank_svc_[2]);
    u32 sp = cpu.r[13] & ~3u;
    for (int i = -8; i < 24; i += 4) {
        log("  [sp%+4d]", i * 4);
        for (int j = 0; j < 4; j++) log(" %08x", ntr_rd32(&cpu, sp + (i + j) * 4));
        log("\n");
    }
    if (g_entry_pos) {
        log("  last function entries (oldest first):\n");
        for (u32 i = g_entry_pos > 64 ? g_entry_pos - 64 : 0; i < g_entry_pos; i++) {
            const EntryRecord& e = g_entries[i % 64];
            log("    thread %u  %08x  lr %08x  sp %08x\n", e.fiber, e.addr, e.lr, e.sp);
        }
    }
}

void RuntimeImpl::jump(u32 target, u32 from, u32 entry_lr) {
    if (options.trace_calls) log("jump %08x -> %08x (entry_lr %08x, lr %08x)\n", from, target, entry_lr, cpu.r[14]);
    if (lookup(target)) {
        // An indirect tail jump: the target returns on behalf of the jumping function, so it expects that
        // function's return address even when LR still holds something else (KQ9E's state dispatchers push LR,
        // make calls, then jump through a table to a handler that ends with the dispatcher's "pop {pc}").
        cpu.tail_lr = entry_lr;
        call(target);
        cpu.tail_lr = 0;
        return;
    }
    if (!can_interpret(target)) {
        dump_state();
        fatal("jump from %08x to %08x: no recompiled function there (lr %08x, sp %08x)", from, target, cpu.r[14], cpu.r[13]);
    }
    interpret(target, entry_lr);
}

bool RuntimeImpl::can_interpret(u32 target) const {
    // Guest code with no recompiled function: hand-written code reached through computed jumps and
    // continuation-style returns (the ITCM code that overlay 24 installs). Anywhere in RAM, ITCM or DTCM.
    const u32 a = target & ~1u;
    return a >= 0x01000000 && a < 0x03000000 && !is_token(a);
}

void RuntimeImpl::interpret(u32 target, u32 stop) {
    melonDS::ARMv5& arm = nds->ARM9;
    const u32 ctrl = cpu.cpsr_ctrl;
    const u32 stop_sp = cpu.r[13];
    stop &= ~1u;
    interp_calls_++;
    InterpStat& stat = interp_stats_[target];
    if (stat.calls++ == 0 && !std::getenv("NTR_INTERP_QUIET"))
        log("interpreter fallback: ARM9 pc=0x%08x (no recompiled code at this address)\n", target);
    const u64 steps_before = interp_steps_;
    if (options.trace_calls) log("interpret %08x until %08x\n", target, stop);

    auto load = [&](u32 pc) {
        for (int i = 0; i < 15; i++) arm.R[i] = cpu.r[i];
        // IRQs stay masked inside the interpreter; they are delivered by poll() through the HLE BIOS path.
        arm.CPSR = (cpsr() & ~0x20u) | 0x80;
        nds->ARM9Timestamp = u64(cpu.cycles);
        arm.Cycles = 0;
        arm.JumpTo(pc);
    };
    auto store = [&] {
        for (int i = 0; i < 15; i++) cpu.r[i] = arm.R[i];
        cpu.n = arm.CPSR >> 31 & 1;
        cpu.z = arm.CPSR >> 30 & 1;
        cpu.c = arm.CPSR >> 29 & 1;
        cpu.v = arm.CPSR >> 28 & 1;
        cpu.q = arm.CPSR >> 27 & 1;
        cpu.cpsr_ctrl = ctrl;
        cpu.cycles = int64_t(nds->ARM9Timestamp);
    };
    auto pc_of = [&] { return arm.R[15] - ((arm.CPSR & 0x20) ? 2 : 4); };

    load(target);
    const u32 stall = melonDS::CPUStop_DMA9 | melonDS::CPUStop_GXStall;
    for (;;) {
        const u32 pc = pc_of();
        if (pc == stop && arm.R[13] >= stop_sp) break;
        if ((arm.CPSR & 0x1F) != (ctrl & 0x1F) || pc >= 0xFFFF0000u) {
            store();
            dump_state();
            log("  cp15 control %08x, PU data rw %08x, regions:", arm.CP15Control, arm.PU_DataRW);
            for (u32 r : arm.PU_Region) log(" %08x", r);
            log("\n");
            fatal("interpreter left guest code at %08x (cpsr %08x), started at %08x", pc, arm.CPSR, target);
        }
        const u64 saved_target = nds->ARM9Target;
        nds->ARM9Target = nds->ARM9Timestamp + 1;
        if (nds->InterpreterCensus.ctx)
            arm.Execute<melonDS::CPUExecuteMode::Interpreter, true>();
        else
            arm.Execute<melonDS::CPUExecuteMode::Interpreter>();
        nds->ARM9Target = saved_target;
        interp_steps_++;
        if (arm.Halted) fatal("interpreted code halted the CPU at %08x", pc);
        if (int64_t(nds->ARM9Timestamp) >= cpu.next_event || (nds->CPUStop & stall)) {
            store();
            const u32 resume = pc_of() | ((arm.CPSR >> 5) & 1);
            poll();  // may run IRQ handlers and switch guest threads; `cpu` holds this thread's state again after
            load(resume);
        }
    }
    stat.steps += interp_steps_ - steps_before;  // unordered_map references stay valid across inserts
    store();
}

void RuntimeImpl::call_guest(u32 target) {
    const u32 lr = cpu.r[14];
    cpu.r[14] = kHleCallReturn;
    call(target);
    cpu.r[14] = lr;
}

// ---------------------------------------------------------------------------------------------------------------
// Guest threads

void RuntimeImpl::fiber_main(void* arg) {
    RuntimeImpl* self = static_cast<RuntimeImpl*>(arg);
    self->cleanup_dead_fibers(self->fibers_);
    const u32 pc = self->fibers_[self->current_fiber_].start_pc;
    const u32 lr = self->cpu.r[14];
    if (self->options.trace_threads)
        log("thread %u starts at %08x (lr %08x, sp %08x, cpsr %08x)\n", self->current_fiber_, pc, lr, self->cpu.r[13], self->cpsr());
    self->call(pc);
    if (self->options.trace_threads) log("thread %u returned to %08x\n", self->current_fiber_, lr);
    // The thread function returned to its initial LR (OS_ExitThread for NitroSDK threads).
    self->call(lr);
    fatal("guest thread started at %08x ran past its exit function %08x", pc, lr);
}

void RuntimeImpl::resume_at(u32 pc) {
    u32 k;
    if (is_token(pc & ~1u)) {
        k = ((pc & ~1u) - kFiberTokenBase) / 4;
        if (k == current_fiber_) {
            fibers_[k].saved = false;
            return;
        }
        if (k >= fibers_.size() || !fibers_[k].alive) fatal("resume of a dead guest thread (token %08x)", pc);
    } else {
        k = u32(fibers_.size());
        fibers_.push_back({fiber_create(1u << 20, &RuntimeImpl::fiber_main, this), pc, true, false});
    }
    const u32 prev = current_fiber_;
    if (!fibers_[prev].saved) fibers_[prev].alive = false;  // nothing can resume it any more
    if (options.trace_threads)
        log("switch thread %u -> %u (%s%08x)%s\n", prev, k, is_token(pc & ~1u) ? "resume " : "new at ", pc,
            fibers_[prev].alive ? "" : ", previous one ended");
    current_fiber_ = k;
    fibers_[k].saved = false;
    enter_fiber_lr_ring(prev, k);
    fiber_switch(fibers_[prev].fiber, fibers_[k].fiber);
    cleanup_dead_fibers(fibers_);
}

void RuntimeImpl::enter_fiber_lr_ring(u32 prev, u32 k) {
    if (cpu.unwind_to) fatal("guest thread switch during an early return to %08x", cpu.unwind_to);
    if (prev != k) fibers_[prev].lr_depth = cpu.lr_depth;
    GuestFiber& f = fibers_[k];
    if (!f.lr_ring) f.lr_ring.reset(new u32[NTR_LR_RING]());
    cpu.lr_ring = f.lr_ring.get();
    cpu.lr_depth = f.lr_depth;
}

void RuntimeImpl::discard_token(u32 pc) {
    if (!is_token(pc & ~1u)) return;
    u32 k = ((pc & ~1u) - kFiberTokenBase) / 4;
    if (k < fibers_.size() && k != current_fiber_) fibers_[k].alive = false;
    cleanup_dead_fibers(fibers_);
}

void RuntimeImpl::cleanup_dead_fibers(std::vector<GuestFiber>& threads) {
    // Called on the destination stack after switching, never on the exiting stack.
    const auto before = retired_fibers_.size();
    for (GuestFiber& f : threads) {
        if (!f.alive && f.fiber) {
            retired_fibers_.push_back(f.fiber);
            f.fiber = nullptr;
            f.lr_ring.reset();
        }
    }
    if (before != retired_fibers_.size()) collect_retired_fibers();
}

void RuntimeImpl::collect_retired_fibers() {
    std::erase_if(retired_fibers_, [this](Fiber* fiber) {
        for (const State* s : states_) {
            if (!s->valid) continue;
            for (const auto& slot : s->fibers) if (slot.fiber == fiber) return false;
            for (const auto& slot : s->arm7.fibers) if (slot.fiber == fiber) return false;
        }
        fiber_destroy(fiber);
        return true;
    });
}

// ---- rollback: saving and loading the whole machine ----

void ntr::Runtime::StateDeleter::operator()(State* s) const { delete s; }

ntr::Runtime::State::~State() {
    if (owner) owner->unregister_state(this);
}

bool RuntimeImpl::states_supported() const { return fiber_images_supported(); }

ntr::Runtime::StatePtr RuntimeImpl::new_state() {
    State* s = new State;
    s->owner = this;
    states_.push_back(s);
    return StatePtr(s);
}
void RuntimeImpl::unregister_state(State* s) {
    auto it = std::find(states_.begin(), states_.end(), s);
    if (it != states_.end()) states_.erase(it);
    collect_retired_fibers();
}

uint32_t RuntimeImpl::state_nds_len(const State& s) const { return s.nds_len; }

uint32_t RuntimeImpl::read_memory(uint32_t address, void* out, uint32_t len) {
    if (!out || len == 0) return 0;
    auto* dst = static_cast<uint8_t*>(out);
    uint32_t read = 0;
    // DTCM pseudo-region: 0x0E000000..0x0E003FFF -> ARM9 DTCM (16 KiB).
    if (address >= 0x0E000000u && address < 0x0E004000u) {
        for (uint32_t i = 0; i < len; i++) {
            uint32_t a = address + i;
            if (a >= 0x0E004000u) break;
            uint32_t off = a - 0x0E000000u;
            if (off >= melonDS::DTCMPhysicalSize) break;
            dst[i] = nds ? nds->ARM9.DTCM[off] : 0;
            read++;
        }
        return read;
    }
    // Main RAM region: 0x02000000..0x02FFFFFF -> ntr_rd8 per byte (honours ITCM/DTCM priority).
    if (address >= 0x02000000u && address <= 0x02FFFFFFu) {
        for (uint32_t i = 0; i < len; i++) {
            uint32_t a = address + i;
            if (a > 0x02FFFFFFu) break;
            dst[i] = (uint8_t)ntr_rd8(&cpu, a);
            read++;
        }
        return read;
    }
    return 0;
}

void RuntimeImpl::state_main(void* arg) {
    RuntimeImpl* self = static_cast<RuntimeImpl*>(arg);
    while (true) {
        Fiber* back = self->state_caller_;
        if (self->state_task_ == StateTask::Save) {
            self->do_save(*self->state_save_);
        } else if (self->state_task_ == StateTask::Load) {
            self->do_load(*self->state_load_);
            back = self->fibers_[self->current_fiber_].fiber;  // the fiber that saved the state, inside save_state
        }
        self->state_task_ = StateTask::None;
        fiber_switch(self->state_fiber_, back);
    }
}

bool RuntimeImpl::save_state(State& s) {
    if (s.owner != this || !states_supported()) return false;
    if (!state_fiber_) state_fiber_ = fiber_create(256 * 1024, &RuntimeImpl::state_main, this);
    state_task_ = StateTask::Save;
    state_save_ = &s;
    state_restored_ = false;
    state_caller_ = fibers_[current_fiber_].fiber;
    fiber_switch(state_caller_, state_fiber_);
    // Here after saving, or (much) later after load_state() put this fiber back.
    const bool restored = state_restored_;
    state_restored_ = false;
    return restored;
}

void RuntimeImpl::load_state(const State& s) {
    if (s.owner != this || !s.valid || !states_supported()) return;
    state_task_ = StateTask::Load;
    state_load_ = &s;
    state_caller_ = fibers_[current_fiber_].fiber;
    fiber_switch(state_caller_, state_fiber_);
    fatal("load_state returned");
}

namespace {
double ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}
}  // namespace

bool vnand::flush_pending_save(Host& host, uint64_t frame, uint64_t& retry_after_frame, bool& fail_logged) {
    if (!vnand::save_dirty() || frame < retry_after_frame) return false;
    uint64_t gen = 0;
    const std::vector<uint8_t> save = vnand::take_save_pending(&gen);
    if (host.on_save(save.data(), save.size())) {
        vnand::commit_save(gen);
        retry_after_frame = 0;
        fail_logged = false;
        return true;
    }
    retry_after_frame = frame + 60;  // retry at most ~1/sec while failing
    if (!fail_logged) {
        fail_logged = true;
        log("save: host failed to persist save data; keeping dirty and will retry\n");
    }
    return false;
}

void mainram_save_slot(Runtime::State& s, const std::vector<Runtime::State*>& states,
                       std::array<uint8_t, 512>& dirty9, std::array<uint8_t, 512>* dirty7,
                       const uint8_t* ram, size_t ram_size) {
    // Incremental main-RAM saving: accumulate this frame's dirty pages into every registered state
    // (each frame's writes are relevant to every slot), then copy only the pages this state still
    // needs. Over-approximate on doubt: unregistered/unknown states always do a full copy.
    for (Runtime::State* rs : states) {
        if (!rs) continue;
        for (size_t i = 0; i < 512; i++) {
            rs->mainram_dirty_since[i] |= dirty9[i];
            if (dirty7) rs->mainram_dirty_since[i] |= (*dirty7)[i];
        }
    }
    const bool registered = (std::find(states.begin(), states.end(), &s) != states.end());
    if (s.mainram_full || !registered) {
        std::memcpy(s.mainram.data(), ram, ram_size);
        s.mainram_full = false;
    } else {
        const size_t pages = ram_size / 4096;
        for (size_t p = 0; p < pages; p++) {
            if ((s.mainram_dirty_since[p >> 3] >> (p & 7)) & 1u) {
                std::memcpy(s.mainram.data() + p * 4096, ram + p * 4096, 4096);
            }
        }
    }
    s.mainram_dirty_since.fill(0);
    dirty9.fill(0);
    if (dirty7) dirty7->fill(0);
}

void mainram_load_slot(const Runtime::State& s, const std::vector<Runtime::State*>& states,
                       std::array<uint8_t, 512>& dirty9, std::array<uint8_t, 512>* dirty7,
                       uint8_t* ram, size_t ram_size) {
    std::memcpy(ram, s.mainram.data(), ram_size);
    // Loading replaces all of Main RAM and clears the live dirty bitmaps. Any other registered
    // slot may hold pages written on the abandoned timeline that this replay never touches again;
    // mark them for a full copy on their next save so stale writes cannot be restored later.
    for (Runtime::State* rs : states) {
        if (rs && rs != &s) rs->mainram_full = true;
    }
    dirty9.fill(0);
    if (dirty7) dirty7->fill(0);
}

void RuntimeImpl::do_save(State& s) {
    static const bool trace = std::getenv("NTR_STATE_TRACE") != nullptr;
    const auto t0 = std::chrono::steady_clock::now();
    // melonDS (into a buffer kept between saves: no allocation per frame)
    if (s.nds.size() < 24u * 1024 * 1024) s.nds.resize(24u * 1024 * 1024);
    // NTR_SCHED=native: melonDS's SchedList is a mirror, so refresh it before it is serialised.
    // (Its layout is still the state of record; S2 moves the storage.)
    if (sched_owner_) sched_owner_->push_mirror();
    // NTR_LCD=native: likewise for the LCD registers, whose mirror melonDS's GPU savestate carries
    // in full (DispStat, VCount, VMatch, NextVCount and VCountOverride).
    if (lcd_native_) lcd_native_->push_mirror();
    {
        melonDS::Savestate st(s.nds.data(), u32(s.nds.size()), true);
        nds->melonDS::NDS::DoSavestate(&st);  // (DSi.h declares its own without a body; NDS calls DoSavestateExtra)
        if (st.Error) fatal("rollback: the machine does not fit the state buffer");
        s.nds_len = st.Length();
        s.arm9_shift = nds->ARM9ClockShift;
        s.arm9_ts = nds->ARM9Timestamp;
        s.arm9_target = nds->ARM9Target;
    }
    // MainRAM (16 MiB) is ours now: copy it out of melonDS's allocation instead of inside `nds`.
    if (s.mainram.size() < nds->MainRAMMaxSize) s.mainram.resize(nds->MainRAMMaxSize);
    if (s.mainram.size() != nds->MainRAMMaxSize) fatal("rollback: main RAM buffer size mismatch (%zu vs %u)", s.mainram.size(), nds->MainRAMMaxSize);
    mainram_save_slot(s, states_, mainram_dirty, arm7_ ? &arm7_->mainram_dirty : nullptr,
                      nds->MainRAM, nds->MainRAMMaxSize);
    const double t_nds = ms_since(t0);
    s.cpu = cpu;
    std::memcpy(s.bank_usr, bank_usr_, sizeof bank_usr_);
    std::memcpy(s.bank_fiq, bank_fiq_, sizeof bank_fiq_);
    std::memcpy(s.bank_svc, bank_svc_, sizeof bank_svc_);
    std::memcpy(s.bank_abt, bank_abt_, sizeof bank_abt_);
    std::memcpy(s.bank_irq, bank_irq_, sizeof bank_irq_);
    std::memcpy(s.bank_und, bank_und_, sizeof bank_und_);
    std::memcpy(s.fiq_usr, fiq_usr_, sizeof fiq_usr_);
    s.fibers.resize(fibers_.size());
    for (size_t i = 0; i < fibers_.size(); i++) {
        const GuestFiber& f = fibers_[i];
        State::FiberState& o = s.fibers[i];
        o.fiber = f.fiber;
        o.start_pc = f.start_pc;
        o.alive = f.alive;
        o.saved = f.saved;
        o.lr_depth = f.lr_depth;
        if (f.lr_ring) o.lr_ring.assign(f.lr_ring.get(), f.lr_ring.get() + NTR_LR_RING);
        else o.lr_ring.clear();
        if (f.fiber) fiber_save(f.fiber, o.image);
        else o.image = {};
    }
    s.current_fiber = current_fiber_;
    s.buttons = buttons_;
    s.presses = presses_;
    static_assert(std::is_trivially_copyable_v<InputLatch>);
    s.latch.resize(sizeof latch_);
    std::memcpy(s.latch.data(), &latch_, sizeof latch_);
    s.keys_read = keys_read_;
    s.frames_unread = frames_unread_;
    s.touch_x = touch_x_;
    s.touch_y = touch_y_;
    s.frames = frames_;
    if (arm7_) arm7_->save(s.arm7);
    s.vnand_save = vnand::save_image();
    s.vnand_dirty = vnand::save_dirty();
    s.vnand_overlay = vnand::save_overlay();
    if (spu_shadow_) s.spu_shadow_state = spu_shadow_->save_state();
    s.spu_out_state = spu_out_.save_state();
    s.valid = true;
    collect_retired_fibers();
    if (trace) {
        size_t stack = 0;
        for (const auto& f : s.fibers) stack += f.image.stack.size();
        log("state save: melonDS %u KB %.2f ms, total %.2f ms, %zu fibers %zu KB of stack\n", s.nds_len / 1024, t_nds,
            ms_since(t0), s.fibers.size(), stack / 1024);
    }
}

void RuntimeImpl::do_load(const State& s) {
    static const bool trace = std::getenv("NTR_STATE_TRACE") != nullptr;
    const auto t0 = std::chrono::steady_clock::now();
    // MainRAM (16 MiB) is ours: restore it before melonDS's DoSavestate runs, so anything it restores that reads
    // guest memory sees the restored contents. Copy in place; page tables/DMA/JIT fastmem point into this allocation.
    if (s.mainram.size() != nds->MainRAMMaxSize) fatal("rollback: main RAM buffer size mismatch on load (%zu vs %u)", s.mainram.size(), nds->MainRAMMaxSize);
    mainram_load_slot(s, states_, mainram_dirty, arm7_ ? &arm7_->mainram_dirty : nullptr,
                      nds->MainRAM, nds->MainRAMMaxSize);
    {
        // The ARM9's timing table (1M entries) would be rebuilt up to four times by a load; it only changes if the
        // memory timing registers, the protection unit or the clock speed do. Rebuilds are put off and done once.
        const u32 shift_before = nds->ARM9ClockShift;
        nds->ARM9.DeferTimings = true;
        nds->ARM9.TimingsDirty = false;
        melonDS::Savestate st(const_cast<uint8_t*>(s.nds.data()), s.nds_len, false);
        nds->melonDS::NDS::DoSavestate(&st);  // (DSi.h declares its own without a body; NDS calls DoSavestateExtra)
        nds->ARM9.DeferTimings = false;
        if (st.Error) fatal("rollback: a saved state did not load");
        nds->ARM9ClockShift = s.arm9_shift;  // (see State::arm9_shift)
        nds->ARM9Timestamp = s.arm9_ts;
        nds->ARM9Target = s.arm9_target;
        if (nds->ARM9ClockShift != shift_before) nds->ARM9.UpdateRegionTimings(0x00000, 0x100000);
        else if (nds->ARM9.TimingsDirty) nds->ARM9.UpdateRegionTimings(nds->ARM9.TimingsDirtyStart, nds->ARM9.TimingsDirtyEnd);
        nds->ARM9.TimingsDirty = false;
    }
    // NTR_SCHED=native: adopt the deadlines and the armed mask the savestate just restored.
    // The registered bodies are not serialised and are not touched by this.
    if (sched_owner_) sched_owner_->pull_mirror();
    // NTR_LCD=native: adopt the LCD registers the savestate restored, including the delayed VCOUNT
    // write (next_vcount / vcount_override), which the old seed() never carried.
    if (lcd_native_) lcd_native_->pull_mirror();
    if (rtc_native_) rtc_native_->sync_from_nds();
    if (timer_native_) timer_native_->sync_from_nds();
    // NTR_IPC=native: adopt the IPCSYNC/IPCFIFOCNT/FIFO state the savestate restored.
    if (ipc_native_) ipc_native_->sync_from_nds();
    // The restore path: a load replaces WRAMCNT, the MBK registers and the CP15 TCM settings at
    // once, so the derived map is rebuilt from the restored registers and re-checked.
    if (mem_map_shadow_) mem_map_shadow_->after_load();
    if (dma_native_) dma_native_->sync_from_nds();
    // NTR_SPI=native: melonDS's SPI fields are the storage of record, so the model adopts whatever
    // the savestate restored (SPICNT plus all three devices' protocol state).
    if (spi_native_) spi_native_->sync_from_nds();
    if (trace) log("state load: melonDS %.2f ms\n", ms_since(t0));
    restore_fibers(fibers_, s.fibers);
    fibers_.resize(s.fibers.size());
    for (size_t i = 0; i < s.fibers.size(); i++) {
        const State::FiberState& o = s.fibers[i];
        GuestFiber& f = fibers_[i];
        f.fiber = o.fiber;
        f.start_pc = o.start_pc;
        f.alive = o.alive;
        f.saved = o.saved;
        f.lr_depth = o.lr_depth;
        if (o.lr_ring.empty()) f.lr_ring.reset();
        else {
            if (!f.lr_ring) f.lr_ring.reset(new u32[NTR_LR_RING]());
            std::memcpy(f.lr_ring.get(), o.lr_ring.data(), NTR_LR_RING * sizeof(u32));
        }
        if (o.fiber) fiber_load(o.fiber, o.image);
    }
    current_fiber_ = s.current_fiber;
    cpu = s.cpu;
    cpu.lr_ring = fibers_[current_fiber_].lr_ring ? fibers_[current_fiber_].lr_ring.get() : cpu.lr_ring;
    std::memcpy(bank_usr_, s.bank_usr, sizeof bank_usr_);
    std::memcpy(bank_fiq_, s.bank_fiq, sizeof bank_fiq_);
    std::memcpy(bank_svc_, s.bank_svc, sizeof bank_svc_);
    std::memcpy(bank_abt_, s.bank_abt, sizeof bank_abt_);
    std::memcpy(bank_irq_, s.bank_irq, sizeof bank_irq_);
    std::memcpy(bank_und_, s.bank_und, sizeof bank_und_);
    std::memcpy(fiq_usr_, s.fiq_usr, sizeof fiq_usr_);
    buttons_ = s.buttons;
    presses_ = s.presses;
    std::memcpy(&latch_, s.latch.data(), sizeof latch_);
    keys_read_ = s.keys_read;
    frames_unread_ = s.frames_unread;
    touch_x_ = s.touch_x;
    touch_y_ = s.touch_y;
    frames_ = s.frames;
    g_wrtrace_frame = frames_;
    map_pages();  // memory banking may differ (VRAM, WRAM)
    if (arm7_) arm7_->load(s.arm7);
    collect_retired_fibers();
    vnand::restore_save(s.vnand_save, s.vnand_dirty);
    vnand::restore_overlay(s.vnand_overlay);
    if (spu_shadow_ && !s.spu_shadow_state.empty()) spu_shadow_->load_state(s.spu_shadow_state.data(), s.spu_shadow_state.size());
    if (!s.spu_out_state.empty()) spu_out_.load_state(s.spu_out_state.data(), s.spu_out_state.size());
    state_restored_ = true;
    if (trace) log("state load: %.2f ms\n", ms_since(t0));
}

int RuntimeImpl::run() {
    root_fiber_ = fiber_init_thread();
    fibers_[0].fiber = fiber_create(1u << 20, &RuntimeImpl::fiber_main, this);
    current_fiber_ = 0;
    enter_fiber_lr_ring(0, 0);
    fiber_switch(root_fiber_, fibers_[0].fiber);
    fiber_destroy(root_fiber_);
    root_fiber_ = nullptr;
    if (spu_shadow_ && spu_mode_ == "compare") {
        int spu_rc = spu_shadow_->finish_compare();
        if (spu_rc != 0 && exit_code_ == 0) exit_code_ = spu_rc;
    }
    if (spu_mode_ == "native") {
        log("spu native: fallback frames=%llu (unsupported=%llu, empty mixer=%llu)\n",
            (unsigned long long)spu_native_fallback_frames_,
            (unsigned long long)spu_native_unsupported_frames_,
            (unsigned long long)spu_native_empty_frames_);
        // Falling back to melonDS audio is non-fatal for normal default playback. It only fails an
        // explicit evidence run: the user asked for native audio (NTR_SPU set) and did not opt into
        // accepting melonDS audio, so the WAV/audio identity evidence is invalid.
        const char* spu_env = std::getenv("NTR_SPU");
        const char* allow = std::getenv("NTR_SPU_ALLOW_FALLBACK");
        const bool explicit_spu = (spu_env != nullptr);
        const bool allow_fallback = (allow && std::strcmp(allow, "1") == 0);
        if (spu_native_fallback_frames_ != 0 && explicit_spu && !allow_fallback) {
            log("spu native: FAIL: fallback made WAV/audio identity evidence invalid; set NTR_SPU_ALLOW_FALLBACK=1 to accept melonDS audio\n");
            if (exit_code_ == 0) exit_code_ = 1;
        }
    }
    if (lcd_shadow_) {
        int lcd_rc = lcd_shadow_->finish_compare();
        if (lcd_rc != 0 && exit_code_ == 0) exit_code_ = lcd_rc;
    }
    if (lcd_native_) {
        log("lcd native: %llu scanline steps, %llu frames, %llu mirror violations\n",
            (unsigned long long)lcd_native_->scanlines(), (unsigned long long)lcd_native_->frames(),
            (unsigned long long)lcd_native_->mirror_violations());
        if (lcd_native_->mirror_violations() && exit_code_ == 0) exit_code_ = 1;
    }
    if (timer_shadow_) {
        int tmr_rc = timer_shadow_->finish_compare();
        if (tmr_rc != 0 && exit_code_ == 0) exit_code_ = tmr_rc;
    }
    if (ipc_shadow_) {
        int ipc_rc = ipc_shadow_->finish_compare();
        if (ipc_rc != 0 && exit_code_ == 0) exit_code_ = ipc_rc;
    }
    if (ipc_native_) {
        int ipcn_rc = ipc_native_->finish();
        if (ipcn_rc != 0 && exit_code_ == 0) exit_code_ = ipcn_rc;
    }
    if (mem_map_shadow_) {
        int mm_rc = mem_map_shadow_->finish_compare();
        if (mm_rc != 0 && exit_code_ == 0) exit_code_ = mm_rc;
    }
    if (dma_shadow_) {
        int dma_rc = dma_shadow_->finish_compare();
        if (dma_rc != 0 && exit_code_ == 0) exit_code_ = dma_rc;
    }
    if (dma_native_) {
        int dman_rc = dma_native_->finish();
        if (dman_rc != 0 && exit_code_ == 0) exit_code_ = dman_rc;
    }
    if (spi_shadow_) {
        int spi_rc = spi_shadow_->finish_compare();
        if (spi_rc != 0 && exit_code_ == 0) exit_code_ = spi_rc;
    }
    if (spi_native_) {
        int spin_rc = spi_native_->finish();
        if (spin_rc != 0 && exit_code_ == 0) exit_code_ = spin_rc;
    }

    if (rtc_shadow_) {
        int rtc_rc = rtc_shadow_->finish_compare();
        if (rtc_rc != 0 && exit_code_ == 0) exit_code_ = rtc_rc;
    }
    if (rtc_native_) {
        int rtcn_rc = rtc_native_->finish();
        if (rtcn_rc != 0 && exit_code_ == 0) exit_code_ = rtcn_rc;
    }
    if (aes_shadow_) {
        int aes_rc = aes_shadow_->finish_compare();
        if (aes_rc != 0 && exit_code_ == 0) exit_code_ = aes_rc;
    }
    if (sched_shadow_) {
        int sched_rc = sched_shadow_->finish_compare();
        if (sched_rc != 0 && exit_code_ == 0) exit_code_ = sched_rc;
    }
    if (timer_native_) {
        int tmrn_rc = timer_native_->finish();
        if (tmrn_rc != 0 && exit_code_ == 0) exit_code_ = tmrn_rc;
    }
    if (lcd_ledger_) {
        lcd_ledger_->finish();
    }
    if (sched_ledger_) {
        sched_ledger_->finish();
    }
    return exit_code_;
}

void RuntimeImpl::set_buttons(uint32_t held, uint32_t pressed) {
    buttons_ = held;
    presses_ |= pressed;
}

void RuntimeImpl::set_video(const VideoSettings& settings) {
    pending_video_ = settings;
    video_dirty_ = true;
}

void RuntimeImpl::set_fast_cart(bool on) {
    melonDS::Kq9eFastCart = on;  // (read when a transfer starts)
}

void RuntimeImpl::set_audio_gains(int music, int sfx, int low_health) {
    if (spu_shadow_) spu_shadow_->set_audio_gains(music, sfx, low_health);
    else {
        options.music_volume = std::clamp(music, 0, 100);
        options.sfx_volume = std::clamp(sfx, 0, 100);
        options.low_health_volume = std::clamp(low_health, 0, 100);
    }
}

// The ARM9 clock as melonDS's shift from the system clock (33 MHz): 1 is the DS's 67 MHz. Timestamps are converted as
// melonDS does when the DSi changes its clock.
void RuntimeImpl::apply_cpu_speed(int multiplier) {
    melonDS::NDS& n = *nds;
    const u32 shift = multiplier >= 4 ? 3 : multiplier >= 2 ? 2 : 1;
    if (shift == n.ARM9ClockShift) return;
    n.ARM9Timestamp = (n.ARM9Timestamp >> n.ARM9ClockShift) << shift;
    n.ARM9Target = (n.ARM9Target >> n.ARM9ClockShift) << shift;
    n.ARM9ClockShift = shift;
    n.ARM9.UpdateRegionTimings(0x00000, 0x100000);  // (the interpreter's memory timings, in ARM9 cycles)
    log("cpu: ARM9 at %d times the DS's clock\n", 1 << (shift - 1));
    cpu.cycles = int64_t(n.ARM9Timestamp);
    cpu.next_event = int64_t(n.ARM9Target);
}

// Switches melonDS's renderer (between frames). Falls back to OpenGL when the context lacks compute shaders, and to
// Software when there is no usable context at all.
void RuntimeImpl::apply_video(VideoSettings s) {
    melonDS::NDS& n = *nds;
    s.scale = std::clamp(s.scale, 1, 16);
    if ((s.renderer == Renderer::OpenGL || s.renderer == Renderer::Compute) && !glEnable) {
        log("video: no OpenGL context, using the software renderer\n");
        s.renderer = Renderer::Software;
    }
    if (s.renderer == Renderer::Compute && !GLAD_GL_VERSION_4_3) {
        log("video: OpenGL 4.3 is not available for the compute renderer, using OpenGL\n");
        s.renderer = Renderer::OpenGL;
    }
    // (The widescreen picture is made by the OpenGL and compute renderers only.)
    if (s.renderer != Renderer::OpenGL) s.wide_extra = 0;
    s.wide_extra = std::clamp(s.wide_extra, 0, 256);
    melonDS::Kq9eWideExtra = s.wide_extra;
    melonDS::Kq9eStableUV = s.stable_textures;
    melonDS::Kq9eSmoothTex = s.renderer == Renderer::OpenGL ? int(s.texture_smoothing) : 0;
    s.hud_scale = std::clamp(s.hud_scale, 50, 200);
    melonDS::Kq9eHudEdges = s.hud_edges && s.wide_extra;
    melonDS::Kq9eHudScale = s.hud_scale;
    // (A new width needs the renderer's textures made again: a new renderer does that.)
    if (!video_applied_ || s.renderer != video_.renderer || s.wide_extra != video_.wide_extra) {
        native2d_ = nullptr;
        native_check_active_ = false;
        if (s.renderer == Renderer::Software) {
            n.SetRenderer(std::make_unique<melonDS::SoftRenderer>(n));
        } else if (s.renderer == Renderer::Native2D) {
            const bool check = std::getenv("NTR_RENDER_CHECK") != nullptr;
            auto r = std::make_unique<Native2DRenderer>(n, check);
            native2d_ = r->native();
            native_check_active_ = check;
            native2d_->set_skip_draw(skip_draw_);
            n.SetRenderer(std::move(r));
        } else {
            n.SetRenderer(std::make_unique<melonDS::GLRenderer>(n, s.renderer == Renderer::Compute));
        }
        if ((s.renderer == Renderer::OpenGL || s.renderer == Renderer::Compute) &&
            !dynamic_cast<melonDS::GLRenderer*>(&n.GetRenderer())) {
            log("video: the %s renderer failed to start, using the software renderer\n", renderer_name(s.renderer));
            s.renderer = Renderer::Software;
        }
    }
    melonDS::RendererSettings rs{s.scale, s.threaded, s.hires_coordinates, s.better_polygons};
    n.GetRenderer().SetRenderSettings(rs);
    int current = 0, count = 0;
    while (n.GetRenderer().NeedsShaderCompile()) n.GetRenderer().ShaderCompileStep(current, count);
    if (s.renderer == Renderer::Software || s.renderer == Renderer::Native2D) s.scale = 1;
    s.display_rate = s.display_rate && s.interpolate && s.renderer != Renderer::Software && s.renderer != Renderer::Native2D;
    if (s.interpolate && !gx_) gx_ = std::make_unique<gx::Streams>(n.GPU.GPU3D);
    if (gx_) {
        gx_->interpolate = s.interpolate && !s.display_rate && !options.gx_check;
        gx_->display_rate = s.display_rate && !options.gx_check;
    }
    video_ = s;
    video_applied_ = true;
    log("video: %s renderer, %dx (%dx%d per screen)%s\n", renderer_name(s.renderer), s.scale, 256 * s.scale,
        192 * s.scale,
        s.display_rate  ? ", 3D interpolated to the display's refresh rate"
        : s.interpolate ? ", 3D interpolated to 60 fps"
                        : "");
}

unsigned RuntimeImpl::render_between(double x) {
    if (!gx_ || !gx_->display_rate) return 0;
    auto* gl = dynamic_cast<melonDS::GLRenderer*>(&nds->GetRenderer());
    if (!gl) return 0;
    if (!between_) between_ = std::make_unique<GlBetween>();
    return gx_->render_between(x, [&] { return between_->render(*gl); });
}

const char* renderer_name(Renderer r) {
    switch (r) {
    case Renderer::Software: return "software";
    case Renderer::OpenGL: return "OpenGL";
    case Renderer::Compute: return "compute";
    case Renderer::Native2D: return "native 2D";
    }
    return "?";
}
void RuntimeImpl::touch(int x, int y) {
    touch_x_ = std::clamp(x, 0, 255);
    touch_y_ = std::clamp(y, 0, 191);
}
void RuntimeImpl::release_touch() { touch_x_ = touch_y_ = -1; }

// ---------------------------------------------------------------------------------------------------------------
// Coprocessor

u32 RuntimeImpl::mrc(u32 cp, u32 op1, u32 crn, u32 crm, u32 op2) {
    if (cp != 15) fatal("mrc p%u", cp);
    return nds->ARM9.CP15Read((crn << 8) | (crm << 4) | op2);
}

void RuntimeImpl::mcr(u32 cp, u32 op1, u32 crn, u32 crm, u32 op2, u32 v) {
    if (cp != 15) fatal("mcr p%u", cp);
    const u32 id = (crn << 8) | (crm << 4) | op2;
    if (id == 0x704 || id == 0x782) {  // wait for interrupt
        halt();
        return;
    }
    nds->ARM9.CP15Write(id, v);
    if (id == 0x100 || id == 0x910 || id == 0x911) map_pages();
}

}  // namespace ntr

// ---------------------------------------------------------------------------------------------------------------
void ntr::RuntimeImpl::trace_enter(NtrCpu* c, u32 addr) {
    g_entries[g_entry_pos++ % 64] = {(current_token() - kFiberTokenBase) >> 2, addr, c->r[14], c->r[13]};
    note_entry(addr);
}

// C services called by recompiled code (ntr/recomp.h)

using namespace ntr;

extern "C" {

void ntr_trace_enter(NtrCpu* c, uint32_t addr) { core(c).trace_enter(c, addr); }

void ntr_sp_mismatch(NtrCpu* c, uint32_t fn, uint32_t entry_sp) {
    static std::set<uint32_t> seen;
    if (seen.insert(fn).second)
        std::fprintf(stderr, "[sp] %08x returned with sp %08x (entry %08x, %+d)\n", fn, c->r[13], entry_sp,
                     int(c->r[13] - entry_sp));
}

uint32_t ntr_read32_slow(NtrCpu* c, uint32_t a) { return core(c).bus_read32(a); }
uint32_t ntr_read16_slow(NtrCpu* c, uint32_t a) { return core(c).bus_read16(a); }
uint32_t ntr_read8_slow(NtrCpu* c, uint32_t a) { return core(c).bus_read8(a); }
void ntr_write32_slow(NtrCpu* c, uint32_t a, uint32_t v) {
    maybe_wrtrace(c, a, v, 4);
    core(c).bus_write32(a, v);
}
void ntr_write16_slow(NtrCpu* c, uint32_t a, uint32_t v) {
    maybe_wrtrace(c, a, v, 2);
    core(c).bus_write16(a, v);
}
void ntr_write8_slow(NtrCpu* c, uint32_t a, uint32_t v) {
    maybe_wrtrace(c, a, v, 1);
    core(c).bus_write8(a, v);
}

void ntr_call(NtrCpu* c, uint32_t target) { core(c).call(target); }
void ntr_jump(NtrCpu* c, uint32_t target, uint32_t from, uint32_t entry_lr) { core(c).jump(target, from, entry_lr); }
void ntr_swi(NtrCpu* c, uint32_t number, uint32_t pc) { core(c).swi(number, pc); }
void ntr_poll(NtrCpu* c) { core(c).poll(); }
uint32_t ntr_get_spsr(NtrCpu* c) { return *core(c).spsr_slot(); }
void ntr_set_cpsr(NtrCpu* c, uint32_t value, uint32_t mask) { core(c).set_cpsr(value, mask); }
void ntr_set_spsr(NtrCpu* c, uint32_t value, uint32_t mask) {
    uint32_t* s = core(c).spsr_slot();
    *s = (*s & ~mask) | (value & mask);
}
void ntr_exception_return(NtrCpu* c, uint32_t target) { core(c).exception_return(target); }
uint32_t ntr_get_user_reg(NtrCpu* c, uint32_t r) { return core(c).user_reg(r); }
void ntr_set_user_reg(NtrCpu* c, uint32_t r, uint32_t v) { core(c).set_user_reg(r, v); }
uint32_t ntr_mrc(NtrCpu* c, uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm, uint32_t op2) {
    return core(c).mrc(cp, op1, crn, crm, op2);
}
void ntr_mcr(NtrCpu* c, uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm, uint32_t op2, uint32_t v) {
    core(c).mcr(cp, op1, crn, crm, op2, v);
}
void ntr_undefined(NtrCpu* c, uint32_t pc, uint32_t opcode) {
    fatal("undefined instruction %08x at %08x (the compiled game module may be stale or built for a different ROM version)",
          opcode, pc);
}
void ntr_bad_jump(NtrCpu* c, uint32_t pc, uint32_t target) { fatal("jump table at %08x: unexpected target %08x", pc, target); }
void ntr_unimplemented(NtrCpu* c, uint32_t addr) {
    fatal("function %08x is not recompiled (DS Protect or a missing hook), lr %08x", addr, c->r[14]);
}

void ntr_fill_host_api(NtrHostApi* api) {
    *api = NtrHostApi{};
    api->abi = NTR_ABI_VERSION;
    api->size = sizeof(NtrHostApi);
#define NTR_FILL_SERVICE(ret, name, args) api->name = ntr_##name;
    NTR_RUNTIME_SERVICES(NTR_FILL_SERVICE)
#undef NTR_FILL_SERVICE
}

}  // extern "C"
