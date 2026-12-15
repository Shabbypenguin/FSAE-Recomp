#include "spi.hpp"

#include <cstring>

namespace ntr {

Spi::Spi(bool is_dsi) : is_dsi_(is_dsi) {
    reset();
}

uint16_t Spi::crc16(const uint8_t* data, uint32_t len, uint32_t start) {
    constexpr uint16_t blarg[8] = {0xC0C1, 0xC181, 0xC301, 0xC601, 0xCC01, 0xD801, 0xF001, 0xA001};

    for (uint32_t i = 0; i < len; i++) {
        start ^= data[i];
        for (int j = 0; j < 8; j++) {
            if (start & 0x1u) {
                start >>= 1;
                start ^= uint32_t(blarg[j] << (7 - j));
            } else {
                start >>= 1;
            }
        }
    }
    return uint16_t(start & 0xFFFFu);
}

void Spi::set_firmware(const uint8_t* data, size_t size) {
    if (!data || size == 0) {
        fw_data_.clear();
        fw_mask_ = 0;
        return;
    }
    fw_data_.assign(data, data + size);
    // Compute mask matching melonDS Firmware::Mask() (size is a power of two; round down if not).
    uint32_t m = uint32_t(size);
    uint32_t pow2 = 1u;
    while ((pow2 << 1) != 0 && (pow2 << 1) <= m) pow2 <<= 1;
    fw_mask_ = pow2 - 1u;
}

void Spi::reset() {
    cnt_ = 0;
    power_off_requested_ = false;

    // FirmwareMem::Reset() (without mutating fw_data_: caller passes the edited image).
    fw_ = {};

    // PowerMan::Reset()
    pm_ = {};
    pm_.regs[4] = 0x40;
    pm_.reg_masks[0] = 0x7F;
    pm_.reg_masks[1] = 0x00;
    pm_.reg_masks[2] = 0x01;
    pm_.reg_masks[3] = 0x03;
    pm_.reg_masks[4] = 0x0F;

    // TSC::Reset() + DSi_TSC::Reset()
    tsc_ = {};
    if (is_dsi_) {
        tsc_.bank3_regs[0x02] = 0x18;
        tsc_.bank3_regs[0x03] = 0x87;
        tsc_.bank3_regs[0x04] = 0x22;
        tsc_.bank3_regs[0x05] = 0x04;
        tsc_.bank3_regs[0x06] = 0x20;
        tsc_.bank3_regs[0x09] = 0x40;
        tsc_.bank3_regs[0x0E] = 0xAD;
        tsc_.bank3_regs[0x0F] = 0xA0;
        tsc_.bank3_regs[0x10] = 0x88;
        tsc_.bank3_regs[0x11] = 0x81;
        tsc_.tsc_mode = 0x01;
    }
}

void Spi::set_battery_level_okay(bool okay) {
    pm_.regs[1] = okay ? 0x00 : 0x01;
}

void Spi::set_touch_coords(uint16_t x, uint16_t y) {
    if (!is_dsi_ || tsc_.tsc_mode == 0x00) {
        tsc_.touch_x = x;
        tsc_.touch_y = y;
        if (y == 0xFFF) return;
        tsc_.touch_x <<= 4;
        tsc_.touch_y <<= 4;
        return;
    }

    tsc_.touch_x = x;
    tsc_.touch_y = y;
    const uint8_t oldpress = tsc_.bank3_regs[0x0E] & 0x01u;
    if (y == 0xFFF) {
        tsc_.touch_x = 0x7000;
        tsc_.touch_y = 0x7000;
        tsc_.bank3_regs[0x09] = 0x40;
        tsc_.bank3_regs[0x0E] |= 0x01u;
    } else {
        tsc_.touch_x <<= 4;
        tsc_.touch_y <<= 4;
        tsc_.bank3_regs[0x09] = 0x80;
        tsc_.bank3_regs[0x0E] &= uint8_t(~0x01u);
    }
    if (oldpress ^ (tsc_.bank3_regs[0x0E] & 0x01u)) {
        tsc_.touch_x |= 0x8000u;
        tsc_.touch_y |= 0x8000u;
    }
}

void Spi::write_cnt(uint16_t val) {
    if ((cnt_ & kCntEnable) && !(val & kCntEnable)) {
        const uint8_t dev = selected_dev();
        if (dev < DevMax) release_device(dev);
    }
    cnt_ = uint16_t((cnt_ & kCntBusy) | (val & kCntWriteMask));
}

uint8_t Spi::read_data() const {
    if (!(cnt_ & kCntEnable)) return 0;
    if (cnt_ & kCntBusy) return 0;
    const uint8_t dev = selected_dev();
    return dev < DevMax ? dev_data(dev) : 0;
}

Spi::TransferResult Spi::write_data(uint8_t val, uint64_t timestamp) {
    TransferResult r {};
    r.enabled = (cnt_ & kCntEnable) != 0;
    r.busy_before = (cnt_ & kCntBusy) != 0;
    r.device = selected_dev();
    if (!r.enabled || r.busy_before) return r;

    cnt_ |= kCntBusy;
    if (r.device < DevMax) {
        switch (r.device) {
        case DevPowerMan: pm_write(val); break;
        case DevFirmwareMem: fw_write(val); break;
        case DevTsc: tsc_write(val); break;
        default: break;
        }
        r.out_data = dev_data(r.device);
        if (!(cnt_ & kCntHoldCs)) {
            release_device(r.device);
        }
    }

    r.started = true;
    r.delay_cycles = transfer_delay_cycles(cnt_);
    r.done_timestamp = timestamp + r.delay_cycles;
    return r;
}

Spi::CompletionResult Spi::transfer_done(uint64_t timestamp) {
    cnt_ &= uint16_t(~kCntBusy);
    CompletionResult r {};
    r.timestamp = timestamp;
    r.irq_raised = (cnt_ & kCntIrqEn) != 0;
    return r;
}

void Spi::release_device(uint8_t dev) {
    switch (dev) {
    case DevPowerMan: pm_release(); break;
    case DevFirmwareMem: fw_release(); break;
    case DevTsc: tsc_release(); break;
    default: break;
    }
}

void Spi::fw_write(uint8_t val) {
    if (!fw_.hold) {
        fw_.cur_cmd = val;
        fw_.hold = true;
        fw_.data = 0;
        fw_.data_pos = 1;
        fw_.addr = 0;

        switch (fw_.cur_cmd) {
        case 0x04:  // write disable
            fw_.status_reg &= uint8_t(~(1u << 1));
            fw_.data = 0;
            break;
        case 0x06:  // write enable
            fw_.status_reg |= uint8_t(1u << 1);
            fw_.data = 0;
            break;
        default:
            break;
        }
        return;
    }

    switch (fw_.cur_cmd) {
    case 0x03:  // read
        if (fw_.data_pos < 4) {
            fw_.addr = (fw_.addr << 8) | val;
            fw_.data = 0;
        } else {
            fw_.data = fw_data_.empty() ? 0 : fw_data_[fw_.addr & fw_mask_];
            fw_.addr++;
        }
        fw_.data_pos++;
        break;

    case 0x05:  // read status reg
        fw_.data = fw_.status_reg;
        break;

    case 0x0A:  // write
        if (fw_.data_pos < 4) {
            fw_.addr = (fw_.addr << 8) | val;
            fw_.data = 0;
        } else {
            if (!fw_data_.empty()) {
                fw_data_[fw_.addr & fw_mask_] = val;
            }
            fw_.data = val;
            fw_.addr++;
        }
        fw_.data_pos++;
        break;

    case 0x9F:  // read JEDEC ID
        switch (fw_.data_pos) {
        case 1: fw_.data = 0x20; break;
        case 2: fw_.data = 0x40; break;
        case 3: fw_.data = 0x12; break;
        default: fw_.data = 0; break;
        }
        fw_.data_pos++;
        break;

    default:
        fw_.data = 0xFF;
        break;
    }
}

void Spi::fw_release() {
    fw_.hold = false;
    fw_.data_pos = 0;
    fw_.cur_cmd = 0;
}

void Spi::pm_write(uint8_t val) {
    if (!pm_.hold) {
        pm_.index = val;
        pm_.hold = true;
        pm_.data = 0;
        pm_.data_pos = 1;
        return;
    }

    if (pm_.data_pos == 1) {
        const uint32_t regid = pm_.index & 0x07u;
        if (pm_.index & 0x80u) {
            pm_.data = pm_.regs[regid];
        } else {
            pm_.regs[regid] = uint8_t((pm_.regs[regid] & ~pm_.reg_masks[regid]) | (val & pm_.reg_masks[regid]));
            if (regid == 0 && (val & 0x40u)) {
                power_off_requested_ = true;
            }
        }
    } else {
        pm_.data = 0;
    }
}

void Spi::pm_release() {
    pm_.hold = false;
    pm_.data_pos = 0;
}

void Spi::tsc_write_ds(uint8_t val) {
    if (tsc_.data_pos == 1)
        tsc_.data = uint8_t((tsc_.conv_result >> 5) & 0x7Fu);
    else if (tsc_.data_pos == 2)
        tsc_.data = uint8_t((tsc_.conv_result << 3) & 0xFFu);
    else
        tsc_.data = 0;

    if (val & 0x80u) {
        tsc_.control_byte = val;
        tsc_.data_pos = 1;

        switch (tsc_.control_byte & 0x70u) {
        case 0x10: tsc_.conv_result = tsc_.touch_y; break;
        case 0x50: tsc_.conv_result = tsc_.touch_x; break;
        case 0x60: {
            uint16_t sample = uint16_t(last_mic_sample_);
            sample ^= 0x8000u;
            tsc_.conv_result = uint16_t(sample >> 4);
            break;
        }
        default: tsc_.conv_result = 0xFFF; break;
        }

        if (tsc_.control_byte & 0x08u) {
            tsc_.conv_result &= 0x0FF0u;
        }
    } else {
        tsc_.data_pos++;
    }
}

void Spi::tsc_write(uint8_t val) {
    if (!is_dsi_ || tsc_.tsc_mode == 0x00) {
        tsc_write_ds(val);
        return;
    }

    if (tsc_.data_pos == 0) {
        tsc_.index = val;
    } else {
        const uint8_t id = uint8_t(tsc_.index >> 1);
        if (id == 0) {
            if (tsc_.index & 0x01u) tsc_.data = tsc_.bank;
            else tsc_.bank = val;
        } else if (tsc_.bank == 0x03) {
            if (tsc_.index & 0x01u) {
                tsc_.data = tsc_.bank3_regs[id];
            } else if (id == 0x0D || id == 0x0E) {
                tsc_.bank3_regs[id] = uint8_t((tsc_.bank3_regs[id] & 0x03u) | (val & 0xFCu));
            }
        } else if ((tsc_.bank == 0xFC) && (tsc_.index & 0x01u)) {
            if (id < 0x0B) {
                if (id & 0x01u) tsc_.data = uint8_t(tsc_.touch_x >> 8);
                else tsc_.data = uint8_t(tsc_.touch_x & 0xFFu);
                tsc_.touch_x &= 0x7FFFu;
            } else if (id < 0x15) {
                if (id & 0x01u) tsc_.data = uint8_t(tsc_.touch_y >> 8);
                else tsc_.data = uint8_t(tsc_.touch_y & 0xFFu);
                tsc_.touch_y &= 0x7FFFu;
            } else {
                tsc_.data = 0;
            }
        } else if (tsc_.bank == 0xFF && id == 0x05) {
            if (tsc_.index & 0x01u) {
                tsc_.data = tsc_.tsc_mode;
            } else {
                tsc_.tsc_mode = val;
                if (tsc_.tsc_mode == 0x00) {
                    tsc_.data_pos = 0;
                    return;
                }
            }
        }
        tsc_.index = uint8_t(tsc_.index + 2u);
    }

    tsc_.data_pos++;
}

void Spi::tsc_release() {
    if (!is_dsi_ || tsc_.tsc_mode == 0x00) {
        tsc_.hold = false;
        tsc_.data_pos = 0;
        return;
    }
    tsc_.data_pos = 0;
}

void Spi::load_state(uint16_t cnt, const FirmwareState& fw, const PowerManState& pm,
                     const TscState& tsc) {
    cnt_ = cnt;
    fw_ = fw;
    pm_ = pm;
    // touch_x/touch_y are host input, not emulated state, so a restore must not clobber them.
    const uint16_t keep_x = tsc_.touch_x;
    const uint16_t keep_y = tsc_.touch_y;
    tsc_ = tsc;
    tsc_.touch_x = keep_x;
    tsc_.touch_y = keep_y;
}

uint8_t Spi::dev_data(uint8_t dev) const {
    switch (dev) {
    case DevPowerMan: return pm_.data;
    case DevFirmwareMem: return fw_.data;
    case DevTsc: return tsc_.data;
    default: return 0;
    }
}

bool Spi::dev_hold(uint8_t dev) const {
    switch (dev) {
    case DevPowerMan: return pm_.hold;
    case DevFirmwareMem: return fw_.hold;
    case DevTsc: return tsc_.hold;
    default: return false;
    }
}

uint32_t Spi::dev_data_pos(uint8_t dev) const {
    switch (dev) {
    case DevPowerMan: return pm_.data_pos;
    case DevFirmwareMem: return fw_.data_pos;
    case DevTsc: return tsc_.data_pos;
    default: return 0;
    }
}

}  // namespace ntr
