#include "ipc.hpp"

#include <cstdio>
#include <vector>

namespace {

int g_fail = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::fprintf(stderr, "test_ipc:%d: CHECK failed: %s\n", __LINE__, #cond);  \
            g_fail++;                                                                  \
        }                                                                              \
    } while (0)

void test_ipcsync() {
    ntr::Ipc ipc;
    std::vector<ntr::Ipc::IrqEvent> irqs;

    // Enable IRQ on ARM7 (bit 14 = 0x4000).
    ipc.write_sync16(1, 0x4000, 100, irqs);
    CHECK(ipc.read_sync16(1) == 0x4000);
    CHECK(irqs.empty());

    // ARM9 writes data=0xA, send IRQ=1 (bit 13), irq_en=1 (bit 14) -> 0x6A00.
    ipc.write_sync16(0, 0x6A00, 110, irqs);
    CHECK(ipc.read_sync8(1, 0) == 0x0A);       // ARM7 sees ARM9's low nibble
    CHECK(ipc.read_sync16(0) == 0x4A00);       // ARM9 keeps bit 14 and data in bits 8..11
    CHECK(irqs.size() == 1);
    CHECK(irqs[0].cpu == 1 && irqs[0].irq == ntr::Ipc::kIrqIpcSync && irqs[0].timestamp == 110);

    // ARM7 writes via 8-bit high byte (0x04000181): data=0x5, send IRQ=1 (0x20), irq_en=1 (0x40).
    irqs.clear();
    ipc.write_sync8_hi(1, 0x65, 120, irqs);
    CHECK(ipc.read_sync16(0) == 0x4A05);
    CHECK(ipc.read_sync16(1) == 0x450A);
    CHECK(irqs.size() == 1);
    CHECK(irqs[0].cpu == 0 && irqs[0].irq == ntr::Ipc::kIrqIpcSync && irqs[0].timestamp == 120);

    // Writing without send IRQ bit does not raise IRQ.
    irqs.clear();
    ipc.write_sync16(0, 0x4300, 130, irqs);
    CHECK(irqs.empty());
    CHECK((ipc.read_sync16(1) & 0x000F) == 0x0003);
}

void test_fifo_ordering_and_irqs() {
    ntr::Ipc ipc;
    std::vector<ntr::Ipc::IrqEvent> irqs;

    // Both FIFOs start empty.
    CHECK((ipc.read_fifo_cnt(0) & 0x0103) == 0x0101);
    CHECK((ipc.read_fifo_cnt(1) & 0x0103) == 0x0101);

    // Enabling send-empty IRQ (0x0004) while send FIFO is empty raises IRQ_IPCSendDone immediately.
    ipc.write_fifo_cnt(0, 0x8004, 200, irqs);
    CHECK(irqs.size() == 1);
    CHECK(irqs[0].cpu == 0 && irqs[0].irq == ntr::Ipc::kIrqIpcSendDone && irqs[0].timestamp == 200);

    // ARM7 enables FIFO + recv-not-empty IRQ (0x8400).
    irqs.clear();
    ipc.write_fifo_cnt(1, 0x8400, 210, irqs);
    CHECK(irqs.empty());  // ARM9->ARM7 FIFO is still empty.

    // ARM9 sends first word: raises IRQ_IPCRecv on ARM7 (empty -> non-empty edge).
    ipc.write_fifo_send(0, 0x11223344u, 220, irqs);
    CHECK(irqs.size() == 1);
    CHECK(irqs[0].cpu == 1 && irqs[0].irq == ntr::Ipc::kIrqIpcRecv && irqs[0].timestamp == 220);

    // Second word does NOT re-fire IRQ_IPCRecv.
    irqs.clear();
    ipc.write_fifo_send(0, 0x55667788u, 230, irqs);
    CHECK(irqs.empty());
    CHECK(ipc.fifo(0).level() == 2);
    CHECK((ipc.read_fifo_cnt(0) & 0x0003) == 0x0000);
    CHECK((ipc.read_fifo_cnt(1) & 0x0300) == 0x0000);

    // ARM7 reads first word: FIFO order, no send-done IRQ yet.
    uint32_t w0 = ipc.read_fifo_recv(1, 240, irqs);
    CHECK(w0 == 0x11223344u);
    CHECK(irqs.empty());

    // ARM7 reads second word: FIFO becomes empty -> raises IRQ_IPCSendDone on ARM9.
    uint32_t w1 = ipc.read_fifo_recv(1, 250, irqs);
    CHECK(w1 == 0x55667788u);
    CHECK(irqs.size() == 1);
    CHECK(irqs[0].cpu == 0 && irqs[0].irq == ntr::Ipc::kIrqIpcSendDone && irqs[0].timestamp == 250);

    // Reading while empty sets error bit (0x4000) and returns peeked word.
    irqs.clear();
    ipc.read_fifo_recv(1, 260, irqs);
    CHECK((ipc.read_fifo_cnt(1) & 0x4000) == 0x4000);

    // Writing 0x4000 clears error bit.
    ipc.write_fifo_cnt(1, 0xC400, 270, irqs);
    CHECK((ipc.read_fifo_cnt(1) & 0x4000) == 0x0000);
}

void test_fifo_full_and_clear() {
    ntr::Ipc ipc;
    std::vector<ntr::Ipc::IrqEvent> irqs;

    ipc.write_fifo_cnt(1, 0x8000, 300, irqs);
    for (uint32_t i = 0; i < 16; i++) {
        ipc.write_fifo_send(1, 0xA000u + i, 310 + i, irqs);
    }
    CHECK(ipc.fifo(1).full());
    CHECK((ipc.read_fifo_cnt(1) & 0x0002) == 0x0002);
    CHECK((ipc.read_fifo_cnt(0) & 0x0200) == 0x0200);
    CHECK((ipc.read_fifo_cnt(1) & 0x4000) == 0x0000);

    // 17th write sets error flag and does not overwrite.
    ipc.write_fifo_send(1, 0xDEADu, 330, irqs);
    CHECK((ipc.read_fifo_cnt(1) & 0x4000) == 0x4000);
    CHECK(ipc.fifo(1).peek_at(0) == 0xA000u);
    CHECK(ipc.fifo(1).peek_at(15) == 0xA00Fu);

    // Enabling recv IRQ on ARM9 while ARM7->ARM9 FIFO is non-empty raises IRQ_IPCRecv.
    irqs.clear();
    ipc.write_fifo_cnt(0, 0x8400, 340, irqs);
    CHECK(irqs.size() == 1 && irqs[0].cpu == 0 && irqs[0].irq == ntr::Ipc::kIrqIpcRecv);

    // Clear bit (0x0008) empties FIFO before send-empty IRQ check, and 0x4000 clears error.
    irqs.clear();
    ipc.write_fifo_cnt(1, 0xC00C, 350, irqs);
    CHECK(ipc.fifo(1).empty());
    CHECK((ipc.read_fifo_cnt(1) & 0x4000) == 0x0000);
    CHECK(irqs.size() == 1 && irqs[0].cpu == 1 && irqs[0].irq == ntr::Ipc::kIrqIpcSendDone);

    // Read while FIFO disabled returns Peek() (0 after clear) without setting error flag.
    irqs.clear();
    ipc.write_fifo_cnt(0, 0x0000, 360, irqs);
    CHECK(ipc.read_fifo_recv(0, 370, irqs) == 0);
    CHECK((ipc.read_fifo_cnt(0) & 0x4000) == 0x0000);
}

void test_load_state_roundtrip() {
    ntr::Ipc ipc;
    std::vector<ntr::Ipc::IrqEvent> irqs;

    // Build some traffic: sync + FIFO words on both CPUs.
    ipc.write_sync16(0, 0x4A05, 100, irqs);
    ipc.write_sync16(1, 0x450A, 110, irqs);
    ipc.write_fifo_cnt(0, 0x8004, 120, irqs);
    ipc.write_fifo_cnt(1, 0x8400, 130, irqs);
    ipc.write_fifo_send(0, 0x11223344u, 140, irqs);
    ipc.write_fifo_send(0, 0x55667788u, 150, irqs);

    // Capture state.
    uint16_t sync[2] = { ipc.sync_raw(0), ipc.sync_raw(1) };
    uint16_t cnt[2] = { ipc.fifo_cnt_raw(0), ipc.fifo_cnt_raw(1) };
    ntr::Ipc::Fifo fifo[2] = { ipc.fifo(0), ipc.fifo(1) };
    // Record positions/contents before mutation.
    uint32_t lvl0 = ipc.fifo(0).level();
    uint32_t rp0 = ipc.fifo(0).read_pos;
    uint32_t wp0 = ipc.fifo(0).write_pos;
    uint32_t lvl1 = ipc.fifo(1).level();

    // Mutate.
    ipc.write_sync16(0, 0x0000, 200, irqs);
    ipc.write_sync16(1, 0x0000, 210, irqs);
    // Drain ARM9->ARM7 FIFO.
    (void)ipc.read_fifo_recv(1, 220, irqs);
    (void)ipc.read_fifo_recv(1, 230, irqs);

    // Restore.
    ipc.load_state(sync, cnt, fifo);

    // Positions and contents must come back exactly (not compacted).
    CHECK(ipc.sync_raw(0) == sync[0]);
    CHECK(ipc.sync_raw(1) == sync[1]);
    CHECK(ipc.fifo_cnt_raw(0) == cnt[0]);
    CHECK(ipc.fifo_cnt_raw(1) == cnt[1]);
    CHECK(ipc.fifo(0).level() == lvl0);
    CHECK(ipc.fifo(0).read_pos == rp0);
    CHECK(ipc.fifo(0).write_pos == wp0);
    CHECK(ipc.fifo(1).level() == lvl1);
    // Contents.
    CHECK(ipc.fifo(0).peek_at(0) == 0x11223344u);
    CHECK(ipc.fifo(0).peek_at(1) == 0x55667788u);
}

}  // namespace

int test_ipc() {
    g_fail = 0;
    test_ipcsync();
    test_fifo_ordering_and_irqs();
    test_fifo_full_and_clear();
    test_load_state_roundtrip();
    if (g_fail == 0) {
        std::printf("ipc: all tests passed\n");
    }
    return g_fail;
}
