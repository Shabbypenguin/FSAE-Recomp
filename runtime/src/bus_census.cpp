#include "bus_census.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <vector>

namespace ntr {

thread_local BusCensus* BusCensus::active_census_ = nullptr;
thread_local BusOrigin BusCensus::active_origin_ = BusOrigin::Other;

namespace {
constexpr unsigned phase_index(BusPhase phase) { return static_cast<unsigned>(phase); }

void checked_increment(uint64_t& value, uint64_t amount = 1) {
    if (amount > std::numeric_limits<uint64_t>::max() - value) throw std::overflow_error("bus census counter overflow");
    value += amount;
}
} // namespace

BusCensus::OriginScope::OriginScope(BusCensus* census, BusOrigin origin) noexcept : census_(census) {
    if (!census_) return;
    previous_census_ = BusCensus::active_census_;
    previous_origin_ = BusCensus::active_origin_;
    BusCensus::active_census_ = census;
    BusCensus::active_origin_ = origin;
    ++census_->active_scopes_;
}

BusCensus::OriginScope::~OriginScope() {
    if (!census_) return;
    --census_->active_scopes_;
    BusCensus::active_census_ = previous_census_;
    BusCensus::active_origin_ = previous_origin_;
}

void BusCensus::record_access(BusCpu cpu, uint8_t width, BusDirection direction, uint32_t) {
    const BusOrigin origin = active_census_ == this ? active_origin_ : BusOrigin::Other;
    record_access(cpu, width, direction, 0, origin);
}

void BusCensus::record_access(BusCpu cpu, uint8_t width, BusDirection direction, uint32_t, BusOrigin origin) {
    record_access(cpu, width, direction, 0, origin, {});
}

void BusCensus::record_access(BusCpu cpu, uint8_t width, BusDirection direction, uint32_t address, BusOrigin origin,
                              std::string_view caller) {
    if (width != 1 && width != 2 && width != 4) throw std::invalid_argument("invalid bus access width");
    if (static_cast<unsigned>(origin) >= static_cast<unsigned>(BusOrigin::Count))
        throw std::invalid_argument("invalid bus census origin");
    const unsigned p = phase_index(phase_);
    Totals& total = origins_[p][static_cast<unsigned>(origin)][cpu == BusCpu::Arm9 ? 0 : 1]
                            [direction == BusDirection::Read ? 0 : 1];
    checked_increment(phase_events_[p]);
    checked_increment(total.events);
    checked_increment(total.bytes, width);
    if (origin == BusOrigin::Other && !caller.empty()) {
        Totals& named = other_callers_[{phase_, std::string(caller), cpu, direction}];
        checked_increment(named.events);
        checked_increment(named.bytes, width);
    }
}

void BusCensus::record_slow_path(BusCpu cpu, uint8_t width, BusDirection direction, uint32_t address) {
    if (width != 1 && width != 2 && width != 4) throw std::invalid_argument("invalid slow-path access width");
    const PageKey key{phase_, cpu, width, direction, address & 0xFFFFF000u};
    checked_increment(slow_pages_[key]);
}

void BusCensus::record_base_forward() {
    checked_increment(base_forward_delegations_[phase_index(phase_)]);
}

void BusCensus::record_map_write(uint8_t /*cpu*/, uint8_t old_val, uint8_t new_val) {
    const unsigned p = (phase_ == BusPhase::Boot) ? 0u : 1u;
    checked_increment(map_writes_[p]);
    if (old_val != new_val) {
        checked_increment(map_changes_[p]);
        if (phase_ == BusPhase::Running) checked_increment(map_changes_by_frame_[current_frame_]);
    } else {
        checked_increment(map_noops_[p]);
    }
}

void BusCensus::record_mbk_write(uint8_t /*cpu*/, uint8_t /*index*/, uint8_t old_val, uint8_t new_val) {
    const unsigned p = (phase_ == BusPhase::Boot) ? 0u : 1u;
    checked_increment(mbk_writes_[p]);
    if (old_val != new_val) {
        checked_increment(mbk_changes_[p]);
        if (phase_ == BusPhase::Running) checked_increment(mbk_changes_by_frame_[current_frame_]);
    } else {
        checked_increment(mbk_noops_[p]);
    }
}

void BusCensus::record_tcm_write(uint8_t /*cpu*/, uint32_t /*kind*/, uint32_t old_base, uint32_t new_base, uint32_t old_size, uint32_t new_size) {
    const unsigned p = (phase_ == BusPhase::Boot) ? 0u : 1u;
    checked_increment(tcm_writes_[p]);
    if (old_base != new_base || old_size != new_size) {
        checked_increment(tcm_changes_[p]);
        if (phase_ == BusPhase::Running) checked_increment(tcm_changes_by_frame_[current_frame_]);
    } else {
        checked_increment(tcm_noops_[p]);
    }
}

void BusCensus::record_sd_cmd(uint32_t host, uint32_t port, uint32_t cmd, uint32_t cmd_type, uint32_t /*param*/, bool has_dev) {
    checked_increment(sd_cmds_[{host, port, cmd, cmd_type, has_dev}]);
}

void BusCensus::record_sd_data(uint32_t host, bool write, uint32_t bytes) {
    const unsigned h = host ? 1u : 0u;
    if (write) {
        checked_increment(sd_tx_xfers_[h]);
        checked_increment(sd_tx_bytes_[h], bytes);
    } else {
        checked_increment(sd_rx_xfers_[h]);
        checked_increment(sd_rx_bytes_[h], bytes);
    }
}

void BusCensus::record_sd_irq(uint32_t host, uint32_t irq, bool raised_irq2) {
    if (irq < 0xFFFFFFFEu) checked_increment(sd_irq_status_[{host, irq}]);
    if (raised_irq2) checked_increment(sd_irq2_raised_[{host, irq}]);
}

void BusCensus::record_aes_start(uint32_t mode, uint32_t key_slot, uint32_t rem_blocks, uint32_t rem_extra,
                                 uint32_t in_dma_size, uint32_t out_dma_size, bool irq_en) {
    auto& st = aes_starts_[{mode, key_slot, in_dma_size, out_dma_size}];
    checked_increment(st.ops);
    if (rem_blocks == 0 && rem_extra == 0) checked_increment(st.zero_ops);
    checked_increment(st.blocks, rem_blocks);
    checked_increment(st.extra, rem_extra);
    if (irq_en) checked_increment(st.irq_en);
}

void BusCensus::record_aes_block(uint32_t kind) {
    if (kind < 4) checked_increment(aes_blocks_processed_[kind]);
}

void BusCensus::record_aes_fifo(bool write) {
    if (write) checked_increment(aes_fifo_writes_);
    else checked_increment(aes_fifo_reads_);
}

void BusCensus::record_aes_done(uint32_t mode, bool irq_raised) {
    if (mode < 4) {
        checked_increment(aes_done_[mode]);
        if (irq_raised) checked_increment(aes_done_irqs_[mode]);
    }
}

bool BusCensus::write_summary(std::ostream& out, std::string& error) const {
    if (active_scopes_ != 0) {
        error = "unbalanced bus census origin scopes";
        return false;
    }
    if (phase_events_[1] == 0) {
        error = "bus census has no running-phase gameplay records";
        return false;
    }
    for (unsigned p = 0; p < 2; ++p) {
        uint64_t sum = 0;
        for (const auto& origin : origins_[p]) {
            for (const auto& cpu : origin) {
                for (const Totals& total : cpu) {
                    if (total.events > std::numeric_limits<uint64_t>::max() - sum) {
                        error = "bus census reconciliation overflow";
                        return false;
                    }
                    sum += total.events;
                }
            }
        }
        if (sum != phase_events_[p]) {
            error = "bus census origin reconciliation failed";
            return false;
        }
    }
    using OtherBucket = std::tuple<BusPhase, BusCpu, BusDirection>;
    std::map<OtherBucket, Totals> named_other_totals;
    for (const auto& [key, total] : other_callers_) {
        const auto [phase, caller, cpu, direction] = key;
        (void)caller;
        Totals& named = named_other_totals[{phase, cpu, direction}];
        if (total.events > std::numeric_limits<uint64_t>::max() - named.events ||
            total.bytes > std::numeric_limits<uint64_t>::max() - named.bytes) {
            error = "bus census named OTHER caller total overflow";
            return false;
        }
        named.events += total.events;
        named.bytes += total.bytes;
    }
    for (const auto& [key, named] : named_other_totals) {
        const auto [phase, cpu, direction] = key;
        const Totals& other = origins_[phase_index(phase)][static_cast<unsigned>(BusOrigin::Other)]
                                     [cpu == BusCpu::Arm9 ? 0 : 1][direction == BusDirection::Read ? 0 : 1];
        if (named.events > other.events || named.bytes > other.bytes) {
            error = "bus census named OTHER caller reconciliation failed";
            return false;
        }
    }

    out << "NTR_BUS_CENSUS v1\n";
    if (base_forward_delegations_[0] > std::numeric_limits<uint64_t>::max() - base_forward_delegations_[1]) {
        error = "bus census delegation count overflow";
        return false;
    }
    out << "base_forward_delegations=" << base_forward_delegations_[0] + base_forward_delegations_[1] << '\n';
    if (phase_events_[1] > std::numeric_limits<uint64_t>::max() - phase_events_[0]) {
        error = "bus census total event count overflow";
        return false;
    }
    out << "bus_events=" << phase_events_[0] + phase_events_[1] << '\n';
    for (unsigned p = 0; p < 2; ++p) {
        const char* phase = p == 0 ? "boot" : "running";
        out << "phase=" << phase << " base_forward_delegations=" << base_forward_delegations_[p] << '\n';
        for (unsigned o = 0; o < static_cast<unsigned>(BusOrigin::Count); ++o) {
            uint64_t events = 0, bytes = 0;
            for (const auto& cpu : origins_[p][o])
                for (const Totals& total : cpu) {
                    if (total.events > std::numeric_limits<uint64_t>::max() - events ||
                        total.bytes > std::numeric_limits<uint64_t>::max() - bytes) {
                        error = "bus census origin total overflow";
                        return false;
                    }
                    events += total.events;
                    bytes += total.bytes;
                }
            out << "phase=" << phase << " origin=" << bus_origin_name(static_cast<BusOrigin>(o))
                << " events=" << events << " bytes=" << bytes;
            for (unsigned c = 0; c < 2; ++c)
                for (unsigned d = 0; d < 2; ++d) {
                    const Totals& total = origins_[p][o][c][d];
                    out << ' ' << (c == 0 ? "arm9" : "arm7") << '_' << (d == 0 ? "read" : "write")
                        << "_events=" << total.events << ' ' << (c == 0 ? "arm9" : "arm7") << '_'
                        << (d == 0 ? "read" : "write") << "_bytes=" << total.bytes;
                }
            out << '\n';
        }
    }
    for (const auto& [key, total] : other_callers_) {
        const auto [phase, caller, cpu, direction] = key;
        out << "other_caller phase=" << (phase == BusPhase::Boot ? "boot" : "running")
            << " caller=" << caller << " cpu=" << bus_cpu_name(cpu)
            << " direction=" << bus_direction_name(direction) << " events=" << total.events
            << " bytes=" << total.bytes << '\n';
    }

    constexpr std::array<uint8_t, 3> widths = {1, 2, 4};
    uint64_t slow_totals[2][2][3][2]{};
    for (const auto& [key, count] : slow_pages_) {
        const auto [phase, cpu, width, direction, page] = key;
        (void)page;
        const unsigned wi = width == 1 ? 0 : width == 2 ? 1 : 2;
        uint64_t& total = slow_totals[phase_index(phase)][cpu == BusCpu::Arm9 ? 0 : 1][wi]
                                    [direction == BusDirection::Read ? 0 : 1];
        if (count > std::numeric_limits<uint64_t>::max() - total) {
            error = "bus census slow-path total overflow";
            return false;
        }
        total += count;
    }
    for (unsigned p = 0; p < 2; ++p) {
        const char* phase = p == 0 ? "boot" : "running";
        for (unsigned c = 0; c < 2; ++c)
            for (unsigned w = 0; w < widths.size(); ++w)
                for (unsigned d = 0; d < 2; ++d)
                    out << "slow_path phase=" << phase << " cpu=" << (c == 0 ? "ARM9" : "ARM7")
                        << " width=" << unsigned(widths[w]) << " direction=" << (d == 0 ? "read" : "write")
                        << " accesses=" << slow_totals[p][c][w][d] << '\n';
    }

    std::vector<std::pair<PageKey, uint64_t>> pages(slow_pages_.begin(), slow_pages_.end());
    std::sort(pages.begin(), pages.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second > b.second;
        return a.first < b.first;
    });
    if (pages.size() > 32) pages.resize(32);
    for (const auto& [key, count] : pages) {
        const auto [phase, cpu, width, direction, page] = key;
        out << "slow_page phase=" << (phase == BusPhase::Boot ? "boot" : "running")
            << " cpu=" << bus_cpu_name(cpu) << " width=" << unsigned(width)
            << " direction=" << bus_direction_name(direction) << " page=";
        constexpr char hex[] = "0123456789ABCDEF";
        for (int shift = 28; shift >= 0; shift -= 4) out.put(hex[(page >> shift) & 0xF]);
        out << " accesses=" << count << '\n';
    }
    // MAP_WRITE / MAP_CHANGE (WRAMCNT only in this slice).
    out << "MAP_WRITE boot=" << map_writes_[0] << " running=" << map_writes_[1]
        << " total=" << (map_writes_[0] + map_writes_[1]) << '\n';
    out << "MAP_CHANGE boot=" << map_changes_[0] << " running=" << map_changes_[1]
        << " total=" << (map_changes_[0] + map_changes_[1]) << '\n';
    out << "MAP_NOOP boot=" << map_noops_[0] << " running=" << map_noops_[1]
        << " total=" << (map_noops_[0] + map_noops_[1]) << '\n';
    if (!map_changes_by_frame_.empty()) {
        out << "MAP_CHANGE_BY_FRAME";
        for (const auto& kv : map_changes_by_frame_) out << ' ' << kv.first << ':' << kv.second;
        out << '\n';
    }
    if (map_writes_[0] + map_writes_[1] != map_changes_[0] + map_changes_[1] + map_noops_[0] + map_noops_[1]) {
        error = "map write accounting does not reconcile";
        return false;
    }
    out << "MBK_WRITE boot=" << mbk_writes_[0] << " running=" << mbk_writes_[1]
        << " total=" << (mbk_writes_[0] + mbk_writes_[1]) << '\n';
    out << "MBK_CHANGE boot=" << mbk_changes_[0] << " running=" << mbk_changes_[1]
        << " total=" << (mbk_changes_[0] + mbk_changes_[1]) << '\n';
    out << "MBK_NOOP boot=" << mbk_noops_[0] << " running=" << mbk_noops_[1]
        << " total=" << (mbk_noops_[0] + mbk_noops_[1]) << '\n';
    if (!mbk_changes_by_frame_.empty()) {
        out << "MBK_CHANGE_BY_FRAME";
        for (const auto& kv : mbk_changes_by_frame_) out << ' ' << kv.first << ':' << kv.second;
        out << '\n';
    }
    if (mbk_writes_[0] + mbk_writes_[1] != mbk_changes_[0] + mbk_changes_[1] + mbk_noops_[0] + mbk_noops_[1]) {
        error = "mbk write accounting does not reconcile";
        return false;
    }
    out << "TCM_WRITE boot=" << tcm_writes_[0] << " running=" << tcm_writes_[1]
        << " total=" << (tcm_writes_[0] + tcm_writes_[1]) << '\n';
    out << "TCM_CHANGE boot=" << tcm_changes_[0] << " running=" << tcm_changes_[1]
        << " total=" << (tcm_changes_[0] + tcm_changes_[1]) << '\n';
    out << "TCM_NOOP boot=" << tcm_noops_[0] << " running=" << tcm_noops_[1]
        << " total=" << (tcm_noops_[0] + tcm_noops_[1]) << '\n';
    if (!tcm_changes_by_frame_.empty()) {
        out << "TCM_CHANGE_BY_FRAME";
        for (const auto& kv : tcm_changes_by_frame_) out << ' ' << kv.first << ':' << kv.second;
        out << '\n';
    }
    if (tcm_writes_[0] + tcm_writes_[1] != tcm_changes_[0] + tcm_changes_[1] + tcm_noops_[0] + tcm_noops_[1]) {
        error = "tcm write accounting does not reconcile";
        return false;
    }

    // Storage census (SD/MMC, AES, virtual NAND)
    out << "STORAGE_CENSUS v1\n";
    uint64_t sd_cmd_total = 0;
    for (const auto& [key, count] : sd_cmds_) {
        const auto [host, port, cmd, cmd_type, has_dev] = key;
        sd_cmd_total += count;
        out << "sd_cmd host=" << host << " port=" << port << " cmd=" << cmd
            << " type=" << cmd_type << " dev=" << (has_dev ? 1 : 0) << " count=" << count << '\n';
    }
    out << "sd_cmd_total=" << sd_cmd_total << '\n';
    for (unsigned h = 0; h < 2; ++h) {
        out << "sd_data host=" << h
            << " rx_xfers=" << sd_rx_xfers_[h] << " rx_bytes=" << sd_rx_bytes_[h]
            << " tx_xfers=" << sd_tx_xfers_[h] << " tx_bytes=" << sd_tx_bytes_[h] << '\n';
    }
    for (const auto& [key, count] : sd_irq_status_) {
        const auto [host, irq] = key;
        out << "sd_irq_status host=" << host << " bit=" << irq << " count=" << count << '\n';
    }
    for (const auto& [key, count] : sd_irq2_raised_) {
        const auto [host, irq] = key;
        if (irq == 0xFFFFFFFFu)
            out << "sd_irq2_raised host=" << host << " bit=unmask count=" << count << '\n';
        else if (irq == 0xFFFFFFFEu)
            out << "sd_irq2_raised host=" << host << " bit=data32 count=" << count << '\n';
        else
            out << "sd_irq2_raised host=" << host << " bit=" << irq << " count=" << count << '\n';
    }

    uint64_t aes_ops_total = 0, aes_blocks_req = 0, aes_extra_req = 0;
    for (const auto& [key, st] : aes_starts_) {
        const auto [mode, key_slot, in_dma, out_dma] = key;
        aes_ops_total += st.ops;
        aes_blocks_req += st.blocks;
        aes_extra_req += st.extra;
        out << "aes_start mode=" << mode << " key_slot=" << key_slot
            << " in_dma=" << in_dma << " out_dma=" << out_dma
            << " ops=" << st.ops << " zero_ops=" << st.zero_ops
            << " blocks=" << st.blocks << " extra=" << st.extra
            << " irq_en=" << st.irq_en << '\n';
    }
    const uint64_t aes_blocks_proc = aes_blocks_processed_[1] + aes_blocks_processed_[2] + aes_blocks_processed_[3];
    out << "aes_totals ops=" << aes_ops_total
        << " blocks_req=" << aes_blocks_req << " blocks_proc=" << aes_blocks_proc
        << " extra_req=" << aes_extra_req << " extra_proc=" << aes_blocks_processed_[0]
        << " fifo_reads=" << aes_fifo_reads_ << " fifo_writes=" << aes_fifo_writes_ << '\n';
    for (unsigned m = 0; m < 4; ++m) {
        if (aes_done_[m] || aes_done_irqs_[m])
            out << "aes_done mode=" << m << " count=" << aes_done_[m] << " irqs=" << aes_done_irqs_[m] << '\n';
    }
    if (aes_blocks_proc > aes_blocks_req || aes_blocks_processed_[0] > aes_extra_req) {
        error = "aes processed blocks exceed requested blocks";
        return false;
    }

    if (has_vnand_stats_) {
        out << "vnand blank_save_created=" << (vnand_stats_.blank_save_created ? 1 : 0)
            << " app_size=" << vnand_stats_.app_size << " save_size=" << vnand_stats_.save_size
            << " read_calls=" << vnand_stats_.read_calls << " read_bytes=" << vnand_stats_.read_bytes
            << " write_calls=" << vnand_stats_.write_calls << " write_bytes=" << vnand_stats_.write_bytes
            << " read_overlay_hits=" << vnand_stats_.read_overlay_hits
            << " save_take_calls=" << vnand_stats_.save_take_calls
            << " save_bytes_taken=" << vnand_stats_.save_bytes_taken << '\n';
        for (unsigned r = 0; r < static_cast<unsigned>(vnand::Region::Count); ++r) {
            const uint64_t rs = vnand_stats_.read_sectors[r];
            const uint64_t ws = vnand_stats_.write_sectors[r];
            if (rs || ws) {
                out << "vnand_region name=" << vnand::region_name(static_cast<vnand::Region>(r))
                    << " read_sectors=" << rs << " write_sectors=" << ws << '\n';
            }
        }
    }

    if (!out) {
        error = "bus census summary sink write failed";
        return false;
    }
    return true;
}

const char* bus_origin_name(BusOrigin origin) noexcept {
    constexpr std::array<const char*, static_cast<unsigned>(BusOrigin::Count)> names = {
        "CPU_SLOW", "DMA", "NDMA", "SPU_FETCH", "SPU_CAPTURE", "INTERP9",
        "INTERP7", "CP15_FILL", "HLE7", "BOOT", "DSP", "OTHER"};
    const auto i = static_cast<unsigned>(origin);
    return i < names.size() ? names[i] : "OTHER";
}

const char* bus_cpu_name(BusCpu cpu) noexcept { return cpu == BusCpu::Arm9 ? "ARM9" : "ARM7"; }
const char* bus_direction_name(BusDirection direction) noexcept { return direction == BusDirection::Read ? "read" : "write"; }

} // namespace ntr
