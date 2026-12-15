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

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <memory>
#include <utility>
#include "NDS.h"
#include "DSi.h"
#include "SPI.h"
#include "DSi_SPI_TSC.h"
#include "Mic.h"
#include "Platform.h"

namespace melonDS
{
using namespace Platform;

NtrSpiTap NtrSpi {};


u16 CRC16(const u8* data, u32 len, u32 start)
{
    constexpr u16 blarg[8] = {0xC0C1, 0xC181, 0xC301, 0xC601, 0xCC01, 0xD801, 0xF001, 0xA001};

    for (u32 i = 0; i < len; i++)
    {
        start ^= data[i];

        for (int j = 0; j < 8; j++)
        {
            if (start & 0x1)
            {
                start >>= 1;
                start ^= (blarg[j] << (7-j));
            }
            else
                start >>= 1;
        }
    }

    return start & 0xFFFF;
}



bool FirmwareMem::VerifyCRC16(u32 start, u32 offset, u32 len, u32 crcoffset) const
{
    u16 crc_stored =  *(u16*)&FirmwareData.Buffer()[crcoffset];
    u16 crc_calced = CRC16(&FirmwareData.Buffer()[offset], len, start);
    return (crc_stored == crc_calced);
}


FirmwareMem::FirmwareMem(melonDS::NDS& nds, melonDS::Firmware&& firmware) : SPIDevice(nds), FirmwareData(std::move(firmware))
{
}

FirmwareMem::~FirmwareMem() = default;

void FirmwareMem::Reset()
{
    // fix touchscreen coords
    for (auto& u : FirmwareData.GetUserData())
    {
        u.TouchCalibrationADC1[0] = 0;
        u.TouchCalibrationADC1[1] = 0;
        u.TouchCalibrationPixel1[0] = 0;
        u.TouchCalibrationPixel1[1] = 0;
        u.TouchCalibrationADC2[0] = 255<<4;
        u.TouchCalibrationADC2[1] = 191<<4;
        u.TouchCalibrationPixel2[0] = 255;
        u.TouchCalibrationPixel2[1] = 191;
    }

    FirmwareData.UpdateChecksums();

    // disable autoboot
    //Firmware[userdata+0x64] &= 0xBF;

    MacAddress mac = FirmwareData.GetHeader().MacAddr;
    Log(LogLevel::Info, "MAC: %02X:%02X:%02X:%02X:%02X:%02X\n", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    // verify shit
    u32 mask = FirmwareData.Mask();
    Log(LogLevel::Debug, "FW: WIFI CRC16 = %s\n", VerifyCRC16(0x0000, 0x2C, *(u16*)&FirmwareData.Buffer()[0x2C], 0x2A)?"GOOD":"BAD");
    Log(LogLevel::Debug, "FW: AP1 CRC16 = %s\n", VerifyCRC16(0x0000, 0x7FA00&mask, 0xFE, 0x7FAFE&mask)?"GOOD":"BAD");
    Log(LogLevel::Debug, "FW: AP2 CRC16 = %s\n", VerifyCRC16(0x0000, 0x7FB00&mask, 0xFE, 0x7FBFE&mask)?"GOOD":"BAD");
    Log(LogLevel::Debug, "FW: AP3 CRC16 = %s\n", VerifyCRC16(0x0000, 0x7FC00&mask, 0xFE, 0x7FCFE&mask)?"GOOD":"BAD");
    Log(LogLevel::Debug, "FW: USER0 CRC16 = %s\n", VerifyCRC16(0xFFFF, 0x7FE00&mask, 0x70, 0x7FE72&mask)?"GOOD":"BAD");
    Log(LogLevel::Debug, "FW: USER1 CRC16 = %s\n", VerifyCRC16(0xFFFF, 0x7FF00&mask, 0x70, 0x7FF72&mask)?"GOOD":"BAD");

    Hold = 0;
    CurCmd = 0;
    Data = 0;
    StatusReg = 0x00;
    Addr = 0; // ntr-recomp: every command's first byte resets Addr too, so 0 is what an unaddressed state presents; keeps pre-command snapshots deterministic
}

void FirmwareMem::DoSavestate(Savestate* file)
{
    file->Section("SPFW");

    // CHECKME/TODO: trust the firmware to stay the same?????
    // embedding the whole firmware in the savestate would be derpo tho??

    file->Bool32(&Hold);
    file->Var8(&CurCmd);
    file->Var32(&DataPos);
    file->Var8(&Data);

    file->Var8(&StatusReg);
    file->Var32(&Addr);
}

void FirmwareMem::SetupDirectBoot()
{
    const auto& header = FirmwareData.GetHeader();
    const auto& userdata = FirmwareData.GetEffectiveUserData();

    if (NDS.ConsoleType == 1)
    {
        // The ARMWrite methods are virtual, they'll delegate to DSi if necessary
        for (u32 i = 0; i < 6; i += 2)
            NDS.ARM9Write16(0x02FFFCF4, *(u16*)&header.MacAddr[i]); // MAC address

        // checkme
        NDS.ARM9Write16(0x02FFFCFA, header.EnabledChannels); // enabled channels

        for (u32 i = 0; i < 0x70; i += 4)
            NDS.ARM9Write32(0x02FFFC80+i, *(u32*)&userdata.Bytes[i]);
    }
    else
    {
        NDS.ARM9Write32(0x027FF864, 0);
        NDS.ARM9Write32(0x027FF868, header.UserSettingsOffset << 3); // user settings offset

        NDS.ARM9Write16(0x027FF874, header.DataGfxChecksum); // CRC16 for data/gfx
        NDS.ARM9Write16(0x027FF876, header.GUIWifiCodeChecksum); // CRC16 for GUI/wifi code

        for (u32 i = 0; i < 0x70; i += 4)
            NDS.ARM9Write32(0x027FFC80+i, *(u32*)&userdata.Bytes[i]);
    }
}

bool FirmwareMem::IsLoadedFirmwareBuiltIn() const
{
    return FirmwareData.GetHeader().Identifier == GENERATED_FIRMWARE_IDENTIFIER;
}

void FirmwareMem::Write(u8 val)
{
    if (!Hold)
    {
        CurCmd = val;
        Hold = true;
        Data = 0;
        DataPos = 1;
        Addr = 0;

        // handle commands with no parameters
        switch (CurCmd)
        {
        case 0x04: // write disable
            StatusReg &= ~(1<<1);
            Data = 0;
            break;

        case 0x06: // write enable
            StatusReg |= (1<<1);
            Data = 0;
            break;
        }

        return;
    }

    switch (CurCmd)
    {
    case 0x03: // read
        {
            if (DataPos < 4)
            {
                Addr <<= 8;
                Addr |= val;
                Data = 0;
            }
            else
            {
                Data = FirmwareData.Buffer()[Addr & FirmwareData.Mask()];
                Addr++;
            }

            DataPos++;
        }
        break;

    case 0x05: // read status reg
        Data = StatusReg;
        break;

    case 0x0A: // write
        {
            // TODO: what happens if you write too many bytes? (max 256, they say)
            if (DataPos < 4)
            { // If we're in the middle of writing the address...
                Addr <<= 8;
                Addr |= val;
                Data = 0;
            }
            else
            {
                FirmwareData.Buffer()[Addr & FirmwareData.Mask()] = val;
                Data = val;
                Addr++;
            }

            DataPos++;
        }
        break;

    case 0x9F: // read JEDEC ID
        {
            switch (DataPos)
            {
            case 1: Data = 0x20; break;
            case 2: Data = 0x40; break;
            case 3: Data = 0x12; break;
            default: Data = 0; break;
            }
            DataPos++;
        }
        break;

    default:
        Log(LogLevel::Warn, "unknown firmware SPI command %02X\n", CurCmd);
        Data = 0xFF;
        break;
    }
}

void FirmwareMem::Release()
{
    if (CurCmd == 0x02 || CurCmd == 0x0A)
    { // If the SPI firmware chip just finished a write...
        // We only notify the frontend of changes to the Wi-fi/userdata settings region
        // (although it might still decide to flush the whole thing)
        u32 wifioffset = FirmwareData.GetWifiAccessPointOffset();

        // Request that the start of the Wi-fi/userdata settings region
        // through the end of the firmware blob be flushed to disk
        Platform::WriteFirmware(FirmwareData, wifioffset, FirmwareData.Length() - wifioffset, NDS.UserData);
    }

    SPIDevice::Release();
    CurCmd = 0;
}



PowerMan::PowerMan(melonDS::NDS& nds) : SPIDevice(nds)
{
}

PowerMan::~PowerMan()
{
}

void PowerMan::Reset()
{
    Hold = false;
    Index = 0;
    Data = 0;

    memset(Registers, 0, sizeof(Registers));
    memset(RegMasks, 0, sizeof(RegMasks));

    Registers[4] = 0x40;

    RegMasks[0] = 0x7F;
    RegMasks[1] = 0x00;
    RegMasks[2] = 0x01;
    RegMasks[3] = 0x03;
    RegMasks[4] = 0x0F;
}

void PowerMan::DoSavestate(Savestate* file)
{
    file->Section("SPPW");

    file->Bool32(&Hold);
    file->Var32(&DataPos);
    file->Var8(&Index);
    file->Var8(&Data);

    file->VarArray(Registers, 8);
    file->VarArray(RegMasks, 8); // is that needed??
}

bool PowerMan::GetBatteryLevelOkay() const { return !Registers[1]; }
void PowerMan::SetBatteryLevelOkay(bool okay) { Registers[1] = okay ? 0x00 : 0x01; }

void PowerMan::Write(u8 val)
{
    if (!Hold)
    {
        Index = val;
        Hold = true;
        Data = 0;
        DataPos = 1;
        return;
    }

    if (DataPos == 1)
    {
        // TODO: DSi-specific registers in DSi mode
        u32 regid = Index & 0x07;

        if (Index & 0x80)
        {
            Data = Registers[regid];
        }
        else
        {
            Registers[regid] = (Registers[regid] & ~RegMasks[regid]) | (val & RegMasks[regid]);

            switch (regid)
            {
            case 0:
                if (val & 0x40) NDS.Stop(StopReason::PowerOff); // shutdown
                //printf("power %02X\n", val);
                break;
            case 4:
                //printf("brightness %02X\n", val);
                break;
            }
        }
    }
    else
        Data = 0;
}



TSC::TSC(melonDS::NDS& nds) : SPIDevice(nds)
{
}

TSC::~TSC()
{
}

void TSC::Reset()
{
    Hold = false;
    ControlByte = 0;
    Data = 0;

    ConvResult = 0;
}

void TSC::DoSavestate(Savestate* file)
{
    file->Section("SPTS");

    file->Var32(&DataPos);
    file->Var8(&ControlByte);
    file->Var8(&Data);

    file->Var16(&ConvResult);
}

void TSC::SetTouchCoords(u16 x, u16 y)
{
    // scr.x = (adc.x-adc.x1) * (scr.x2-scr.x1) / (adc.x2-adc.x1) + (scr.x1-1)
    // scr.y = (adc.y-adc.y1) * (scr.y2-scr.y1) / (adc.y2-adc.y1) + (scr.y1-1)
    // adc.x = ((scr.x * ((adc.x2-adc.x1) + (scr.x1-1))) / (scr.x2-scr.x1)) + adc.x1
    // adc.y = ((scr.y * ((adc.y2-adc.y1) + (scr.y1-1))) / (scr.y2-scr.y1)) + adc.y1
    TouchX = x;
    TouchY = y;

    if (y == 0xFFF)
    {
        // released
        NDS.KeyInput |= (1 << (16+6));
        return;
    }

    TouchX <<= 4;
    TouchY <<= 4;
    NDS.KeyInput &= ~(1 << (16+6));
}

void TSC::Write(u8 val)
{
    if (DataPos == 1)
        Data = (ConvResult >> 5) & 0x7F;
    else if (DataPos == 2)
        Data = (ConvResult << 3) & 0xFF;
    else
        Data = 0;

    if (val & 0x80)
    {
        ControlByte = val;
        DataPos = 1;

        switch (ControlByte & 0x70)
        {
        case 0x10: ConvResult = TouchY; break;
        case 0x50: ConvResult = TouchX; break;

        case 0x60:
            {
                // if mic input was already started, this will keep it alive
                // after a certain time of no mic sampling, it will be stopped
                NDS.Mic.Start(Mic_NDS);

                u16 sample = (u16)NDS.Mic.ReadSample();

                // make it unsigned 12-bit
                sample ^= 0x8000;
                ConvResult = sample >> 4;
            }
            break;

        default: ConvResult = 0xFFF; break;
        }

        if (ControlByte & 0x08)
            ConvResult &= 0x0FF0; // checkme
    }
    else
        DataPos++;
}



SPIHost::SPIHost(melonDS::NDS& nds, Firmware&& firmware) : NDS(nds)
{
    NDS.RegisterEventFuncs(Event_SPITransfer, this, {MakeEventThunk(SPIHost, TransferDone)});

    Devices[SPIDevice_FirmwareMem] = new FirmwareMem(NDS, std::move(firmware));
    Devices[SPIDevice_PowerMan] = new PowerMan(NDS);

    if (NDS.ConsoleType == 1)
        Devices[SPIDevice_TSC] = new DSi_TSC(static_cast<DSi&>(NDS));
    else
        Devices[SPIDevice_TSC] = new TSC(NDS);
}

SPIHost::~SPIHost()
{
    for (int i = 0; i < SPIDevice_MAX; i++)
    {
        if (Devices[i])
            delete Devices[i];

        Devices[i] = nullptr;
    }

    NDS.UnregisterEventFuncs(Event_SPITransfer);
}

void SPIHost::Reset()
{
    Cnt = 0;

    for (int i = 0; i < SPIDevice_MAX; i++)
    {
        Devices[i]->Reset();
    }

    // ntr-recomp: the devices' own Reset() initialises fields the native model also owns (the
    // PowerMan register masks in particular), so the mirror has to be told rather than left stale.
    if (NtrSpi.native && NtrSpi.native_reset)
        NtrSpi.native_reset(NtrSpi.ctx);
}

void SPIHost::DoSavestate(Savestate* file)
{
    file->Section("SPIG");

    file->Var16(&Cnt);

    for (int i = 0; i < SPIDevice_MAX; i++)
    {
        Devices[i]->DoSavestate(file);
    }
}


void SPIHost::FillNtrState(NtrSpiState& out) const
{
    out.cnt = Cnt;
    int dev = (Cnt >> 8) & 0x3;
    out.selected_dev = (u8)dev;
    out.busy = (Cnt & (1 << 7)) != 0;
    out.enabled = (Cnt & (1 << 15)) != 0;
    out.irq_enabled = (Cnt & (1 << 14)) != 0;
    out.hold_cs = (Cnt & (1 << 11)) != 0;
    if (dev < SPIDevice_MAX && Devices[dev])
    {
        out.dev_data = Devices[dev]->Read();
        out.dev_hold = Devices[dev]->Hold;
        out.dev_data_pos = Devices[dev]->DataPos;
    }
    else
    {
        out.dev_data = 0;
        out.dev_hold = false;
        out.dev_data_pos = 0;
    }
    const auto* fw = GetFirmwareMem();
    out.fw_cur_cmd = fw ? fw->CurCmd : 0;
    out.fw_status_reg = fw ? fw->StatusReg : 0;
    out.fw_addr = fw ? fw->Addr : 0;
    const auto* pm = GetPowerMan();
    out.pm_index = pm ? pm->Index : 0;
    if (pm)
    {
        memcpy(out.pm_regs, pm->Registers, sizeof(out.pm_regs));
        memcpy(out.pm_masks, pm->RegMasks, sizeof(out.pm_masks));
    }
    else
    {
        memset(out.pm_regs, 0, sizeof(out.pm_regs));
        memset(out.pm_masks, 0, sizeof(out.pm_masks));
    }
    const auto* tsc = GetTSC();
    out.tsc_control_byte = tsc ? tsc->ControlByte : 0;
    out.tsc_conv_result = tsc ? tsc->ConvResult : 0;
    out.tsc_touch_x = tsc ? tsc->TouchX : 0;
    out.tsc_touch_y = tsc ? tsc->TouchY : 0;
}

// ntr-recomp: the one-way mirror for NTR_SPI=native. ntr::Spi decides; these move the result into
// melonDS's own fields, which stay the storage of record so DoSavestate is unchanged.
void SPIHost::NtrStoreNativeState(const NtrSpiFullState& in)
{
    Cnt = in.cnt;

    if (auto* fw = GetFirmwareMem())
    {
        fw->Hold = in.fw_hold;
        fw->CurCmd = in.fw_cur_cmd;
        fw->DataPos = in.fw_data_pos;
        fw->Data = in.fw_data;
        fw->StatusReg = in.fw_status_reg;
        fw->Addr = in.fw_addr;
    }
    if (auto* pm = GetPowerMan())
    {
        pm->Hold = in.pm_hold;
        pm->DataPos = in.pm_data_pos;
        pm->Index = in.pm_index;
        pm->Data = in.pm_data;
        memcpy(pm->Registers, in.pm_regs, sizeof(pm->Registers));
        memcpy(pm->RegMasks, in.pm_masks, sizeof(pm->RegMasks));
    }
    if (auto* tsc = GetTSC())
    {
        tsc->Hold = in.tsc_hold;
        tsc->DataPos = in.tsc_data_pos;
        tsc->Data = in.tsc_data;
        tsc->ControlByte = in.tsc_control_byte;
        tsc->ConvResult = in.tsc_conv_result;
        if (NDS.ConsoleType == 1)
        {
            auto* dsitsc = static_cast<DSi_TSC*>(tsc);
            dsitsc->TSCMode = in.tsc_mode;
            dsitsc->Bank = in.tsc_bank;
            dsitsc->Index = in.tsc_index;
            memcpy(dsitsc->Bank3Regs, in.tsc_bank3_regs, sizeof(dsitsc->Bank3Regs));
        }
    }
}

void SPIHost::NtrLoadNativeState(NtrSpiFullState& out) const
{
    memset(&out, 0, sizeof(out));
    out.cnt = Cnt;

    if (const auto* fw = GetFirmwareMem())
    {
        out.fw_hold = fw->Hold;
        out.fw_cur_cmd = fw->CurCmd;
        out.fw_data_pos = fw->DataPos;
        out.fw_data = fw->Data;
        out.fw_status_reg = fw->StatusReg;
        out.fw_addr = fw->Addr;
    }
    if (const auto* pm = GetPowerMan())
    {
        out.pm_hold = pm->Hold;
        out.pm_data_pos = pm->DataPos;
        out.pm_index = pm->Index;
        out.pm_data = pm->Data;
        memcpy(out.pm_regs, pm->Registers, sizeof(out.pm_regs));
        memcpy(out.pm_masks, pm->RegMasks, sizeof(out.pm_masks));
    }
    if (const auto* tsc = GetTSC())
    {
        out.tsc_hold = tsc->Hold;
        out.tsc_data_pos = tsc->DataPos;
        out.tsc_data = tsc->Data;
        out.tsc_control_byte = tsc->ControlByte;
        out.tsc_conv_result = tsc->ConvResult;
        if (NDS.ConsoleType == 1)
        {
            const auto* dsitsc = static_cast<const DSi_TSC*>(tsc);
            out.tsc_mode = dsitsc->TSCMode;
            out.tsc_bank = dsitsc->Bank;
            out.tsc_index = dsitsc->Index;
            memcpy(out.tsc_bank3_regs, dsitsc->Bank3Regs, sizeof(out.tsc_bank3_regs));
        }
    }
}

void SPIHost::WriteCnt(u16 val)
{
    if (NtrSpi.native && NtrSpi.native_write_cnt) // ntr-recomp: ntr::Spi owns the decision
    {
        NtrSpi.native_write_cnt(NtrSpi.ctx, val);
        return;
    }
    NtrSpi.melonds_write_cnt_calls++;

    // turning it off should clear chipselect
    // TODO: confirm on hardware. libnds expects this, though.
    if ((Cnt & (1<<15)) && !(val & (1<<15)))
    {
        int dev = (Cnt >> 8) & 0x3;
        if (dev < SPIDevice_MAX)
        {
            Devices[dev]->Release();
        }
    }

    // TODO: presumably the transfer speed can be changed during a transfer
    // like with the NDSCart SPI interface
    Cnt = (Cnt & 0x0080) | (val & 0xCF03);
    if (val & 0x0400) Log(LogLevel::Warn, "!! CRAPOED 16BIT SPI MODE\n");
    if (Cnt & (1<<7)) Log(LogLevel::Warn, "!! CHANGING SPICNT DURING TRANSFER: %04X\n", val);

    if (NtrSpi.write_cnt)
    {
        NtrSpiState s;
        FillNtrState(s);
        NtrSpi.write_cnt(NtrSpi.ctx, val, &s);
    }
}

void SPIHost::TransferDone(u32 param)
{
    if (NtrSpi.native && NtrSpi.native_transfer_done) // ntr-recomp
    {
        NtrSpi.native_transfer_done(NtrSpi.ctx, NDS.ARM7Timestamp);
        return;
    }
    NtrSpi.melonds_transfer_done_calls++;

    Cnt &= ~(1<<7);

    bool irq_raised = false;
    if (Cnt & (1<<14))
    {
        NDS.SetIRQ(1, IRQ_SPI);
        irq_raised = true;
    }

    if (NtrSpi.transfer_done)
    {
        NtrSpiState s;
        FillNtrState(s);
        NtrSpi.transfer_done(NtrSpi.ctx, NDS.ARM7Timestamp, irq_raised, &s);
    }
}

u8 SPIHost::ReadData() const
{
    if (NtrSpi.native && NtrSpi.native_read_data) // ntr-recomp
        return NtrSpi.native_read_data(NtrSpi.ctx);
    NtrSpi.melonds_read_data_calls++;

    u8 res = 0;
    if ((Cnt & (1<<15)) && !(Cnt & (1<<7)))
    {
        int dev = (Cnt >> 8) & 0x3;
        if (dev < SPIDevice_MAX)
        {
            res = Devices[dev]->Read();
        }
    }

    if (NtrSpi.read_data)
    {
        NtrSpiState s;
        FillNtrState(s);
        NtrSpi.read_data(NtrSpi.ctx, res, &s);
    }

    return res;
}

void SPIHost::WriteData(u8 val)
{
    if (NtrSpi.native && NtrSpi.native_write_data) // ntr-recomp
    {
        NtrSpi.native_write_data(NtrSpi.ctx, val, NDS.ARM7Timestamp);
        return;
    }
    NtrSpi.melonds_write_data_calls++;

    if (!(Cnt & (1<<15)) || (Cnt & (1<<7)))
    {
        if (NtrSpi.write_data)
        {
            NtrSpiState s;
            FillNtrState(s);
            NtrSpi.write_data(NtrSpi.ctx, val, false, 0, NDS.ARM7Timestamp, &s);
        }
        return;
    }

    Cnt |= (1<<7);

    int dev = (Cnt >> 8) & 0x3;
    if (dev < SPIDevice_MAX)
    {
        Devices[dev]->Write(val);
        if (!(Cnt & (1<<11))) // release chipselect
            Devices[dev]->Release();
    }
    else
    {
        Log(LogLevel::Warn, "SPI to unknown device %04X %02X\n", Cnt, val);
    }

    // SPI transfers one bit per cycle -> 8 cycles per byte
    u32 delay = 8 * (8 << (Cnt & 0x3));
    NDS.ScheduleEvent(Event_SPITransfer, false, delay, 0, 0);

    if (NtrSpi.write_data)
    {
        NtrSpiState s;
        FillNtrState(s);
        NtrSpi.write_data(NtrSpi.ctx, val, true, delay, NDS.ARM7Timestamp, &s);
    }
}

}