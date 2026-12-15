#include "ipc.hpp"

namespace ntr {

void Ipc::Fifo::clear() {
    num_occupied = 0;
    read_pos = 0;
    write_pos = 0;
    entries[0] = 0;
}

void Ipc::Fifo::write(uint32_t val) {
    if (full()) return;
    entries[write_pos] = val;
    write_pos++;
    if (write_pos >= kFifoDepth) write_pos = 0;
    num_occupied++;
}

uint32_t Ipc::Fifo::read() {
    if (empty()) {
        return entries[((read_pos == 0) ? kFifoDepth : read_pos) - 1];
    }
    const uint32_t ret = entries[read_pos];
    read_pos++;
    if (read_pos >= kFifoDepth) read_pos = 0;
    num_occupied--;
    return ret;
}

Ipc::Ipc() {
    reset();
}

void Ipc::load_state(const uint16_t sync[2], const uint16_t fifo_cnt[2], const Fifo fifo[2]) {
    for (uint32_t c = 0; c < kNumCpus; c++) {
        sync_[c] = sync[c];
        fifo_cnt_[c] = fifo_cnt[c];
        fifo_[c] = fifo[c];
    }
}

void Ipc::reset() {
    sync_.fill(0);
    fifo_cnt_.fill(0);
    for (auto& f : fifo_) {
        f.entries.fill(0);
        f.clear();
    }
}

uint8_t Ipc::read_sync8(uint32_t cpu, uint32_t byte_offset) const {
    if (cpu > 1) return 0;
    return (byte_offset & 1u) ? uint8_t(sync_[cpu] >> 8) : uint8_t(sync_[cpu] & 0xFFu);
}

uint16_t Ipc::read_sync16(uint32_t cpu) const {
    if (cpu > 1) return 0;
    return sync_[cpu];
}

void Ipc::write_sync8_hi(uint32_t cpu, uint8_t val, uint64_t timestamp, std::vector<IrqEvent>& irqs) {
    if (cpu > 1) return;
    const uint32_t other = cpu ^ 1u;
    sync_[other] &= 0xFFF0u;
    sync_[other] |= uint16_t(val & 0x0Fu);
    sync_[cpu] &= 0xB0FFu;
    sync_[cpu] |= uint16_t((val & 0x4Fu) << 8);
    if ((val & 0x20u) && (sync_[other] & 0x4000u)) {
        irqs.push_back({other, kIrqIpcSync, timestamp});
    }
}

void Ipc::write_sync16(uint32_t cpu, uint16_t val, uint64_t timestamp, std::vector<IrqEvent>& irqs) {
    if (cpu > 1) return;
    write_sync8_hi(cpu, uint8_t((val >> 8) & 0xFFu), timestamp, irqs);
}

uint16_t Ipc::read_fifo_cnt(uint32_t cpu) const {
    if (cpu > 1) return 0;
    const uint32_t other = cpu ^ 1u;
    uint16_t val = fifo_cnt_[cpu];
    if (fifo_[cpu].empty())     val |= 0x0001u;
    else if (fifo_[cpu].full()) val |= 0x0002u;
    if (fifo_[other].empty())     val |= 0x0100u;
    else if (fifo_[other].full()) val |= 0x0200u;
    return val;
}

void Ipc::write_fifo_cnt(uint32_t cpu, uint16_t val, uint64_t timestamp, std::vector<IrqEvent>& irqs) {
    if (cpu > 1) return;
    const uint32_t other = cpu ^ 1u;
    if (val & 0x0008u) {
        fifo_[cpu].clear();
    }
    if ((val & 0x0004u) && !(fifo_cnt_[cpu] & 0x0004u) && fifo_[cpu].empty()) {
        irqs.push_back({cpu, kIrqIpcSendDone, timestamp});
    }
    if ((val & 0x0400u) && !(fifo_cnt_[cpu] & 0x0400u) && !fifo_[other].empty()) {
        irqs.push_back({cpu, kIrqIpcRecv, timestamp});
    }
    if (val & 0x4000u) {
        fifo_cnt_[cpu] &= uint16_t(~0x4000u);
    }
    fifo_cnt_[cpu] = uint16_t((val & 0x8404u) | (fifo_cnt_[cpu] & 0x4000u));
}

void Ipc::write_fifo_send(uint32_t cpu, uint32_t val, uint64_t timestamp, std::vector<IrqEvent>& irqs) {
    if (cpu > 1) return;
    const uint32_t other = cpu ^ 1u;
    if (fifo_cnt_[cpu] & 0x8000u) {
        if (fifo_[cpu].full()) {
            fifo_cnt_[cpu] |= 0x4000u;
        } else {
            const bool was_empty = fifo_[cpu].empty();
            fifo_[cpu].write(val);
            if ((fifo_cnt_[other] & 0x0400u) && was_empty) {
                irqs.push_back({other, kIrqIpcRecv, timestamp});
            }
        }
    }
}

uint32_t Ipc::read_fifo_recv(uint32_t cpu, uint64_t timestamp, std::vector<IrqEvent>& irqs) {
    if (cpu > 1) return 0;
    const uint32_t other = cpu ^ 1u;
    if (fifo_cnt_[cpu] & 0x8000u) {
        uint32_t ret;
        if (fifo_[other].empty()) {
            fifo_cnt_[cpu] |= 0x4000u;
            ret = fifo_[other].peek();
        } else {
            ret = fifo_[other].read();
            if (fifo_[other].empty() && (fifo_cnt_[other] & 0x0004u)) {
                irqs.push_back({other, kIrqIpcSendDone, timestamp});
            }
        }
        return ret;
    }
    return fifo_[other].peek();
}

}  // namespace ntr
