#include "rtc.hpp"
#include "diag.hpp"

#include <cstring>

namespace ntr {

void Rtc::seed(uint16_t io, uint8_t input, uint32_t input_bit, uint32_t input_pos,
               const uint8_t* output, uint32_t output_bit, uint32_t output_pos,
               uint8_t cur_cmd,
               const void* state, uint32_t state_size,
               int32_t timer_error, uint32_t clock_count) {
    io_ = io;
    input_ = input;
    input_bit_ = input_bit;
    input_pos_ = input_pos;
    std::memset(output_, 0, sizeof(output_));
    if (output) {
        std::memcpy(output_, output, sizeof(output_));
    }
    output_bit_ = output_bit;
    output_pos_ = output_pos;
    cur_cmd_ = cur_cmd;
    std::memset(&state_, 0, sizeof(state_));
    if (state) {
        if (state_size != sizeof(state_)) {
            ntr::fatal("RTC::seed: state size mismatch (%u vs %u); vendored RTC StateData layout changed",
                       (unsigned)state_size, (unsigned)sizeof(state_));
        }
        std::memcpy(&state_, state, sizeof(state_));
    }
    timer_error_ = timer_error;
    clock_count_ = clock_count;
}

void Rtc::reset() {
    reset_state();
    // match melonDS constructor: indicate the power was off
    state_.StatusReg1 = 0x80 | (1 << 1);

    // match melonDS RTC::Reset()
    io_ = 0;
    input_ = 0;
    input_bit_ = 0;
    input_pos_ = 0;

    std::memset(output_, 0, sizeof(output_));
    output_bit_ = 0;
    output_pos_ = 0;

    cur_cmd_ = 0;

    clock_count_ = 0;
    schedule_timer(true);
}

int32_t Rtc::reset_runtime() {
    // mirrors melonDS::RTC::Reset() (does not touch State)
    io_ = 0;
    input_ = 0;
    input_bit_ = 0;
    input_pos_ = 0;

    std::memset(output_, 0, sizeof(output_));
    output_bit_ = 0;
    output_pos_ = 0;

    cur_cmd_ = 0;

    clock_count_ = 0;
    return schedule_timer(true);
}

void Rtc::reset_state() {
    std::memset(&state_, 0, sizeof(state_));
    state_.DateTime[1] = 1;
    state_.DateTime[2] = 1;
}

uint8_t Rtc::bcd(uint8_t val) const {
    return (val % 10) | ((val / 10) << 4);
}

uint8_t Rtc::from_bcd(uint8_t val) const {
    return (val & 0xF) + ((val >> 4) * 10);
}

uint8_t Rtc::bcd_increment(uint8_t val) const {
    val++;
    if ((val & 0x0F) >= 0x0A)
        val += 0x06;
    if ((val & 0xF0) >= 0xA0)
        val += 0x60;
    return val;
}

uint8_t Rtc::bcd_sanitize(uint8_t val, uint8_t vmin, uint8_t vmax) const {
    if (val < vmin || val > vmax)
        val = vmin;
    else if ((val & 0x0F) >= 0x0A)
        val = vmin;
    else if ((val & 0xF0) >= 0xA0)
        val = vmin;

    return val;
}

void Rtc::set_irq(uint8_t irq, uint16_t rcnt, uint64_t timestamp, std::vector<IrqEvent>& out_irqs) {
    uint8_t oldstat = state_.IRQFlag;
    state_.IRQFlag |= irq;
    state_.StatusReg1 |= irq;

    if ((!(oldstat & 0x30)) && (state_.IRQFlag & 0x30)) {
        if ((rcnt & 0xC100) == 0x8100) {
            out_irqs.push_back({irq, timestamp});
        }
    }
}

void Rtc::clear_irq(uint8_t irq) {
    state_.IRQFlag &= ~irq;
}

void Rtc::process_irq(int type, uint16_t rcnt, uint64_t timestamp, int console_type, std::vector<IrqEvent>& out_irqs) {
    // INT1
    switch (state_.StatusReg2 & 0x0F) {
    case 0b0000: // none
        if (type == 2) {
            clear_irq(0x10);
        }
        break;

    case 0b0001:
    case 0b0101: // selected frequency steady interrupt
        if ((type == 1 && (!(clock_count_ & 0x3FF))) || (type == 2)) {
            uint32_t mask = 0;
            if (state_.Alarm1[2] & (1 << 0)) mask |= 0x4000;
            if (state_.Alarm1[2] & (1 << 1)) mask |= 0x2000;
            if (state_.Alarm1[2] & (1 << 2)) mask |= 0x1000;
            if (state_.Alarm1[2] & (1 << 3)) mask |= 0x0800;
            if (state_.Alarm1[2] & (1 << 4)) mask |= 0x0400;

            if (mask && ((clock_count_ & mask) != mask))
                set_irq(0x10, rcnt, timestamp, out_irqs);
            else
                clear_irq(0x10);
        }
        break;

    case 0b0010:
    case 0b0110: // per-minute edge interrupt
        if ((type == 0) || (type == 2 && (state_.IRQFlag & 0x01))) {
            set_irq(0x10, rcnt, timestamp, out_irqs);
        }
        break;

    case 0b0011: // per-minute steady interrupt 1 (duty 30s)
        if ((type == 0) || (type == 2 && (state_.IRQFlag & 0x01))) {
            set_irq(0x10, rcnt, timestamp, out_irqs);
        } else if ((type == 1) && (state_.DateTime[6] == 0x30) && ((clock_count_ & 0x7FFF) == 0)) {
            clear_irq(0x10);
        }
        break;

    case 0b0111: // per-minute steady interrupt 2 (duty 256 cycles)
        if ((type == 0) || (type == 2 && (state_.IRQFlag & 0x01))) {
            set_irq(0x10, rcnt, timestamp, out_irqs);
        } else if ((type == 1) && (state_.DateTime[6] == 0x00) && ((clock_count_ & 0x7FFF) == 256)) {
            clear_irq(0x10);
        }
        break;

    case 0b0100: // alarm interrupt
        if (type == 0) {
            bool cond = true;
            if (state_.Alarm1[0] & (1 << 7))
                cond = cond && ((state_.Alarm1[0] & 0x07) == state_.DateTime[3]);
            if (state_.Alarm1[1] & (1 << 7))
                cond = cond && ((state_.Alarm1[1] & 0x7F) == state_.DateTime[4]);
            if (state_.Alarm1[2] & (1 << 7))
                cond = cond && ((state_.Alarm1[2] & 0x7F) == state_.DateTime[5]);

            if (console_type == 1) {
                if (state_.AlarmDate1[1] & (1 << 6))
                    cond = cond && (state_.AlarmDate1[0] == state_.DateTime[0]);
                if (state_.AlarmDate1[1] & (1 << 7))
                    cond = cond && ((state_.AlarmDate1[1] & 0x1F) == state_.DateTime[1]);
                if (state_.AlarmDate1[2] & (1 << 7))
                    cond = cond && ((state_.AlarmDate1[2] & 0x3F) == state_.DateTime[2]);
            }

            if (cond)
                set_irq(0x10, rcnt, timestamp, out_irqs);
            else
                clear_irq(0x10);
        }
        break;

    default: // 32KHz output
        if (type == 1) {
            set_irq(0x10, rcnt, timestamp, out_irqs);
            clear_irq(0x10);
        }
        break;
    }

    // INT2
    if (state_.StatusReg2 & (1 << 6)) {
        // alarm interrupt
        if (type == 0) {
            bool cond = true;
            if (state_.Alarm2[0] & (1 << 7))
                cond = cond && ((state_.Alarm2[0] & 0x07) == state_.DateTime[3]);
            if (state_.Alarm2[1] & (1 << 7))
                cond = cond && ((state_.Alarm2[1] & 0x7F) == state_.DateTime[4]);
            if (state_.Alarm2[2] & (1 << 7))
                cond = cond && ((state_.Alarm2[2] & 0x7F) == state_.DateTime[5]);

            if (console_type == 1) {
                if (state_.AlarmDate2[1] & (1 << 6))
                    cond = cond && (state_.AlarmDate2[0] == state_.DateTime[0]);
                if (state_.AlarmDate2[1] & (1 << 7))
                    cond = cond && ((state_.AlarmDate2[1] & 0x1F) == state_.DateTime[1]);
                if (state_.AlarmDate2[2] & (1 << 7))
                    cond = cond && ((state_.AlarmDate2[2] & 0x3F) == state_.DateTime[2]);
            }

            if (cond)
                set_irq(0x20, rcnt, timestamp, out_irqs);
            else
                clear_irq(0x20);
        }
    } else {
        if (type == 2) {
            clear_irq(0x20);
        }
    }
}

uint8_t Rtc::days_in_month() const {
    uint8_t numdays;

    switch (state_.DateTime[1]) {
    case 0x01: // Jan
    case 0x03: // Mar
    case 0x05: // May
    case 0x07: // Jul
    case 0x08: // Aug
    case 0x10: // Oct
    case 0x12: // Dec
        numdays = 0x31;
        break;

    case 0x04: // Apr
    case 0x06: // Jun
    case 0x09: // Sep
    case 0x11: // Nov
        numdays = 0x30;
        break;

    case 0x02: // Feb
        {
            numdays = 0x28;

            int year = state_.DateTime[0];
            year = (year & 0xF) + ((year >> 4) * 10);
            if (!(year & 3))
                numdays = 0x29;
        }
        break;

    default: // ???
        return 0;
    }

    return numdays;
}

void Rtc::count_year() {
    state_.DateTime[0] = bcd_increment(state_.DateTime[0]);
}

void Rtc::count_month() {
    state_.DateTime[1] = bcd_increment(state_.DateTime[1]);
    if (state_.DateTime[1] > 0x12) {
        state_.DateTime[1] = 1;
        count_year();
    }
}

void Rtc::check_end_of_month() {
    if (state_.DateTime[2] > days_in_month()) {
        state_.DateTime[2] = 1;
        count_month();
    }
}

void Rtc::count_day() {
    // day-of-week counter
    state_.DateTime[3]++;
    if (state_.DateTime[3] >= 7)
        state_.DateTime[3] = 0;

    // day counter
    state_.DateTime[2] = bcd_increment(state_.DateTime[2]);
    check_end_of_month();
}

void Rtc::count_hour() {
    uint8_t hour = bcd_increment(state_.DateTime[4] & 0x3F);
    uint8_t pm = state_.DateTime[4] & 0x40;

    if (state_.StatusReg1 & (1 << 1)) {
        // 24-hour mode
        if (hour >= 0x24) {
            hour = 0;
            count_day();
        }

        pm = (hour >= 0x12) ? 0x40 : 0;
    } else {
        // 12-hour mode
        if (hour >= 0x12) {
            hour = 0;
            if (pm) count_day();
            pm ^= 0x40;
        }
    }

    state_.DateTime[4] = hour | pm;
}

void Rtc::count_minute() {
    state_.MinuteCount++;
    state_.DateTime[5] = bcd_increment(state_.DateTime[5]);
    if (state_.DateTime[5] >= 0x60) {
        state_.DateTime[5] = 0;
        count_hour();
    }

    state_.IRQFlag |= 0x01;  // store minute carry flag
}

void Rtc::count_second(uint16_t rcnt, uint64_t timestamp, int console_type, std::vector<IrqEvent>& out_irqs) {
    state_.DateTime[6] = bcd_increment(state_.DateTime[6]);
    if (state_.DateTime[6] >= 0x60) {
        state_.DateTime[6] = 0;
        count_minute();
        process_irq(0, rcnt, timestamp, console_type, out_irqs);
        return;
    }
    // no minute carry -> no type-0 IRQ processing
    (void)rcnt; (void)timestamp; (void)console_type; (void)out_irqs;
}

int32_t Rtc::schedule_timer(bool first) {
    if (first) timer_error_ = 0;

    // the RTC clock runs at 32768Hz
    // cycles = 33513982 / 32768
    int32_t sysclock = 33513982 + timer_error_;
    int32_t delay = sysclock >> 15;
    timer_error_ = sysclock & 0x7FFF;
    return delay;
}

int32_t Rtc::clock_timer(uint32_t /*param*/, uint16_t rcnt, uint64_t timestamp,
                         int console_type, std::vector<IrqEvent>& out_irqs) {
    out_irqs.clear();
    clock_count_++;

    if (!(clock_count_ & 0x7FFF)) {
        // count up one second
        count_second(rcnt, timestamp, console_type, out_irqs);
    } else if ((clock_count_ & 0x7FFF) == 4) {
        // minute-carry flag lasts 4 cycles
        state_.IRQFlag &= ~0x01;
    }

    process_irq(1, rcnt, timestamp, console_type, out_irqs);

    return schedule_timer(false);
}

void Rtc::write_date_time(int num, uint8_t val) {
    switch (num) {
    case 1: // year
        state_.DateTime[0] = bcd_sanitize(val, 0x00, 0x99);
        break;

    case 2: // month
        state_.DateTime[1] = bcd_sanitize(val & 0x1F, 0x01, 0x12);
        break;

    case 3: // day
        state_.DateTime[2] = bcd_sanitize(val & 0x3F, 0x01, 0x31);
        check_end_of_month();
        break;

    case 4: // day of week
        state_.DateTime[3] = bcd_sanitize(val & 0x07, 0x00, 0x06);
        break;

    case 5: // hour
        {
            uint8_t hour = val & 0x3F;
            uint8_t pm = val & 0x40;

            if (state_.StatusReg1 & (1 << 1)) {
                // 24-hour mode
                hour = bcd_sanitize(hour, 0x00, 0x23);
                pm = (hour >= 0x12) ? 0x40 : 0;
            } else {
                // 12-hour mode
                hour = bcd_sanitize(hour, 0x00, 0x11);
            }

            state_.DateTime[4] = hour | pm;
        }
        break;

    case 6: // minute
        state_.DateTime[5] = bcd_sanitize(val & 0x7F, 0x00, 0x59);
        break;

    case 7: // second
        state_.DateTime[6] = bcd_sanitize(val & 0x7F, 0x00, 0x59);
        break;
    }
}

void Rtc::cmd_read(int console_type) {
    if ((cur_cmd_ & 0x0F) == 0x06) {
        switch (cur_cmd_ & 0x70) {
        case 0x00:
            output_[0] = state_.StatusReg1;
            state_.StatusReg1 &= 0x0F; // clear auto-clearing bit4-7
            break;

        case 0x40:
            output_[0] = state_.StatusReg2;
            break;

        case 0x20:
            std::memcpy(output_, &state_.DateTime[0], 7);
            break;

        case 0x60:
            std::memcpy(output_, &state_.DateTime[4], 3);
            break;

        case 0x10:
            if (state_.StatusReg2 & 0x04)
                std::memcpy(output_, &state_.Alarm1[0], 3);
            else
                output_[0] = state_.Alarm1[2];
            break;

        case 0x50:
            std::memcpy(output_, &state_.Alarm2[0], 3);
            break;

        case 0x30: output_[0] = state_.ClockAdjust; break;
        case 0x70: output_[0] = state_.FreeReg; break;
        }

        return;
    } else if ((cur_cmd_ & 0x0F) == 0x0E) {
        if (console_type != 1) {
            return;
        }

        switch (cur_cmd_ & 0x70) {
        case 0x00:
            output_[0] = (state_.MinuteCount >> 16) & 0xFF;
            output_[1] = (state_.MinuteCount >> 8) & 0xFF;
            output_[2] = state_.MinuteCount & 0xFF;
            break;

        case 0x40: output_[0] = state_.FOUT1; break;
        case 0x20: output_[0] = state_.FOUT2; break;

        case 0x10:
            std::memcpy(output_, &state_.AlarmDate1[0], 3);
            break;

        case 0x50:
            std::memcpy(output_, &state_.AlarmDate2[0], 3);
            break;

        default:
            break;
        }

        return;
    }
}

void Rtc::cmd_write(uint8_t val, uint16_t rcnt, uint64_t timestamp, int console_type, std::vector<IrqEvent>& out_irqs) {
    if ((cur_cmd_ & 0x0F) == 0x06) {
        switch (cur_cmd_ & 0x70) {
        case 0x00:
            if (input_pos_ == 1) {
                uint8_t oldval = state_.StatusReg1;

                if (val & (1 << 0)) // reset
                    reset_state();

                state_.StatusReg1 = (state_.StatusReg1 & 0xF0) | (val & 0x0E);

                if ((state_.StatusReg1 ^ oldval) & (1 << 1)) {
                    // AM/PM changed
                    uint8_t hour = state_.DateTime[4] & 0x3F;
                    uint8_t pm = state_.DateTime[4] & 0x40;

                    if (state_.StatusReg1 & (1 << 1)) {
                        // 24-hour mode
                        if (pm) {
                            hour += 0x12;
                            if ((hour & 0x0F) >= 0x0A)
                                hour += 0x06;
                        }
                        hour = bcd_sanitize(hour, 0x00, 0x23);
                    } else {
                        // 12-hour mode
                        if (hour >= 0x12) {
                            pm = 0x40;
                            hour -= 0x12;
                            if ((hour & 0x0F) >= 0x0A)
                                hour -= 0x06;
                        } else
                            pm = 0;

                        hour = bcd_sanitize(hour, 0x00, 0x11);
                    }

                    state_.DateTime[4] = hour | pm;
                }
            }
            break;

        case 0x40:
            if (input_pos_ == 1) {
                state_.StatusReg2 = val;
                process_irq(2, rcnt, timestamp, console_type, out_irqs);
            }
            break;

        case 0x20:
            if (input_pos_ <= 7)
                write_date_time(input_pos_, val);
            // SaveDateTime() side effect omitted (host persistence only)
            break;

        case 0x60:
            if (input_pos_ <= 3)
                write_date_time(input_pos_ + 4, val);
            // SaveDateTime() side effect omitted
            break;

        case 0x10:
            if (state_.StatusReg2 & 0x04) {
                if (input_pos_ <= 3)
                    state_.Alarm1[input_pos_ - 1] = val;
            } else {
                if (input_pos_ == 1)
                    state_.Alarm1[2] = val;
            }
            break;

        case 0x50:
            if (input_pos_ <= 3)
                state_.Alarm2[input_pos_ - 1] = val;
            break;

        case 0x30:
            if (input_pos_ == 1)
                state_.ClockAdjust = val;
            break;

        case 0x70:
            if (input_pos_ == 1)
                state_.FreeReg = val;
            break;
        }

        return;
    } else if ((cur_cmd_ & 0x0F) == 0x0E) {
        if (console_type != 1) {
            return;
        }

        switch (cur_cmd_ & 0x70) {
        case 0x00:
            // read-only minute counter
            break;

        case 0x40:
            if (input_pos_ == 1)
                state_.FOUT1 = val;
            break;

        case 0x20:
            if (input_pos_ == 1)
                state_.FOUT2 = val;
            break;

        case 0x10:
            if (input_pos_ <= 3)
                state_.AlarmDate1[input_pos_ - 1] = val;
            break;

        case 0x50:
            if (input_pos_ <= 3)
                state_.AlarmDate2[input_pos_ - 1] = val;
            break;

        default:
            break;
        }

        return;
    }
}

void Rtc::byte_in(uint8_t val, uint16_t rcnt, uint64_t timestamp, int console_type, std::vector<IrqEvent>& out_irqs) {
    if (input_pos_ == 0) {
        if ((val & 0xF0) == 0x60) {
            uint8_t rev[16] = {0x06, 0x86, 0x46, 0xC6, 0x26, 0xA6, 0x66, 0xE6, 0x16, 0x96, 0x56, 0xD6, 0x36, 0xB6, 0x76, 0xF6};
            cur_cmd_ = rev[val & 0xF];
        } else
            cur_cmd_ = val;

        if (console_type == 1) {
            // for DSi: handle extra commands
            if (((cur_cmd_ & 0xF0) == 0x70) && ((cur_cmd_ & 0xFE) != 0x76)) {
                uint8_t rev[16] = {0x0E, 0x8E, 0x4E, 0xCE, 0x2E, 0xAE, 0x6E, 0xEE, 0x1E, 0x9E, 0x5E, 0xDE, 0x3E, 0xBE, 0x7E, 0xFE};
                cur_cmd_ = rev[cur_cmd_ & 0xF];
            }
        }

        if (cur_cmd_ & 0x80) {
            cmd_read(console_type);
        }
        return;
    }

    cmd_write(val, rcnt, timestamp, console_type, out_irqs);
}

void Rtc::write(uint16_t val, bool byte, uint16_t rcnt, uint64_t timestamp,
                int console_type, std::vector<IrqEvent>& out_irqs) {
    out_irqs.clear();
    if (byte) val |= (io_ & 0xFF00);

    if (val & 0x0004) {
        if (!(io_ & 0x0004)) {
            // start transfer
            input_ = 0;
            input_bit_ = 0;
            input_pos_ = 0;

            std::memset(output_, 0, sizeof(output_));
            output_bit_ = 0;
            output_pos_ = 0;
        } else {
            if (!(val & 0x0002)) // clock low
            {
                if (val & 0x0010) {
                    // write
                    if (val & 0x0001)
                        input_ |= (1 << input_bit_);

                    input_bit_++;
                    if (input_bit_ >= 8) {
                        input_bit_ = 0;
                        byte_in(input_, rcnt, timestamp, console_type, out_irqs);
                        input_ = 0;
                        input_pos_++;
                    }
                } else {
                    // read
                    if (output_[output_pos_] & (1 << output_bit_))
                        io_ |= 0x0001;
                    else
                        io_ &= 0xFFFE;

                    output_bit_++;
                    if (output_bit_ >= 8) {
                        output_bit_ = 0;
                        if (output_pos_ < 7)
                            output_pos_++;
                    }
                }
            }
        }
    }

    if (val & 0x0010)
        io_ = val;
    else
        io_ = (io_ & 0x0001) | (val & 0xFFFE);
}

}  // namespace ntr
