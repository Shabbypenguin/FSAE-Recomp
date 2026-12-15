#include "dma.hpp"

namespace ntr {

Dma::Dma() {
    reset();
}

void Dma::reset() {
    for (uint32_t id = 0; id < kNumChannels; id++) {
        Channel& c = ch_[id];
        c = {};
        c.cpu = id >> 2;
        c.num = id & 3u;
        if (c.cpu == 0) {
            c.count_mask = 0x001FFFFFu;
        } else {
            c.count_mask = (c.num == 3) ? 0x0000FFFFu : 0x00003FFFu;
        }
    }
}

void Dma::write_src(uint32_t id, uint32_t val) {
    if (id >= kNumChannels) return;
    ch_[id].src_addr = val;
}

void Dma::write_dst(uint32_t id, uint32_t val) {
    if (id >= kNumChannels) return;
    ch_[id].dst_addr = val;
}

bool Dma::write_cnt(uint32_t id, uint32_t val, bool auto_start) {
    if (id >= kNumChannels) return false;
    Channel& c = ch_[id];
    const uint32_t old_cnt = c.cnt;
    c.cnt = val;

    if (!(old_cnt & 0x80000000u) && (val & 0x80000000u)) {
        c.cur_src_addr = c.src_addr;
        c.cur_dst_addr = c.dst_addr;

        switch (c.cnt & 0x00600000u) {
        case 0x00000000u: c.dst_addr_inc = 1; break;
        case 0x00200000u: c.dst_addr_inc = -1; break;
        case 0x00400000u: c.dst_addr_inc = 0; break;
        case 0x00600000u: c.dst_addr_inc = 1; break;
        }

        switch (c.cnt & 0x01800000u) {
        case 0x00000000u: c.src_addr_inc = 1; break;
        case 0x00800000u: c.src_addr_inc = -1; break;
        case 0x01000000u: c.src_addr_inc = 0; break;
        case 0x01800000u: c.src_addr_inc = 1; break;
        }

        if (c.cpu == 0) {
            c.start_mode = (c.cnt >> 27) & 0x7u;
        } else {
            c.start_mode = ((c.cnt >> 28) & 0x3u) | 0x10u;
        }

        if (auto_start && (c.start_mode & 0x7u) == 0) {
            return start(id);
        }
    }
    return false;
}

bool Dma::start(uint32_t id) {
    if (id >= kNumChannels) return false;
    Channel& c = ch_[id];
    if (c.running) return false;

    if (!c.in_progress) {
        c.rem_count = c.cnt & c.count_mask;
        if (!c.rem_count) {
            c.rem_count = c.count_mask + 1u;
        }
    }

    if (c.start_mode == 0x07u && c.rem_count > 112u) {
        c.iter_count = 112u;
    } else {
        c.iter_count = c.rem_count;
    }

    if ((c.cnt & 0x01800000u) == 0x01800000u) {
        c.cur_src_addr = c.src_addr;
    }
    if ((c.cnt & 0x00600000u) == 0x00600000u) {
        c.cur_dst_addr = c.dst_addr;
    }

    c.is_gxfifo_dma = (c.cpu == 0 && (c.cur_src_addr >> 24) == 0x02u &&
                       c.cur_dst_addr == 0x04000400u && c.dst_addr_inc == 0);

    c.running = 2;
    c.in_progress = true;
    return true;
}

void Dma::stop_if_needed(uint32_t id, uint32_t mode) {
    if (id >= kNumChannels) return;
    Channel& c = ch_[id];
    if (mode == c.start_mode) {
        c.cnt &= ~0x80000000u;
    }
}

void Dma::stall_if_running(uint32_t id) {
    if (id >= kNumChannels) return;
    Channel& c = ch_[id];
    if (c.executing) {
        c.stall = true;
    }
}

void Dma::begin_run(uint32_t id) {
    if (id >= kNumChannels) return;
    Channel& c = ch_[id];
    c.executing = true;
    c.running = 1;
}

void Dma::step_unit(uint32_t id, uint32_t width_bytes) {
    if (id >= kNumChannels) return;
    Channel& c = ch_[id];
    const uint32_t shift = (width_bytes == 4) ? 2u : 1u;
    c.cur_src_addr += uint32_t(c.src_addr_inc * int32_t(1u << shift));
    c.cur_dst_addr += uint32_t(c.dst_addr_inc * int32_t(1u << shift));
    c.iter_count--;
    c.rem_count--;
}

bool Dma::end_run(uint32_t id, uint64_t timestamp, std::vector<IrqEvent>& irqs) {
    if (id >= kNumChannels) return false;
    Channel& c = ch_[id];
    c.executing = false;
    c.stall = false;

    if (c.rem_count) {
        if (c.iter_count == 0) {
            c.running = 0;
        }
        return false;
    }

    if (!(c.cnt & (1u << 25))) {
        c.cnt &= ~(1u << 31);
    }
    if (c.cnt & (1u << 30)) {
        irqs.push_back({c.cpu, kIrqDma0 + c.num, timestamp});
    }

    c.running = 0;
    c.in_progress = false;
    return true;
}

void Dma::set_channel(uint32_t id, const Channel& c) {
    if (id >= kNumChannels) return;
    ch_[id] = c;
    ch_[id].cpu = id >> 2;
    ch_[id].num = id & 3u;
    ch_[id].count_mask = (ch_[id].cpu == 0) ? 0x001FFFFFu
                                            : ((ch_[id].num == 3) ? 0x0000FFFFu : 0x00003FFFu);
}

}  // namespace ntr
