#include "bus_census.hpp"
#ifdef NTR_TEST_SPU
#include "NDS.h"
#endif

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <ostream>
#include <sstream>
#include <streambuf>
#include <string>

namespace {
#define CHECK(condition)                                                                                      \
    do {                                                                                                      \
        if (!(condition)) {                                                                                   \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #condition);              \
            ++failures;                                                                                      \
        }                                                                                                     \
    } while (0)
int failures = 0;

class FailingBuffer final : public std::streambuf {
  protected:
    int_type overflow(int_type) override { return traits_type::eof(); }
};

#ifdef NTR_TEST_SPU
struct TapCounts {
    unsigned accesses = 0;
    unsigned forwards = 0;
    ntr::BusOrigin origin = ntr::BusOrigin::Other;
};

void tap_access(void* ctx, melonDS::u32, melonDS::u32, bool, melonDS::u32, melonDS::u32 origin, const char*) {
    auto& counts = *static_cast<TapCounts*>(ctx);
    ++counts.accesses;
    counts.origin = static_cast<ntr::BusOrigin>(origin);
}
void tap_forward(void* ctx) { ++static_cast<TapCounts*>(ctx)->forwards; }

void test_optional_tap_and_forwarding_dedup() {
    TapCounts counts;
    melonDS::NtrBusCensus.ctx = &counts;
    melonDS::NtrBusCensus.access = &tap_access;
    melonDS::NtrBusCensus.base_forward = &tap_forward;
    {
        melonDS::NtrBusOriginScope dma(melonDS::NtrBusOrigin_Dma);
        melonDS::NtrBusCensusRecord(9, 4, false, 0x02000000);
        {
            melonDS::NtrBusDsiAccessScope dsi(9, 4, false, 0x02000004);
            melonDS::NtrBusCensusRecord(9, 4, false, 0x02000004);
        }
        CHECK(counts.origin == ntr::BusOrigin::Dma);
    }
    CHECK(counts.accesses == 2);
    CHECK(counts.forwards == 1);
    CHECK(melonDS::NtrBusCensus.origin_depth == 0);
    CHECK(melonDS::NtrBusCensus.dsi_depth == 0);

    melonDS::NtrBusCensus = {};
    melonDS::NtrBusCensusRecord(7, 1, true, 0x03000000);
    {
        melonDS::NtrBusOriginScope inert(melonDS::NtrBusOrigin_Boot);
        melonDS::NtrBusDsiAccessScope inert_dsi(7, 1, true, 0x03000000);
    }
    CHECK(counts.accesses == 2);
    CHECK(counts.forwards == 1);
}
#endif

void test_phase_origin_and_page_aggregation() {
    ntr::BusCensus census;
    census.record(ntr::BusCpu::Arm9, 4, ntr::BusDirection::Read, 0x02001234);
    {
        ntr::BusCensus::OriginScope dma(census, ntr::BusOrigin::Dma);
        census.record(ntr::BusCpu::Arm9, 4, ntr::BusDirection::Read, 0x02001234);
        {
            ntr::BusCensus::OriginScope ndma(census, ntr::BusOrigin::Ndma);
            census.record(ntr::BusCpu::Arm7, 2, ntr::BusDirection::Write, 0x03002abc);
        }
        census.record(ntr::BusCpu::Arm9, 1, ntr::BusDirection::Write, 0x02001235);
    }
    census.record_slow_path(ntr::BusCpu::Arm9, 4, ntr::BusDirection::Read, 0x02001234);
    census.set_phase(ntr::BusPhase::Running);
    {
        ntr::BusCensus::OriginScope other(census, ntr::BusOrigin::Other);
        census.record(ntr::BusCpu::Arm7, 1, ntr::BusDirection::Read, 0x03002000);
    }
    census.record_slow_path(ntr::BusCpu::Arm9, 4, ntr::BusDirection::Read, 0x02001234);
    census.record_slow_path(ntr::BusCpu::Arm7, 2, ntr::BusDirection::Write, 0x03002abc);
    census.record_base_forward();
    census.record_access(ntr::BusCpu::Arm9, 1, ntr::BusDirection::Read, 0x02001000,
                         ntr::BusOrigin::Other, "test::named_other");

    std::ostringstream out;
    std::string error;
    CHECK(census.write_summary(out, error));
    const std::string text = out.str();
    CHECK(text.find("phase=boot") != std::string::npos);
    CHECK(text.find("phase=running") != std::string::npos);
    CHECK(text.find("origin=OTHER") != std::string::npos);
    CHECK(text.find("origin=DMA") != std::string::npos);
    CHECK(text.find("origin=NDMA") != std::string::npos);
    CHECK(text.find("slow_page phase=boot cpu=ARM9") != std::string::npos);
    CHECK(text.find("slow_page phase=running cpu=ARM7") != std::string::npos);
    CHECK(text.find("slow_path phase=boot cpu=ARM9 width=4 direction=read accesses=1") != std::string::npos);
    CHECK(text.find("slow_path phase=running cpu=ARM9 width=4 direction=read accesses=1") != std::string::npos);
    CHECK(text.find("bus_events=6") != std::string::npos);
    CHECK(text.find("base_forward_delegations=1") != std::string::npos);
    CHECK(text.find("other_caller phase=running caller=test::named_other") != std::string::npos);
}

void test_scope_balance_and_sink_failure() {
    ntr::BusCensus census;
    {
        ntr::BusCensus::OriginScope scope(census, ntr::BusOrigin::Boot);
        census.record(ntr::BusCpu::Arm9, 4, ntr::BusDirection::Write, 0x04000000);
        FailingBuffer buffer;
        std::ostream failing(&buffer);
        std::string error;
        CHECK(!census.write_summary(failing, error));
        CHECK(!error.empty());
    }
    census.set_phase(ntr::BusPhase::Running);
    census.record(ntr::BusCpu::Arm9, 1, ntr::BusDirection::Read, 0x02000000);
    census.record_slow_path(ntr::BusCpu::Arm9, 1, ntr::BusDirection::Read, 0x02000000);
    FailingBuffer buffer;
    std::ostream failing(&buffer);
    std::string error;
    CHECK(!census.write_summary(failing, error));
    CHECK(!error.empty());
}
} // namespace

int test_bus_census() {
#ifdef NTR_TEST_SPU
    test_optional_tap_and_forwarding_dedup();
#endif
    test_phase_origin_and_page_aggregation();
    test_scope_balance_and_sink_failure();
    return failures;
}
