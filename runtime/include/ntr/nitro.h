/*
 * Generic replacements for NitroSDK routines, used as recompiler hooks (game/config/<code>/hooks.txt).
 * Hooks that need game-specific addresses are wrapped by the game's own glue code.
 */
#ifndef NTR_NITRO_H
#define NTR_NITRO_H

#include "ntr/recomp.h"

#ifdef __cplusplus
extern "C" {
#endif

void ntr_nitro_save_context(NtrCpu* c); /* OS_SaveContext */
void ntr_nitro_load_context(NtrCpu* c); /* OS_LoadContext */
void ntr_nitro_init_context(NtrCpu* c); /* OS_InitContext */

/* The same for the ARM7's SDK, when the ARM7 runs as recompiled code (docs/ARM7.md; no divider state there). */
void ntr_arm7_save_context(NtrCpu* c);
void ntr_arm7_load_context(NtrCpu* c);
void ntr_arm7_init_context(NtrCpu* c);

/* DS Protect detection checks ("flashcart", "emulator", ...): report nothing detected, as on a genuine cartridge. */
void ntr_dsprot_not_detected(NtrCpu* c);

#ifdef __cplusplus
}

namespace ntr::nitro {
/* OS_IrqHandler, given the addresses of OS_IRQTable and OS_IrqHandler_ThreadSwitch. */
void irq_handler(NtrCpu* c, uint32_t irq_table, uint32_t thread_switch);

/* CARDi_RequestStreamCommand, given the address of the card library's common state (cardi_common): a synchronous
   backup read, write or verify, done on the save memory at once. Returns false (nothing done) for any other request,
   which then has to run as usual. */
bool card_backup_request(NtrCpu* c, uint32_t common);

/* Sends a word to the ARM9 as if the ARM7 had written it to its IPC send FIFO (0x04000188): PXI messages from a
   native stand-in for an ARM7 service. False if the FIFO is off or full. */
bool ipc_send_from_arm7(NtrCpu* c, uint32_t word);

/* A function the runtime calls once per emulated frame (at the end of the frame, before the host sees it), on the
   emulation thread; null to remove. For native services that need a clock. */
void set_frame_hook(void (*hook)(NtrCpu* c));
}  // namespace ntr::nitro

namespace ntr::arm7 {
/* OS_IrqHandler of the ARM7's TWL SDK, given its IRQ tables (IE/IF and IE2/IF2), the area it stores r4-r11 and sp in,
   and OS_IrqHandler_ThreadSwitch. */
void irq_dispatch(NtrCpu* c, uint32_t table, uint32_t table2, uint32_t save_area, uint32_t thread_switch);
}  // namespace ntr::arm7
#endif

#endif
