#pragma once

#include <cstdint>
#include <iosfwd>
#include <map>
#include <string>
#include <string_view>
#include <tuple>

#include "vnand.hpp"

namespace ntr {

enum class BusCpu : uint8_t { Arm9, Arm7 };
enum class BusDirection : uint8_t { Read, Write };
enum class BusPhase : uint8_t { Boot, Running };
enum class BusOrigin : uint8_t {
    CpuSlow,
    Dma,
    Ndma,
    SpuFetch,
    SpuCapture,
    Interp9,
    Interp7,
    Cp15Fill,
    Hle7,
    Boot,
    Dsp,
    Other,
    Count
};

class BusCensus {
  public:
    class OriginScope {
      public:
        OriginScope(BusCensus* census, BusOrigin origin) noexcept;
        OriginScope(BusCensus& census, BusOrigin origin) noexcept : OriginScope(&census, origin) {}
        ~OriginScope();
        OriginScope(const OriginScope&) = delete;
        OriginScope& operator=(const OriginScope&) = delete;

      private:
        BusCensus* census_ = nullptr;
        BusCensus* previous_census_ = nullptr;
        BusOrigin previous_origin_ = BusOrigin::Other;
    };

    void set_phase(BusPhase phase) noexcept { phase_ = phase; }
    void set_frame(uint64_t frame) noexcept { current_frame_ = frame; }
    void record(BusCpu cpu, uint8_t width, BusDirection direction, uint32_t address) {
        record_access(cpu, width, direction, address);
    }
    void record_access(BusCpu cpu, uint8_t width, BusDirection direction, uint32_t address);
    void record_access(BusCpu cpu, uint8_t width, BusDirection direction, uint32_t address, BusOrigin origin);
    void record_access(BusCpu cpu, uint8_t width, BusDirection direction, uint32_t address, BusOrigin origin,
                       std::string_view caller);
    void record_slow_path(BusCpu cpu, uint8_t width, BusDirection direction, uint32_t address);
    void record_base_forward();
    void record_map_write(uint8_t cpu, uint8_t old_val, uint8_t new_val);
    void record_mbk_write(uint8_t cpu, uint8_t index, uint8_t old_val, uint8_t new_val);
    void record_tcm_write(uint8_t cpu, uint32_t kind, uint32_t old_base, uint32_t new_base, uint32_t old_size, uint32_t new_size);
    void record_sd_cmd(uint32_t host, uint32_t port, uint32_t cmd, uint32_t cmd_type, uint32_t param, bool has_dev);
    void record_sd_data(uint32_t host, bool write, uint32_t bytes);
    void record_sd_irq(uint32_t host, uint32_t irq, bool raised_irq2);
    void record_aes_start(uint32_t mode, uint32_t key_slot, uint32_t rem_blocks, uint32_t rem_extra,
                          uint32_t in_dma_size, uint32_t out_dma_size, bool irq_en);
    void record_aes_block(uint32_t kind);
    void record_aes_fifo(bool write);
    void record_aes_done(uint32_t mode, bool irq_raised);
    void set_vnand_stats(const vnand::Stats& stats) noexcept { vnand_stats_ = stats; has_vnand_stats_ = true; }
    bool write_summary(std::ostream& out, std::string& error) const;

  private:
    using PageKey = std::tuple<BusPhase, BusCpu, uint8_t, BusDirection, uint32_t>;
    struct Totals {
        uint64_t events = 0;
        uint64_t bytes = 0;
    };

    static thread_local BusCensus* active_census_;
    static thread_local BusOrigin active_origin_;
    BusPhase phase_ = BusPhase::Boot;
    uint64_t active_scopes_ = 0;
    uint64_t base_forward_delegations_[2]{};
    uint64_t phase_events_[2]{};
    Totals origins_[2][static_cast<unsigned>(BusOrigin::Count)][2][2]{};
    std::map<PageKey, uint64_t> slow_pages_;
    using OtherKey = std::tuple<BusPhase, std::string, BusCpu, BusDirection>;
    std::map<OtherKey, Totals> other_callers_;
    uint64_t current_frame_ = 0;
    uint64_t map_writes_[2]{};   // boot, running
    uint64_t map_changes_[2]{};  // old != new
    uint64_t map_noops_[2]{};    // old == new
    std::map<uint64_t, uint64_t> map_changes_by_frame_;
    uint64_t mbk_writes_[2]{};
    uint64_t mbk_changes_[2]{};
    uint64_t mbk_noops_[2]{};
    std::map<uint64_t, uint64_t> mbk_changes_by_frame_;
    uint64_t tcm_writes_[2]{};
    uint64_t tcm_changes_[2]{};
    uint64_t tcm_noops_[2]{};
    std::map<uint64_t, uint64_t> tcm_changes_by_frame_;

    // Storage census (SD/MMC, AES, virtual NAND)
    using SdCmdKey = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, bool>; // host, port, cmd, cmd_type, has_dev
    std::map<SdCmdKey, uint64_t> sd_cmds_;
    uint64_t sd_rx_xfers_[2]{};
    uint64_t sd_rx_bytes_[2]{};
    uint64_t sd_tx_xfers_[2]{};
    uint64_t sd_tx_bytes_[2]{};
    std::map<std::tuple<uint32_t, uint32_t>, uint64_t> sd_irq_status_;
    std::map<std::tuple<uint32_t, uint32_t>, uint64_t> sd_irq2_raised_;

    struct AesStartStats {
        uint64_t ops = 0;
        uint64_t zero_ops = 0;
        uint64_t blocks = 0;
        uint64_t extra = 0;
        uint64_t irq_en = 0;
    };
    using AesStartKey = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t>; // mode, key_slot, in_dma_size, out_dma_size
    std::map<AesStartKey, AesStartStats> aes_starts_;
    uint64_t aes_blocks_processed_[4]{}; // 0=CCM_Extra, 1=CCM_Decrypt, 2=CCM_Encrypt, 3=CTR
    uint64_t aes_fifo_reads_ = 0;
    uint64_t aes_fifo_writes_ = 0;
    uint64_t aes_done_[4]{};
    uint64_t aes_done_irqs_[4]{};
    bool has_vnand_stats_ = false;
    vnand::Stats vnand_stats_{};

    friend class OriginScope;
};

const char* bus_origin_name(BusOrigin origin) noexcept;
const char* bus_cpu_name(BusCpu cpu) noexcept;
const char* bus_direction_name(BusDirection direction) noexcept;

} // namespace ntr
