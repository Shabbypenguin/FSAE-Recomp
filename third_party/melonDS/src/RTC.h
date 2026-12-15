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

#ifndef RTC_H
#define RTC_H

#include "types.h"
#include "Savestate.h"

namespace melonDS
{
struct NtrRtcTap
{
    void* ctx = nullptr;
    bool native = false;

    // Compare/shadow taps (read-only; used when native == false):
    void (*write)(void* ctx, u16 val, bool byte, u16 rcnt, u64 timestamp, int console_type,
                  u16 ref_io, u8 ref_input, u32 ref_input_bit, u32 ref_input_pos,
                  const u8* ref_output, u32 ref_output_bit, u32 ref_output_pos,
                  u8 ref_cur_cmd,
                  const void* ref_state, u32 ref_state_size,
                  s32 ref_timer_error, u32 ref_clock_count) = nullptr;
    void (*clock_timer)(void* ctx, u32 param, u16 rcnt, u64 timestamp, int console_type,
                        u16 ref_io, u8 ref_input, u32 ref_input_bit, u32 ref_input_pos,
                        const u8* ref_output, u32 ref_output_bit, u32 ref_output_pos,
                        u8 ref_cur_cmd,
                        const void* ref_state, u32 ref_state_size,
                        s32 ref_timer_error, u32 ref_clock_count) = nullptr;
    void (*irq_raise)(void* ctx, u8 irq, u64 timestamp) = nullptr;

    // Native authority hooks (used when native == true; melonDS RTC logic is skipped):
    void (*native_write)(void* ctx, u16 val, bool byte, u16 rcnt, u64 timestamp, int console_type) = nullptr;
    void (*native_clock_timer)(void* ctx, u32 param, u16 rcnt, u64 timestamp, int console_type) = nullptr;
    void (*native_reset)(void* ctx) = nullptr;

    // Proof counters: incremented whenever melonDS's own RTC logic executes.
    u64 melonds_write_calls = 0;
    u64 melonds_clock_timer_calls = 0;
};
extern NtrRtcTap NtrRtc;

class RTC
{
public:

    struct StateData
    {
        u8 StatusReg1;
        u8 StatusReg2;
        u8 DateTime[7];
        u8 Alarm1[3];
        u8 Alarm2[3];
        u8 ClockAdjust;
        u8 FreeReg;

        u8 IRQFlag;

        // DSi registers
        u32 MinuteCount;
        u8 FOUT1;
        u8 FOUT2;
        u8 AlarmDate1[3];
        u8 AlarmDate2[3];
    };

    RTC(melonDS::NDS& nds);
    ~RTC();

    void Reset();

    void DoSavestate(Savestate* file);

    void GetState(StateData& state) const;
    void SetState(const StateData& state);
    void GetDateTime(int& year, int& month, int& day, int& hour, int& minute, int& second) const;
    void SetDateTime(int year, int month, int day, int hour, int minute, int second);

    // ntr shadow accessors (read-only)
    u16 GetIO() const { return IO; }
    u8 GetInput() const { return Input; }
    u32 GetInputBit() const { return InputBit; }
    u32 GetInputPos() const { return InputPos; }
    const u8* GetOutput() const { return Output; }
    u32 GetOutputBit() const { return OutputBit; }
    u32 GetOutputPos() const { return OutputPos; }
    u8 GetCurCmd() const { return CurCmd; }
    s32 GetTimerError() const { return TimerError; }
    u32 GetClockCount() const { return ClockCount; }

    // ntr native authority: write-through from the ntr::Rtc model (storage of record stays here).
    void NtrSetRawState(u16 io, u8 input, u32 input_bit, u32 input_pos,
                        const u8* output, u32 output_bit, u32 output_pos,
                        u8 cur_cmd, const StateData& state, s32 timer_error, u32 clock_count);

    void ClockTimer(u32 param);

    u16 Read();
    void Write(u16 val, bool byte);

private:
    melonDS::NDS& NDS;
    u16 IO;

    u8 Input;
    u32 InputBit;
    u32 InputPos;

    u8 Output[8];
    u32 OutputBit;
    u32 OutputPos;

    u8 CurCmd;

    StateData State;

    s32 TimerError;
    u32 ClockCount;

    void ResetState();
    void ScheduleTimer(bool first);

    u8 BCD(u8 val) const;
    u8 FromBCD(u8 val) const;
    u8 BCDIncrement(u8 val) const;
    u8 BCDSanitize(u8 val, u8 vmin, u8 vmax) const;

    void SetIRQ(u8 irq);
    void ClearIRQ(u8 irq);
    void ProcessIRQ(int type);

    u8 DaysInMonth() const;
    void CountYear();
    void CountMonth();
    void CheckEndOfMonth();
    void CountDay();
    void CountHour();
    void CountMinute();
    void CountSecond();

    void WriteDateTime(int num, u8 val);
    void SaveDateTime();

    void CmdRead();
    void CmdWrite(u8 val);
    void ByteIn(u8 val);
};

}
#endif
