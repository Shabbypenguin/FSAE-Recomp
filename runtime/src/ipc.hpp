#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace ntr {

// Pure, melonDS-free model of the NDS IPC (PXI) registers and bidirectional 16-word FIFOs.
// Matches melonDS::NDS IPCSYNC, IPCFIFOCNT, IPCFIFOSEND, and IPCFIFORECV behaviour exactly.
class Ipc {
public:
    static constexpr uint32_t kNumCpus = 2;
    static constexpr uint32_t kFifoDepth = 16;

    // IRQ numbers matching melonDS::IRQ_IPCSync / IRQ_IPCSendDone / IRQ_IPCRecv.
    static constexpr uint32_t kIrqIpcSync = 16;
    static constexpr uint32_t kIrqIpcSendDone = 17;
    static constexpr uint32_t kIrqIpcRecv = 18;

    struct IrqEvent {
        uint32_t cpu = 0;        // 0 = ARM9, 1 = ARM7
        uint32_t irq = 0;        // kIrqIpcSync / kIrqIpcSendDone / kIrqIpcRecv
        uint64_t timestamp = 0;  // ARM9Timestamp >> ARM9ClockShift (cpu 0) or ARM7Timestamp (cpu 1)
    };

    struct Fifo {
        std::array<uint32_t, kFifoDepth> entries {};
        uint32_t num_occupied = 0;
        uint32_t read_pos = 0;
        uint32_t write_pos = 0;

        void clear();
        void write(uint32_t val);
        uint32_t read();
        uint32_t peek() const { return entries[read_pos]; }
        uint32_t peek_at(uint32_t offset) const {
            uint32_t pos = read_pos + offset;
            if (pos >= kFifoDepth) pos -= kFifoDepth;
            return entries[pos];
        }
        uint32_t level() const { return num_occupied; }
        bool empty() const { return num_occupied == 0; }
        bool full() const { return num_occupied >= kFifoDepth; }
    };

    Ipc();

    void reset();

    uint8_t read_sync8(uint32_t cpu, uint32_t byte_offset) const;
    uint16_t read_sync16(uint32_t cpu) const;
    void write_sync8_hi(uint32_t cpu, uint8_t val, uint64_t timestamp, std::vector<IrqEvent>& irqs);
    void write_sync16(uint32_t cpu, uint16_t val, uint64_t timestamp, std::vector<IrqEvent>& irqs);

    uint16_t read_fifo_cnt(uint32_t cpu) const;
    void write_fifo_cnt(uint32_t cpu, uint16_t val, uint64_t timestamp, std::vector<IrqEvent>& irqs);

    void write_fifo_send(uint32_t cpu, uint32_t val, uint64_t timestamp, std::vector<IrqEvent>& irqs);
    uint32_t read_fifo_recv(uint32_t cpu, uint64_t timestamp, std::vector<IrqEvent>& irqs);

    // Adopt a complete state: used in native mode after a savestate load, where melonDS's own
    // fields are the storage of record and this is the pull side of the mirror.
    void load_state(const uint16_t sync[2], const uint16_t fifo_cnt[2], const Fifo fifo[2]);

    uint16_t sync_raw(uint32_t cpu) const { return sync_[cpu & 1u]; }
    uint16_t fifo_cnt_raw(uint32_t cpu) const { return fifo_cnt_[cpu & 1u]; }
    const Fifo& fifo(uint32_t cpu) const { return fifo_[cpu & 1u]; }

private:
    std::array<uint16_t, kNumCpus> sync_ {};      // [0] = IPCSync9, [1] = IPCSync7
    std::array<uint16_t, kNumCpus> fifo_cnt_ {};  // [0] = IPCFIFOCnt9, [1] = IPCFIFOCnt7
    std::array<Fifo, kNumCpus> fifo_ {};          // [0] = IPCFIFO9 (ARM9->ARM7), [1] = IPCFIFO7 (ARM7->ARM9)
};

}  // namespace ntr
