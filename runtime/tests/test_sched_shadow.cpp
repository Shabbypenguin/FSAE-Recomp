#include "sched_shadow.hpp"
#include "runtime_internal.hpp"
#include "ntr/rom.hpp"
#include "vnand.hpp"

#include <array>
#include <cstdio>
#include <vector>

// The comparator itself: a clean sequence passes, and each contract violation it exists to catch
// makes it fail with the offending dispatch named. Without this, "0 mismatches over 9,000 frames"
// could just as well mean the comparison never ran.
//
// The MISMATCH lines these cases print on stderr are the expected output of the test.

namespace {

int g_fail = 0;

#define CHECK(cond)                                                                            \
    do {                                                                                       \
        if (!(cond)) {                                                                         \
            std::fprintf(stderr, "test_sched_shadow:%d: CHECK failed: %s\n", __LINE__, #cond); \
            g_fail++;                                                                          \
        }                                                                                      \
    } while (0)

using ntr::SchedShadow;

// Two events armed for the same deadline, then a correct pass over them.
void feed_two_armed(SchedShadow& sh) {
    SchedShadow::on_schedule(&sh, /*id=*/1, false, 100, 0, 0, /*curcpu=*/0, 0, 0, /*deadline=*/100);
    SchedShadow::on_schedule(&sh, /*id=*/0, false, 100, 0, 0, /*curcpu=*/0, 0, 0, /*deadline=*/100);
}

void test_clean_sequence_passes() {
    SchedShadow sh;
    feed_two_armed(sh);
    SchedShadow::on_pass_begin(&sh, 100, 0b11);
    SchedShadow::on_dispatch(&sh, 0, 100, 100, 0, 0);
    SchedShadow::on_dispatch(&sh, 1, 100, 100, 0, 0);
    SchedShadow::on_pass_end(&sh, 0);
    SchedShadow::on_target(&sh, 100, 100 + ntr::Sched::kMaxIterationCycles);
    CHECK(sh.mismatches() == 0);
    CHECK(sh.dispatches() == 2);
    CHECK(sh.targets() == 1);
    CHECK(sh.finish_compare() == 0);
}

// (e) Dispatching by priority rather than by ascending id: the exact "improvement" the design
// warns against.
void test_priority_order_is_caught() {
    std::fprintf(stderr, "test_sched_shadow: the next MISMATCH line is expected\n");
    SchedShadow sh;
    feed_two_armed(sh);
    SchedShadow::on_pass_begin(&sh, 100, 0b11);
    SchedShadow::on_dispatch(&sh, 1, 100, 100, 0, 0);  // id 1 before id 0
    CHECK(sh.mismatches() >= 1);
    CHECK(sh.finish_compare() != 0);
}

// (a)/(b) A deadline that disagrees with melonDS's.
void test_wrong_deadline_is_caught() {
    std::fprintf(stderr, "test_sched_shadow: the next MISMATCH line is expected\n");
    SchedShadow sh;
    // melonDS reports 1234 for a delay of 100 from clock 0: ours says 100.
    SchedShadow::on_schedule(&sh, 1, false, 100, 0, 0, 0, 0, 0, /*deadline=*/1234);
    CHECK(sh.mismatches() == 1);
    SchedShadow::on_pass_begin(&sh, 2000, 0b10);
    SchedShadow::on_dispatch(&sh, 1, 2000, 1234, 0, 0);
    SchedShadow::on_pass_end(&sh, 0);
    SchedShadow::on_target(&sh, 2000, 2064);
    CHECK(sh.finish_compare() != 0);
}

// (g) A target that disagrees: a widened clamp would look exactly like this.
void test_wrong_target_is_caught() {
    std::fprintf(stderr, "test_sched_shadow: the next MISMATCH line is expected\n");
    SchedShadow sh;
    SchedShadow::on_schedule(&sh, 0, false, 500, 0, 0, 0, 0, 0, /*deadline=*/500);
    SchedShadow::on_pass_begin(&sh, 500, 0b1);
    SchedShadow::on_dispatch(&sh, 0, 500, 500, 0, 0);
    SchedShadow::on_pass_end(&sh, 0);
    CHECK(sh.mismatches() == 0);                   // everything so far agrees
    SchedShadow::on_target(&sh, 500, 500 + 1024);  // melonDS would say 500 + 64
    CHECK(sh.mismatches() == 1);
    CHECK(sh.finish_compare() != 0);
}

// An empty run must not be reported as a pass: zero comparisons is a failure, not a success.
void test_zero_comparisons_fails() {
    SchedShadow sh;
    CHECK(sh.comparisons() == 0);
    CHECK(sh.finish_compare() != 0);
}

// Rollback fix 1: loading an earlier slot must invalidate other registered slots so a page written
// on the abandoned timeline and untouched on replay cannot be restored stale from a later slot.
void test_mainram_rollback_no_stale_page() {
    constexpr size_t kRamSize = 4u * 4096u;
    std::vector<uint8_t> ram(kRamSize, 0x00);
    std::array<uint8_t, 512> dirty9{}, dirty7{};
    ntr::Runtime::State a, b;
    a.mainram.resize(kRamSize, 0x00);
    b.mainram.resize(kRamSize, 0x00);
    const std::vector<ntr::Runtime::State*> states = {&a, &b};

    // Timeline 1: save A (0x00), write page 2 = 0xAB, save B (0xAB).
    ntr::mainram_save_slot(a, states, dirty9, &dirty7, ram.data(), kRamSize);
    ram[2u * 4096u + 16u] = 0xAB;
    dirty9[0] |= (1u << 2);
    ntr::mainram_save_slot(b, states, dirty9, &dirty7, ram.data(), kRamSize);
    CHECK(b.mainram[2u * 4096u + 16u] == 0xAB);

    // Roll back to A: RAM returns to 0x00 and B must be marked for full copy.
    ntr::mainram_load_slot(a, states, dirty9, &dirty7, ram.data(), kRamSize);
    CHECK(ram[2u * 4096u + 16u] == 0x00);
    CHECK(b.mainram_full);

    // Timeline 2: leave page 2 untouched, re-save B, then load B.
    ntr::mainram_save_slot(b, states, dirty9, &dirty7, ram.data(), kRamSize);
    CHECK(b.mainram[2u * 4096u + 16u] == 0x00);
    ram[2u * 4096u + 16u] = 0xCD;
    ntr::mainram_load_slot(b, states, dirty9, &dirty7, ram.data(), kRamSize);
    CHECK(ram[2u * 4096u + 16u] == 0x00);
}

// Rollback fix 2: take_save_pending() must retain dirty until commit_save(gen) acknowledges the
// matching generation, and a stale generation must not clear a newer dirty save.
void test_vnand_save_ack_retains_dirty() {
    const std::vector<uint8_t> img1(512, 0x11);
    const std::vector<uint8_t> img2(512, 0x22);
    ntr::vnand::restore_save(img1, true);
    CHECK(ntr::vnand::save_dirty());

    uint64_t gen1 = 0;
    const auto taken1 = ntr::vnand::take_save_pending(&gen1);
    CHECK(taken1 == img1);
    // Simulate failed host write (no commit_save): dirty stays true for retry.
    CHECK(ntr::vnand::save_dirty());

    // Newer write/restore arrives before gen1 commits: stale commit_save(gen1) must fail.
    ntr::vnand::restore_save(img2, true);
    CHECK(!ntr::vnand::commit_save(gen1));
    CHECK(ntr::vnand::save_dirty());

    // Matching commit succeeds and clears dirty.
    uint64_t gen2 = 0;
    const auto taken2 = ntr::vnand::take_save_pending(&gen2);
    CHECK(taken2 == img2);
    CHECK(ntr::vnand::save_dirty());
    CHECK(ntr::vnand::commit_save(gen2));
    CHECK(!ntr::vnand::save_dirty());
}

// Rollback fix 3: virtual NAND non-save sector overlay must be snapshotted and restored.
void test_vnand_overlay_rollback() {
    const auto base_overlay = ntr::vnand::save_overlay();
    auto ov1 = base_overlay;
    ov1[100u] = std::vector<uint8_t>(512, 0x5A);
    ntr::vnand::restore_overlay(ov1);
    const auto after_write = ntr::vnand::save_overlay();
    CHECK(after_write.count(100u) == 1);
    CHECK(after_write.at(100u)[0] == 0x5A);

    ntr::vnand::restore_overlay(base_overlay);
    const auto after_rollback = ntr::vnand::save_overlay();
    CHECK(after_rollback == base_overlay);
}

// Host::on_save returning false must retain dirty state and throttle retries (~60 frames);
// returning true must commit and clear dirty.
void test_flush_pending_save_retry_and_commit() {
    struct FakeHost final : ntr::Host {
        bool allow = false;
        int calls = 0;
        bool on_frame(const ntr::Frame&) override { return true; }
        bool on_save(const uint8_t*, size_t) override {
            ++calls;
            return allow;
        }
    } host;

    const std::vector<uint8_t> img(512, 0x33);
    ntr::vnand::restore_save(img, true);
    uint64_t retry_after = 0;
    bool fail_logged = false;

    // Failure retains dirty and arms a 60-frame throttle.
    CHECK(!ntr::vnand::flush_pending_save(host, 100, retry_after, fail_logged));
    CHECK(host.calls == 1);
    CHECK(ntr::vnand::save_dirty());
    CHECK(fail_logged);
    CHECK(retry_after == 160);

    // Before throttle expires, host.on_save is not called again.
    CHECK(!ntr::vnand::flush_pending_save(host, 159, retry_after, fail_logged));
    CHECK(host.calls == 1);

    // Once throttle expires and host succeeds, dirty clears and state resets.
    host.allow = true;
    CHECK(ntr::vnand::flush_pending_save(host, 160, retry_after, fail_logged));
    CHECK(host.calls == 2);
    CHECK(!ntr::vnand::save_dirty());
    CHECK(!fail_logged);
    CHECK(retry_after == 0);
}

// Item 1: ROM/module identity accept/reject.
void test_module_identity_verification() {
    ntr::GameCode code;
    std::string err;

    // No expected SHA-1: allowed (raw/synthetic test mode).
    CHECK(ntr::verify_module_identity(code, "", &err));

    // Expected SHA-1 with empty module identity: rejected.
    CHECK(!ntr::verify_module_identity(code, "0123456789abcdef0123456789abcdef01234567", &err));
    CHECK(!err.empty());

    // Wrong SHA-1: rejected with config id in message.
    code.rom_sha1 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    code.config_id = "eu";
    err.clear();
    CHECK(!ntr::verify_module_identity(code, "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", &err));
    CHECK(err.find("eu") != std::string::npos);

    // Exact match: accepted.
    CHECK(ntr::verify_module_identity(code, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", &err));
}

// Item 2: LZ11 rejects truncated streams and oversized declared outputs.
void test_lz11_bounds_and_truncation() {
    // Declared output = 1024 B, cap = 512 B -> rejected.
    std::vector<uint8_t> oversized = {0x11, 0x00, 0x04, 0x00, 0x00, 0xAA};
    bool threw = false;
    try {
        (void)ntr::lz11_decompress(oversized, 512);
    } catch (const ntr::RomError&) {
        threw = true;
    }
    CHECK(threw);

    // Declared output = 16 B, stream ends after 2 literal bytes -> rejected instead of partial.
    std::vector<uint8_t> truncated = {0x11, 0x10, 0x00, 0x00, 0x00, 0x41, 0x42};
    threw = false;
    try {
        (void)ntr::lz11_decompress(truncated, 1024);
    } catch (const ntr::RomError&) {
        threw = true;
    }
    CHECK(threw);
}

// Item 3: vnand::init rejects invalid declared save geometry before formatting.
void test_vnand_save_geometry_validation() {
    std::vector<uint8_t> rom(0x1000, 0);
    rom[0x12] = 0x02;  // DSiWare unit code flag
    auto set_pub_size = [&](uint32_t sz) {
        rom[0x238] = uint8_t(sz);
        rom[0x239] = uint8_t(sz >> 8);
        rom[0x23A] = uint8_t(sz >> 16);
        rom[0x23B] = uint8_t(sz >> 24);
    };
    set_pub_size(512);                  // too small for BPB + 2 FAT12 sectors
    CHECK(!ntr::vnand::init(rom, {}));
    set_pub_size(4097);                 // not sector-aligned
    CHECK(!ntr::vnand::init(rom, {}));
    set_pub_size(0x10000u * 512u);      // exceeds 16-bit BPB sector count
    CHECK(!ntr::vnand::init(rom, {}));
}

}  // namespace

int test_sched_shadow() {
    test_clean_sequence_passes();
    test_priority_order_is_caught();
    test_wrong_deadline_is_caught();
    test_wrong_target_is_caught();
    test_zero_comparisons_fails();
    test_mainram_rollback_no_stale_page();
    test_vnand_save_ack_retains_dirty();
    test_vnand_overlay_rollback();
    test_flush_pending_save_retry_and_commit();
    test_module_identity_verification();
    test_lz11_bounds_and_truncation();
    test_vnand_save_geometry_validation();
    if (!g_fail) std::printf("sched shadow: comparator catches order, deadline, target and emptiness\n");
    return g_fail;
}
