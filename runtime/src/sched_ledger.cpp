#include "sched_ledger.hpp"

#include "NDS.h"

namespace ntr {

namespace {

static_assert(SchedLedger::kMaxEvents == melonDS::Event_MAX, "kMaxEvents must match melonDS::Event_MAX");

constexpr const char* kEventNames[SchedLedger::kMaxEvents] = {
    "LCD",                  // 0
    "SPU",                  // 1
    "Wifi",                 // 2
    "RTC",                  // 3
    "DisplayFIFO",          // 4
    "CartROMTransfer9",     // 5
    "CartSPITransfer9",     // 6
    "CartROMTransfer7",     // 7
    "CartSPITransfer7",     // 8
    "SPITransfer",          // 9
    "Div",                  // 10
    "Sqrt",                 // 11
    "DSi_SDMMCTransfer",    // 12
    "DSi_SDIOTransfer",     // 13
    "DSi_NWifi",            // 14
    "DSi_CamIRQ",           // 15
    "DSi_CamTransfer",      // 16
    "DSi_DSP",              // 17
    "DSi_DSPHLE",           // 18
    "DSi_Cart2ROMTransfer9",// 19
    "DSi_Cart2SPITransfer9",// 20
    "DSi_Cart2ROMTransfer7",// 21
    "DSi_Cart2SPITransfer7",// 22
    "DSi_Cart1Power",       // 23
    "DSi_Cart2Power",       // 24
};

constexpr const char* kBucketLabels[SchedLedger::kNumBuckets] = {
    "0", "1-7", "8-31", "32-127", "128-511", "512-2047", "2048-8191", "8192+"
};

inline uint64_t fnv1a_u64(uint64_t h, uint64_t v) {
    for (int i = 0; i < 8; i++) {
        h ^= (v >> (i * 8)) & 0xFFu;
        h *= 1099511628211ull;
    }
    return h;
}

inline uint64_t fnv1a_u32(uint64_t h, uint32_t v) {
    for (int i = 0; i < 4; i++) {
        h ^= (v >> (i * 8)) & 0xFFu;
        h *= 1099511628211ull;
    }
    return h;
}

}  // namespace

uint32_t SchedLedger::lateness_bucket(uint64_t lat) {
    if (lat == 0) return 0;
    if (lat <= 7) return 1;
    if (lat <= 31) return 2;
    if (lat <= 127) return 3;
    if (lat <= 511) return 4;
    if (lat <= 2047) return 5;
    if (lat <= 8191) return 6;
    return 7;
}

SchedLedger::SchedLedger(const std::string& path) : path_(path) {
    fp_ = std::fopen(path.c_str(), "wb");
    if (!fp_) {
        std::fprintf(stderr, "sched ledger: cannot open %s for writing\n", path.c_str());
        return;
    }
    std::setvbuf(fp_, nullptr, _IOFBF, 1u << 20);
    std::fprintf(fp_, "# NTR_SCHED_LEDGER v1\n");
    std::fprintf(fp_, "# WARNING: Only valid for a non-replaying run (no NTR_STATE_TEST, KQ9E_NET_ROLLBACK=0).\n");
    std::fprintf(fp_, "# Replayed frames are recorded twice and double-counted in the summary.\n");
    std::fprintf(fp_, "# D <sys_timestamp> <event_id> <funcid> <param> <lateness>\n");
}

SchedLedger::~SchedLedger() {
    finish();
}

void SchedLedger::on_schedule(void* ctx, uint32_t id, bool /*periodic*/, int32_t /*delay*/,
                              uint32_t /*funcid*/, uint32_t /*param*/, uint32_t /*curcpu*/,
                              uint64_t /*arm9ts*/, uint64_t /*arm7ts*/, uint64_t /*deadline*/) {
    auto* self = static_cast<SchedLedger*>(ctx);
    if (!self || !self->fp_ || id >= kMaxEvents) return;
    self->stats_[id].sched++;
}

void SchedLedger::on_schedule_dropped(void* ctx, uint32_t id, bool /*periodic*/, int32_t /*delay*/,
                                      uint32_t /*funcid*/, uint32_t /*param*/, uint32_t /*curcpu*/,
                                      uint64_t /*arm9ts*/, uint64_t /*arm7ts*/) {
    auto* self = static_cast<SchedLedger*>(ctx);
    if (!self || !self->fp_ || id >= kMaxEvents) return;
    self->stats_[id].dropped++;
}

void SchedLedger::on_cancel(void* ctx, uint32_t id) {
    auto* self = static_cast<SchedLedger*>(ctx);
    if (!self || !self->fp_ || id >= kMaxEvents) return;
    self->stats_[id].cancel++;
}

void SchedLedger::on_dispatch(void* ctx, uint32_t id, uint64_t timestamp, uint64_t deadline,
                              uint32_t funcid, uint32_t param) {
    auto* self = static_cast<SchedLedger*>(ctx);
    if (!self || !self->fp_ || id >= kMaxEvents) return;

    const uint64_t lateness = timestamp - deadline;
    EventStats& st = self->stats_[id];
    st.dispatch++;
    if (lateness < st.lat_min) st.lat_min = lateness;
    if (lateness > st.lat_max) st.lat_max = lateness;
    st.lat_sum += lateness;
    st.hist[lateness_bucket(lateness)]++;

    uint64_t h = self->overall_hash_;
    h = fnv1a_u64(h, timestamp);
    h = fnv1a_u32(h, id);
    h = fnv1a_u32(h, funcid);
    h = fnv1a_u32(h, param);
    h = fnv1a_u64(h, lateness);
    self->overall_hash_ = h;
    self->total_dispatches_++;

    std::fprintf(self->fp_, "D %llu %u %u %u %llu\n",
                 (unsigned long long)timestamp, id, funcid, param, (unsigned long long)lateness);
}

void SchedLedger::finish() {
    if (melonDS::NtrSched.ctx == this) {
        melonDS::NtrSched.ctx = nullptr;
        melonDS::NtrSched.schedule = nullptr;
        melonDS::NtrSched.schedule_dropped = nullptr;
        melonDS::NtrSched.cancel = nullptr;
        melonDS::NtrSched.dispatch = nullptr;
    }
    if (!fp_ || finished_) return;
    finished_ = true;

    std::fprintf(fp_, "# summary total_dispatches=%llu overall_hash=%016llx\n",
                 (unsigned long long)total_dispatches_, (unsigned long long)overall_hash_);
    for (uint32_t id = 0; id < kMaxEvents; id++) {
        const EventStats& st = stats_[id];
        const uint64_t lat_min = st.dispatch ? st.lat_min : 0;
        const uint64_t lat_mean = st.dispatch ? (st.lat_sum / st.dispatch) : 0;
        std::fprintf(fp_, "# ev %2u %-22s sched=%llu cancel=%llu disp=%llu drop=%llu "
                          "lat_min=%llu lat_max=%llu lat_mean=%llu hist=[",
                     id, kEventNames[id],
                     (unsigned long long)st.sched,
                     (unsigned long long)st.cancel,
                     (unsigned long long)st.dispatch,
                     (unsigned long long)st.dropped,
                     (unsigned long long)lat_min,
                     (unsigned long long)st.lat_max,
                     (unsigned long long)lat_mean);
        for (uint32_t b = 0; b < kNumBuckets; b++) {
            std::fprintf(fp_, "%s%s:%llu", b ? "," : "", kBucketLabels[b],
                         (unsigned long long)st.hist[b]);
        }
        std::fprintf(fp_, "]\n");
    }

    std::fprintf(fp_, "# dead_ids=[");
    bool first = true;
    for (uint32_t id = 0; id < kMaxEvents; id++) {
        if (stats_[id].dispatch == 0) {
            std::fprintf(fp_, "%s%u(%s)", first ? "" : ",", id, kEventNames[id]);
            first = false;
        }
    }
    std::fprintf(fp_, "]\n");

    std::fclose(fp_);
    fp_ = nullptr;
}

}  // namespace ntr
