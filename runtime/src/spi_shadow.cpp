#include "spi_shadow.hpp"

#include <cstdio>

#include "SPI.h"
#include "runtime_internal.hpp"

namespace ntr {

namespace {
inline uint64_t fnv1a_u8(uint64_t h, uint8_t v) {
    h ^= v;
    h *= 1099511628211ull;
    return h;
}
inline uint64_t fnv1a_u64(uint64_t h, uint64_t v) {
    for (int i = 0; i < 8; i++) {
        h ^= (v >> (i * 8)) & 0xFFu;
        h *= 1099511628211ull;
    }
    return h;
}
const char* dev_name(uint8_t dev) {
    switch (dev) {
    case 0: return "PowerMan";
    case 1: return "Firmware";
    case 2: return "TSC";
    default: return "Unknown";
    }
}
}  // namespace

SpiShadow::SpiShadow(const uint64_t* frames, bool is_dsi, const uint8_t* fw_data, size_t fw_size)
    : frames_(frames), spi_(is_dsi) {
    if (fw_data && fw_size > 0) {
        spi_.set_firmware(fw_data, fw_size);
    }
}

SpiShadow::~SpiShadow() {
    detach();
}

void SpiShadow::detach() {
    if (detached_) return;
    if (melonDS::NtrSpi.ctx == this) {
        melonDS::NtrSpi.ctx = nullptr;
        melonDS::NtrSpi.read_cnt = nullptr;
        melonDS::NtrSpi.write_cnt = nullptr;
        melonDS::NtrSpi.read_data = nullptr;
        melonDS::NtrSpi.write_data = nullptr;
        melonDS::NtrSpi.transfer_done = nullptr;
    }
    detached_ = true;
}

void SpiShadow::set_touch_coords(uint16_t x, uint16_t y) {
    spi_.set_touch_coords(x, y);
}

void SpiShadow::set_battery_level_okay(bool okay) {
    spi_.set_battery_level_okay(okay);
}

void SpiShadow::fail_mismatch(const char* what, uint64_t shadow_val, uint64_t ref_val, const char* context) {
    mismatches_++;
    if (!have_first_mismatch_) {
        have_first_mismatch_ = true;
        const uint64_t frame = frames_ ? (*frames_ + 1) : 0;
        ntr::log("SPI shadow MISMATCH frame=%llu field=%s shadow=0x%llx melonds=0x%llx (%s)\n",
                 (unsigned long long)frame, what,
                 (unsigned long long)shadow_val, (unsigned long long)ref_val,
                 context ? context : "");
    }
}

void SpiShadow::check_state(const char* context, const melonDS::NtrSpiState* state) {
    if (!state) return;
    comparisons_++;

    if (spi_.cnt() != state->cnt) fail_mismatch("Cnt", spi_.cnt(), state->cnt, context);
    if (spi_.selected_dev() != state->selected_dev) fail_mismatch("SelectedDev", spi_.selected_dev(), state->selected_dev, context);
    if (spi_.busy() != state->busy) fail_mismatch("Busy", spi_.busy(), state->busy, context);
    if (spi_.enabled() != state->enabled) fail_mismatch("Enabled", spi_.enabled(), state->enabled, context);
    if (spi_.irq_enabled() != state->irq_enabled) fail_mismatch("IrqEnabled", spi_.irq_enabled(), state->irq_enabled, context);
    if (spi_.hold_cs() != state->hold_cs) fail_mismatch("HoldCS", spi_.hold_cs(), state->hold_cs, context);

    const uint8_t dev = spi_.selected_dev();
    if (dev < Spi::DevMax) {
        if (spi_.dev_data(dev) != state->dev_data) fail_mismatch("DevData", spi_.dev_data(dev), state->dev_data, context);
        if (spi_.dev_hold(dev) != state->dev_hold) fail_mismatch("DevHold", spi_.dev_hold(dev), state->dev_hold, context);
        if (spi_.dev_data_pos(dev) != state->dev_data_pos) fail_mismatch("DevDataPos", spi_.dev_data_pos(dev), state->dev_data_pos, context);
    }

    // FirmwareMem state
    const auto& fw = spi_.fw();
    if (fw.cur_cmd != state->fw_cur_cmd) fail_mismatch("FwCurCmd", fw.cur_cmd, state->fw_cur_cmd, context);
    if (fw.status_reg != state->fw_status_reg) fail_mismatch("FwStatusReg", fw.status_reg, state->fw_status_reg, context);
    if (fw.addr != state->fw_addr) fail_mismatch("FwAddr", fw.addr, state->fw_addr, context);

    // PowerMan state
    const auto& pm = spi_.pm();
    if (pm.index != state->pm_index) fail_mismatch("PmIndex", pm.index, state->pm_index, context);
    for (int i = 0; i < 8; i++) {
        if (pm.regs[i] != state->pm_regs[i]) fail_mismatch("PmReg", pm.regs[i], state->pm_regs[i], context);
        if (pm.reg_masks[i] != state->pm_masks[i]) fail_mismatch("PmMask", pm.reg_masks[i], state->pm_masks[i], context);
    }

    // TSC state (base fields shared by DS and DSi)
    const auto& tsc = spi_.tsc();
    if (tsc.control_byte != state->tsc_control_byte) fail_mismatch("TscControlByte", tsc.control_byte, state->tsc_control_byte, context);
    if (tsc.conv_result != state->tsc_conv_result) fail_mismatch("TscConvResult", tsc.conv_result, state->tsc_conv_result, context);
    if (tsc.touch_x != state->tsc_touch_x) fail_mismatch("TscTouchX", tsc.touch_x, state->tsc_touch_x, context);
    if (tsc.touch_y != state->tsc_touch_y) fail_mismatch("TscTouchY", tsc.touch_y, state->tsc_touch_y, context);
}

void SpiShadow::on_read_cnt(void* ctx, uint16_t val) {
    auto* self = static_cast<SpiShadow*>(ctx);
    if (!self) return;
    self->cnt_reads_++;
    if (val & Spi::kCntBusy) self->cnt_reads_busy_++;
    if (val != self->spi_.read_cnt()) {
        self->fail_mismatch("ReadCnt", self->spi_.read_cnt(), val, "read_cnt");
    }
    self->comparisons_++;
}

void SpiShadow::on_write_cnt(void* ctx, uint16_t val, const melonDS::NtrSpiState* state) {
    auto* self = static_cast<SpiShadow*>(ctx);
    if (!self) return;
    self->cnt_writes_++;
    if (val & Spi::kCnt16Bit) self->writes_16bit_++;
    const uint8_t target_dev = uint8_t((val >> Spi::kCntDevShift) & 0x3u);
    self->dev_cnt_writes_[target_dev]++;
    self->spi_.write_cnt(val);
    self->check_state("write_cnt", state);
}

void SpiShadow::on_read_data(void* ctx, uint8_t result, const melonDS::NtrSpiState* state) {
    auto* self = static_cast<SpiShadow*>(ctx);
    if (!self) return;
    self->data_reads_++;
    if (self->spi_.busy()) self->data_reads_busy_++;
    const uint8_t shadow_res = self->spi_.read_data();
    if (shadow_res != result) {
        self->fail_mismatch("ReadData", shadow_res, result, "read_data");
    }
    self->check_state("read_data", state);
}

void SpiShadow::on_write_data(void* ctx, uint8_t val, bool started, uint32_t delay_cycles,
                              uint64_t timestamp, const melonDS::NtrSpiState* state) {
    auto* self = static_cast<SpiShadow*>(ctx);
    if (!self) return;
    const bool prev_hold = self->spi_.fw().hold;
    auto r = self->spi_.write_data(val, timestamp);
    if (r.started != started) {
        self->fail_mismatch("WriteStarted", r.started, started, "write_data");
    }
    if (!r.started) {
        self->ignored_writes_++;
        self->check_state("write_data_ignored", state);
        return;
    }

    if (!self->prev_busy_ && self->spi_.busy()) self->busy_0_to_1_++;
    self->prev_busy_ = self->spi_.busy();

    self->transfers_++;
    self->dev_transfers_[r.device]++;
    if (self->spi_.irq_enabled()) {
        self->irq_en_transfers_++;
        self->dev_irq_en_[r.device]++;
    }
    if (r.device == Spi::DevFirmwareMem && !prev_hold) {
        self->fw_cmd_counts_[val]++;
    }
    if (r.delay_cycles != delay_cycles) {
        self->fail_mismatch("DelayCycles", r.delay_cycles, delay_cycles, "write_data");
    }
    self->have_pending_xfer_ = true;
    self->expected_done_ts_ = r.done_timestamp;
    self->xfer_hash_ = fnv1a_u8(fnv1a_u8(fnv1a_u8(self->xfer_hash_, r.device), val), r.out_data);
    self->check_state("write_data", state);
}

void SpiShadow::on_transfer_done(void* ctx, uint64_t timestamp, bool irq_raised, const melonDS::NtrSpiState* state) {
    auto* self = static_cast<SpiShadow*>(ctx);
    if (!self) return;
    auto c = self->spi_.transfer_done(timestamp);
    if (self->prev_busy_ && !self->spi_.busy()) self->busy_1_to_0_++;
    self->prev_busy_ = self->spi_.busy();

    self->completions_++;
    if (self->have_pending_xfer_) {
        if (timestamp < self->expected_done_ts_) {
            self->fail_mismatch("CompletionEarly", self->expected_done_ts_, timestamp, "transfer_done");
        } else {
            const uint64_t late = timestamp - self->expected_done_ts_;
            self->total_lateness_ += late;
            if (late > self->max_lateness_) self->max_lateness_ = late;
        }
        self->have_pending_xfer_ = false;
    }
    if (c.irq_raised != irq_raised) {
        self->fail_mismatch("IrqRaised", c.irq_raised, irq_raised, "transfer_done");
    }
    if (irq_raised) {
        self->irqs_++;
        self->xfer_hash_ = fnv1a_u64(self->xfer_hash_, timestamp);
    }
    self->check_state("transfer_done", state);
}

int SpiShadow::finish_compare() {
    detach();
    if (reported_) {
        return (mismatches_ == 0 && comparisons_ > 0) ? 0 : 1;
    }
    reported_ = true;

    const char* reason = nullptr;
    if (mismatches_ > 0) reason = "mismatch";
    else if (comparisons_ == 0) reason = "zero comparisons";

    const double mean_late = completions_ ? (double(total_lateness_) / double(completions_)) : 0.0;
    if (reason) {
        ntr::log("SPI shadow finish_compare: FAIL (%s): comparisons=%llu transfers=%llu completions=%llu "
                 "irqs=%llu mismatches=%llu\n",
                 reason,
                 (unsigned long long)comparisons_,
                 (unsigned long long)transfers_,
                 (unsigned long long)completions_,
                 (unsigned long long)irqs_,
                 (unsigned long long)mismatches_);
        return 1;
    }

    ntr::log("SPI shadow finish_compare: PASS: comparisons=%llu transfers=%llu ignored=%llu completions=%llu "
             "irqs=%llu irq_en_xfers=%llu writes_16bit=%llu busy_0to1=%llu busy_1to0=%llu "
             "cnt_reads=%llu cnt_reads_busy=%llu data_reads=%llu data_reads_busy=%llu "
             "cnt_writes=%llu mean_late=%.2f max_late=%llu xfer_hash=%016llx mismatches=0\n",
             (unsigned long long)comparisons_,
             (unsigned long long)transfers_,
             (unsigned long long)ignored_writes_,
             (unsigned long long)completions_,
             (unsigned long long)irqs_,
             (unsigned long long)irq_en_transfers_,
             (unsigned long long)writes_16bit_,
             (unsigned long long)busy_0_to_1_,
             (unsigned long long)busy_1_to_0_,
             (unsigned long long)cnt_reads_,
             (unsigned long long)cnt_reads_busy_,
             (unsigned long long)data_reads_,
             (unsigned long long)data_reads_busy_,
             (unsigned long long)cnt_writes_,
             mean_late,
             (unsigned long long)max_lateness_,
             (unsigned long long)xfer_hash_);
    // The same four counters NTR_SPI=native reports, so the A/B is on identical numbers: here they
    // are melonDS's real workload, and in native mode they must all be zero.
    {
        const melonDS::NtrSpiTap& tap = melonDS::NtrSpi;
        ntr::log("  melonDS path: write_cnt=%llu write_data=%llu read_data=%llu transfer_done=%llu\n",
                 (unsigned long long)tap.melonds_write_cnt_calls,
                 (unsigned long long)tap.melonds_write_data_calls,
                 (unsigned long long)tap.melonds_read_data_calls,
                 (unsigned long long)tap.melonds_transfer_done_calls);
    }
    for (uint8_t d = 0; d < 4; d++) {
        ntr::log("  dev%u (%s): transfers=%llu irq_en_xfers=%llu cnt_writes=%llu\n",
                 d, dev_name(d),
                 (unsigned long long)dev_transfers_[d],
                 (unsigned long long)dev_irq_en_[d],
                 (unsigned long long)dev_cnt_writes_[d]);
    }
    char fwbuf[256] = "";
    int pos = 0;
    for (int cmd = 0; cmd < 256; cmd++) {
        if (fw_cmd_counts_[cmd] > 0 && pos < int(sizeof(fwbuf)) - 24) {
            pos += std::snprintf(fwbuf + pos, sizeof(fwbuf) - size_t(pos),
                                 "%s0x%02X:%llu", pos ? " " : "", cmd,
                                 (unsigned long long)fw_cmd_counts_[cmd]);
        }
    }
    ntr::log("  fw_cmds: %s (is_dsi=%d fw_size=%zu)\n",
             pos ? fwbuf : "(none)", spi_.is_dsi() ? 1 : 0, spi_.firmware().size());
    return 0;
}


// ---------------------------------------------------------------------------------------------
// NTR_SPI=native

SpiNative::SpiNative(melonDS::NDS* nds, bool is_dsi, const uint8_t* fw_data, size_t fw_size)
    : nds_(nds), spi_(is_dsi) {
    if (fw_data && fw_size) spi_.set_firmware(fw_data, fw_size);
}

SpiNative::~SpiNative() {
    detach();
}

void SpiNative::detach() {
    if (detached_) return;
    detached_ = true;
    melonDS::NtrSpiTap& tap = melonDS::NtrSpi;
    if (tap.ctx == this) {
        tap.native = false;
        tap.ctx = nullptr;
        tap.native_write_cnt = nullptr;
        tap.native_write_data = nullptr;
        tap.native_read_data = nullptr;
        tap.native_transfer_done = nullptr;
        tap.native_reset = nullptr;
    }
}

// Adopt melonDS's fields: at attach (so the devices' own Reset() values are picked up) and after
// every savestate load.
void SpiNative::sync_from_nds() {
    melonDS::NtrSpiFullState s {};
    nds_->SPI.NtrLoadNativeState(s);

    Spi::FirmwareState fw;
    fw.hold = s.fw_hold;
    fw.data_pos = s.fw_data_pos;
    fw.data = s.fw_data;
    fw.cur_cmd = s.fw_cur_cmd;
    fw.status_reg = s.fw_status_reg;
    fw.addr = s.fw_addr;

    Spi::PowerManState pm;
    pm.hold = s.pm_hold;
    pm.data_pos = s.pm_data_pos;
    pm.data = s.pm_data;
    pm.index = s.pm_index;
    for (size_t i = 0; i < pm.regs.size(); i++) pm.regs[i] = s.pm_regs[i];
    for (size_t i = 0; i < pm.reg_masks.size(); i++) pm.reg_masks[i] = s.pm_masks[i];

    Spi::TscState tsc;
    tsc.hold = s.tsc_hold;
    tsc.data_pos = s.tsc_data_pos;
    tsc.data = s.tsc_data;
    tsc.control_byte = s.tsc_control_byte;
    tsc.conv_result = s.tsc_conv_result;
    tsc.tsc_mode = s.tsc_mode;
    tsc.bank = s.tsc_bank;
    tsc.index = s.tsc_index;
    for (size_t i = 0; i < tsc.bank3_regs.size(); i++) tsc.bank3_regs[i] = s.tsc_bank3_regs[i];

    spi_.load_state(s.cnt, fw, pm, tsc);
}

void SpiNative::write_through() {
    melonDS::NtrSpiFullState s {};
    s.cnt = spi_.cnt();

    const Spi::FirmwareState& fw = spi_.fw();
    s.fw_hold = fw.hold;
    s.fw_cur_cmd = fw.cur_cmd;
    s.fw_data_pos = fw.data_pos;
    s.fw_data = fw.data;
    s.fw_status_reg = fw.status_reg;
    s.fw_addr = fw.addr;

    const Spi::PowerManState& pm = spi_.pm();
    s.pm_hold = pm.hold;
    s.pm_data_pos = pm.data_pos;
    s.pm_index = pm.index;
    s.pm_data = pm.data;
    for (size_t i = 0; i < pm.regs.size(); i++) s.pm_regs[i] = pm.regs[i];
    for (size_t i = 0; i < pm.reg_masks.size(); i++) s.pm_masks[i] = pm.reg_masks[i];

    const Spi::TscState& tsc = spi_.tsc();
    s.tsc_hold = tsc.hold;
    s.tsc_data_pos = tsc.data_pos;
    s.tsc_data = tsc.data;
    s.tsc_control_byte = tsc.control_byte;
    s.tsc_conv_result = tsc.conv_result;
    s.tsc_mode = tsc.tsc_mode;
    s.tsc_bank = tsc.bank;
    s.tsc_index = tsc.index;
    for (size_t i = 0; i < tsc.bank3_regs.size(); i++) s.tsc_bank3_regs[i] = tsc.bank3_regs[i];

    nds_->SPI.NtrStoreNativeState(s);
}

void SpiNative::set_touch_coords(uint16_t x, uint16_t y) {
    // Raw screen coordinates, exactly as the shadow is fed them. NOT pulled out of melonDS's TSC:
    // TSC::SetTouchCoords and Spi::set_touch_coords both apply the <<4 ADC scaling, so taking
    // melonDS's transformed TouchX/TouchY would shift twice. melonDS's own SetTouchCoords still
    // runs for its KeyInput pen-down side effect, which stays its business.
    spi_.set_touch_coords(x, y);
}

// A mic conversion reads melonDS's Mic at exactly the point melonDS's TSC would, so the sample
// stream advances identically. Untested on this game: it uses no mic (0 conversions measured).
void SpiNative::pull_inputs(uint8_t val) {
    const bool tsc_selected = spi_.selected_dev() == Spi::DevTsc;
    const bool first_byte = spi_.dev_data_pos(Spi::DevTsc) == 0;
    if (tsc_selected && first_byte && (val & 0x80u) && (val & 0x70u) == 0x60u) {
        nds_->Mic.Start(melonDS::Mic_NDS);
        spi_.set_last_mic_sample(int16_t(nds_->Mic.ReadSample()));
        mic_conversions_++;
    }
}

void SpiNative::on_write_cnt(void* ctx, uint16_t val) {
    auto* self = static_cast<SpiNative*>(ctx);
    self->spi_.write_cnt(val);
    self->cnt_writes_++;
    self->write_through();
}

void SpiNative::on_write_data(void* ctx, uint8_t val, uint64_t timestamp) {
    auto* self = static_cast<SpiNative*>(ctx);
    self->pull_inputs(val);
    const bool busy_before = self->spi_.busy();
    const Spi::TransferResult r = self->spi_.write_data(val, timestamp);
    if (!busy_before && self->spi_.busy()) self->busy_0_to_1_++;
    if (r.started) {
        self->transfers_++;
        if (r.device < 4) self->dev_transfers_[r.device]++;
        self->nds_->ScheduleEvent(melonDS::Event_SPITransfer, false, int32_t(r.delay_cycles), 0, 0);
    }
    self->write_through();
}

uint8_t SpiNative::on_read_data(void* ctx) {
    auto* self = static_cast<SpiNative*>(ctx);
    self->data_reads_++;
    return self->spi_.read_data();
}

void SpiNative::on_transfer_done(void* ctx, uint64_t timestamp) {
    auto* self = static_cast<SpiNative*>(ctx);
    const bool busy_before = self->spi_.busy();
    const Spi::CompletionResult r = self->spi_.transfer_done(timestamp);
    if (busy_before && !self->spi_.busy()) self->busy_1_to_0_++;
    self->completions_++;
    if (r.irq_raised) {
        self->nds_->SetIRQ(1, melonDS::IRQ_SPI);
        self->irqs_++;
    }
    self->write_through();
}

void SpiNative::on_reset(void* ctx) {
    static_cast<SpiNative*>(ctx)->sync_from_nds();
}

int SpiNative::finish() {
    detach();
    if (reported_) return 0;
    reported_ = true;
    const melonDS::NtrSpiTap& tap = melonDS::NtrSpi;
    log("spi native: %llu cnt writes, %llu transfers (fw=%llu pm=%llu tsc=%llu), %llu completions, "
        "%llu data reads, %llu IRQs, %llu mic conversions | melonDS path: write_cnt=%llu "
        "write_data=%llu read_data=%llu transfer_done=%llu\n",
        (unsigned long long)cnt_writes_, (unsigned long long)transfers_,
        (unsigned long long)dev_transfers_[Spi::DevFirmwareMem],
        (unsigned long long)dev_transfers_[Spi::DevPowerMan],
        (unsigned long long)dev_transfers_[Spi::DevTsc],
        (unsigned long long)completions_, (unsigned long long)data_reads_,
        (unsigned long long)irqs_, (unsigned long long)mic_conversions_,
        (unsigned long long)tap.melonds_write_cnt_calls,
        (unsigned long long)tap.melonds_write_data_calls,
        (unsigned long long)tap.melonds_read_data_calls,
        (unsigned long long)tap.melonds_transfer_done_calls);
    // Final device state, for comparison against the shadow's view of melonDS.
    log("spi native: busy_0to1=%llu busy_1to0=%llu | final cnt=%04x fw{cmd=%02x status=%02x "
        "addr=%06x pos=%u hold=%d} tsc{ctrl=%02x conv=%04x x=%04x y=%04x} pm{idx=%02x reg0=%02x}\n",
        (unsigned long long)busy_0_to_1_, (unsigned long long)busy_1_to_0_, spi_.cnt(),
        spi_.fw().cur_cmd, spi_.fw().status_reg, spi_.fw().addr, spi_.fw().data_pos,
        spi_.fw().hold ? 1 : 0, spi_.tsc().control_byte, spi_.tsc().conv_result,
        spi_.tsc().touch_x, spi_.tsc().touch_y, spi_.pm().index, spi_.pm().regs[0]);
    // The same contract as RtcNative, IpcNative and TimerNative (see DmaNative::finish).
    const uint64_t m = tap.melonds_write_cnt_calls + tap.melonds_write_data_calls +
                       tap.melonds_read_data_calls + tap.melonds_transfer_done_calls;
    if (m != 0) {
        log("spi native: FAIL (melonDS's SPI path ran: write_cnt=%llu write_data=%llu read_data=%llu "
            "transfer_done=%llu)\n",
            (unsigned long long)tap.melonds_write_cnt_calls,
            (unsigned long long)tap.melonds_write_data_calls,
            (unsigned long long)tap.melonds_read_data_calls,
            (unsigned long long)tap.melonds_transfer_done_calls);
        return 1;
    }
    return 0;
}

}  // namespace ntr

