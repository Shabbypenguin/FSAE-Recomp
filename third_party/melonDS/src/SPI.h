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

#ifndef SPI_H
#define SPI_H

#include <algorithm>
#include <array>
#include <memory>
#include <string_view>
#include <string.h>

#include "Savestate.h"
#include "SPI_Firmware.h"

namespace melonDS
{
enum
{
    SPIDevice_PowerMan = 0,
    SPIDevice_FirmwareMem,
    SPIDevice_TSC,

    SPIDevice_MAX
};

u16 CRC16(const u8* data, u32 len, u32 start);

// ntr-recomp: read-only tap for native SPI shadow comparator (NTR_SPI=shadow).
struct NtrSpiState
{
    u16 cnt;
    u8 selected_dev;
    bool busy;
    bool enabled;
    bool irq_enabled;
    bool hold_cs;
    u8 dev_data;
    bool dev_hold;
    u32 dev_data_pos;
    // FirmwareMem
    u8 fw_cur_cmd;
    u8 fw_status_reg;
    u32 fw_addr;
    // PowerMan
    u8 pm_index;
    u8 pm_regs[8];
    u8 pm_masks[8];
    // TSC
    u8 tsc_control_byte;
    u16 tsc_conv_result;
    u16 tsc_touch_x;
    u16 tsc_touch_y;
};

// ntr-recomp: everything SPIHost::DoSavestate and the three devices' DoSavestate serialise, so
// that ntr::Spi can own the decisions while melonDS's own fields stay the storage of record and
// the savestate format is untouched. NtrStoreNativeState writes a decision back; NtrLoadNativeState
// reads the fields a savestate just restored.
struct NtrSpiFullState
{
    u16 cnt;
    // FirmwareMem (SPFW)
    bool fw_hold;
    u8 fw_cur_cmd;
    u32 fw_data_pos;
    u8 fw_data;
    u8 fw_status_reg;
    u32 fw_addr;
    // PowerMan (SPPW)
    bool pm_hold;
    u32 pm_data_pos;
    u8 pm_index;
    u8 pm_data;
    u8 pm_regs[8];
    u8 pm_masks[8];
    // TSC (SPTS) and DSi_TSC (SPTi). Hold is live state rather than savestate state, but it is
    // still melonDS's field and still has to be written through.
    bool tsc_hold;
    u32 tsc_data_pos;
    u8 tsc_data;
    u8 tsc_control_byte;
    u16 tsc_conv_result;
    u8 tsc_mode;
    u8 tsc_bank;
    u8 tsc_index;
    u8 tsc_bank3_regs[0x80];
};

struct NtrSpiTap
{
    void* ctx = nullptr;
    bool native = false;

    // Compare/shadow taps (read-only; used when native == false):
    void (*read_cnt)(void* ctx, u16 val) = nullptr;
    void (*write_cnt)(void* ctx, u16 val, const NtrSpiState* state) = nullptr;
    void (*read_data)(void* ctx, u8 result, const NtrSpiState* state) = nullptr;
    void (*write_data)(void* ctx, u8 val, bool started, u32 delay_cycles, u64 timestamp, const NtrSpiState* state) = nullptr;
    void (*transfer_done)(void* ctx, u64 timestamp, bool irq_raised, const NtrSpiState* state) = nullptr;

    // Native authority hooks (used when native == true; melonDS's own SPI logic is skipped).
    // native_read_data returns the byte, because SPIHost::ReadData has to return one.
    void (*native_write_cnt)(void* ctx, u16 val) = nullptr;
    void (*native_write_data)(void* ctx, u8 val, u64 timestamp) = nullptr;
    u8 (*native_read_data)(void* ctx) = nullptr;
    void (*native_transfer_done)(void* ctx, u64 timestamp) = nullptr;
    void (*native_reset)(void* ctx) = nullptr;

    // Proof counters: incremented whenever melonDS's own SPI logic executes.
    u64 melonds_write_cnt_calls = 0;
    u64 melonds_write_data_calls = 0;
    u64 melonds_read_data_calls = 0;
    u64 melonds_transfer_done_calls = 0;
};
extern NtrSpiTap NtrSpi;

class SPIHost;
class NDS;
class SPIDevice
{
    friend class SPIHost;
public:
    SPIDevice(melonDS::NDS& nds) : NDS(nds), Hold(false), DataPos(0) {}
    virtual ~SPIDevice() {}
    virtual void Reset() = 0;
    virtual void DoSavestate(Savestate* file) = 0;

    virtual u8 Read() const { return Data; }
    virtual void Write(u8 val) = 0;
    virtual void Release() { Hold = false; DataPos = 0; }

protected:
    melonDS::NDS& NDS;

    bool Hold;
    u32 DataPos;
    u8 Data;
};

class FirmwareMem : public SPIDevice
{
    friend class SPIHost;
public:
    FirmwareMem(melonDS::NDS& nds, melonDS::Firmware&& firmware);
    ~FirmwareMem() override;
    void Reset() override;
    void DoSavestate(Savestate* file) override;

    void SetupDirectBoot();

    Firmware& GetFirmware() noexcept { return FirmwareData; }
    [[nodiscard]] const Firmware& GetFirmware() const noexcept { return FirmwareData; }
    void SetFirmware(Firmware&& firmware) { FirmwareData = std::move(firmware); }
    bool IsLoadedFirmwareBuiltIn() const;

    void Write(u8 val) override;
    void Release() override;

private:
    Firmware FirmwareData;

    u8 CurCmd;

    u8 StatusReg;
    u32 Addr;

    bool VerifyCRC16(u32 start, u32 offset, u32 len, u32 crcoffset) const;
};

class PowerMan : public SPIDevice
{
    friend class SPIHost;
public:
    PowerMan(melonDS::NDS& nds);
    ~PowerMan() override;
    void Reset() override;
    void DoSavestate(Savestate* file) override;

    bool GetBatteryLevelOkay() const;
    void SetBatteryLevelOkay(bool okay);

    void Write(u8 val) override;

private:
    u8 Index;

    u8 Registers[8];
    u8 RegMasks[8];
};

class TSC : public SPIDevice
{
    friend class SPIHost;
public:
    TSC(melonDS::NDS& nds);
    virtual ~TSC() override;
    virtual void Reset() override;
    virtual void DoSavestate(Savestate* file) override;

    virtual void SetTouchCoords(u16 x, u16 y);

    virtual void Write(u8 val) override;

protected:
    u8 ControlByte;

    u16 ConvResult;

    u16 TouchX, TouchY;
};


class SPIHost
{
public:
    SPIHost(melonDS::NDS& nds, Firmware&& firmware);
    ~SPIHost();
    void Reset();
    void DoSavestate(Savestate* file);

    FirmwareMem* GetFirmwareMem() { return (FirmwareMem*)Devices[SPIDevice_FirmwareMem]; }
    const FirmwareMem* GetFirmwareMem() const { return (FirmwareMem*)Devices[SPIDevice_FirmwareMem]; }
    PowerMan* GetPowerMan() { return (PowerMan*)Devices[SPIDevice_PowerMan]; }
    const PowerMan* GetPowerMan() const { return (PowerMan*)Devices[SPIDevice_PowerMan]; }
    TSC* GetTSC() { return (TSC*)Devices[SPIDevice_TSC]; }
    const TSC* GetTSC() const { return (TSC*)Devices[SPIDevice_TSC]; }

    const Firmware& GetFirmware() const { return GetFirmwareMem()->GetFirmware(); }
    Firmware& GetFirmware() { return GetFirmwareMem()->GetFirmware(); }
    void SetFirmware(Firmware&& firmware) { GetFirmwareMem()->SetFirmware(std::move(firmware)); }

    u16 ReadCnt() const { if (NtrSpi.read_cnt) NtrSpi.read_cnt(NtrSpi.ctx, Cnt); return Cnt; }
    void WriteCnt(u16 val);

    u8 ReadData() const;
    void WriteData(u8 val);

    void TransferDone(u32 param);
    void FillNtrState(NtrSpiState& out) const;
    // ntr-recomp (NTR_SPI=native): the one-way mirror between ntr::Spi's decisions and melonDS's
    // own fields, which stay the storage of record so DoSavestate is unchanged.
    void NtrStoreNativeState(const NtrSpiFullState& in);
    void NtrLoadNativeState(NtrSpiFullState& out) const;

private:
    melonDS::NDS& NDS;
    u16 Cnt;

    SPIDevice* Devices[3];
};

}
#endif
