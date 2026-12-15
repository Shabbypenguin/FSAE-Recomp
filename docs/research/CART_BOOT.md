# KQ9E cart dependency at direct boot

**Recommendation: partial replacement.** Boot can take its header, binaries
and synthetic card ID from the runtime ROM. It cannot just copy the entire
ARM9 binary verbatim. Keep the slot and cart state for now, including the
melonDS savestate representation. The DSiWare title and save on virtual NAND
are independent of the cart and must stay.

Read-only audit at `eb894b5` on Windows. Line numbers below are relative to
`third_party/melonDS/src/` unless a project path is given. Evidence: header
metadata from the local KQ9E runtime image and two existing 9,000-frame
`warp2p-green.txt` headless logs (fresh saves, interpreter census enabled).
Both runs printed, in order:

```text
[melonDS] Inserted cart with ID: 40000FC2
[melonDS] ROM entry: 01000000 00000002
[melonDS] Secure area decryption failed
[melonDS] Game is now booting
```

Both reached frame 9,000. This is **not** a cart-free run or a trace of
every slot access. The read inventory below follows the source branches
selected by that image. Zero scheduled cart transfers does not measure
direct C++ reads at boot.

## What supplies the first instruction

`runtime/src/runtime.cpp:387-395,435-449` builds virtual NAND, **also**
parses and inserts a cart, resets, sets CPU speed, calls the NDS string
overload of `SetupDirectBoot`, then applies the DSiWare menu handoff.
`NDS.cpp:410-415` calls the **virtual** no-argument `DSi::SetupDirectBoot`,
not the DS loader at `NDS.cpp:313`. The base overload resumes afterwards.
`common/src/rom.cpp:72-79` already parses both ordinary binary descriptors
and entry addresses. The runtime only constructs that `Rom` for file tracing
at `runtime/src/runtime.cpp:312-320`; it always has the input bytes.

| Read / consumer | What KQ9E uses | Replacement |
|---|---|---|
| Before reset: `NDSCart.cpp:374-391,415-472,489-509,531-565`; `NDSCart/CartCommon.cpp:54-56` | Copies and pads the image, checks ARM9/7 spans, caches the header, checks game code, unit, region and retail classification, looks up save type and synthesizes ID. Insertion can modify the private secure-area copy. | Validate the actual input ranges, including TWL spans, before use. No database match here: default retail type 2, 14,496,768 bytes rounded to 16 MiB, DSi bit set, no cart-NAND flag. Derive ID from padded size and flags, not a console identifier or a constant for all mods. |
| `NDS.cpp:572`; `NDSCart.cpp:215-233`; `NDSCart/CartCommon.cpp:81-87,112-125`; `NDSCart/CartRetail.cpp:97-108`; `DSi.cpp:165,197` | Reset tests presence, resets the interfaces, protocol and backup registers, and uses insertion to set `SCFG_MC` (`0x0010` vs `0x0011`). No binary fetched here. | Slot behavior, not ROM data. Direct boot later sets `0x0018` and insertion/power delays (`DSi.cpp:720-722`); reset and later power checks still distinguish an empty slot. |
| `NDS.cpp:412`; `DSi.cpp:472-483,516-560` | Header, ROM pointer and ID. Unit bit 1 selects TWL; 12 words at `0x180` configure A/B/C banks, both CPUs' ranges, write protection and shared WRAM. App flag bit 0 is set, so no touch-mode override. | Read the same header and 48 bytes directly. Preserve mapping order before memory writes. |
| `DSi.cpp:594-606,653-656` | Copies the first `0x160` bytes to `0x02FFFA80` and `0x02FFFE00`, first `0x1000` to `0x02FFC000` and `0x02FFE000`; writes ID at `0x02FFFC00`. | Raw runtime header, including any patch updates, plus derived ID. The separate header/secure CRC writes at `565-588` are DS-only. Boot type is subsequently changed from 1 to 3. |
| `DSi.cpp:662-679`; `NDSCart.cpp:334-371` | ARM9 offset `0x4000` triggers special handling of the first `0x800` bytes at `0x02004000`; the remainder is copied from offset `0x4800` to `0x02004800`. Total ARM9 size `0x1235E0`. | Parsed descriptor plus **secure-area handling**, below. |
| `DSi.cpp:681-685` | ARM7 offset `0x127600`, size `0x25860`, destination `0x02380000`. | Parsed descriptor and raw bytes, through ARM7 writes. |
| `DSi.cpp:687-713` | Crypto flag bit 0 loads ARM9i (`0xD85400`, `0x4794`, `0x02400000`) and ARM7i (`0xD89C00`, `0x49710`, `0x02E80000`). | Read triples at `0x1C0` and `0x1D0` (offset, RAM address, size at +0/+8/+12). `recompiler/src/program.cpp:39-42,93-96,134` reads them on a **different**, plaintext copy. |
| `DSi.cpp:703-713,361-457` | Bit 1 requests both modcrypt spans (`0xD85400/0x47A0`, `0xD89C00/0x49710`). Each helper re-fetches the cart header. It uses the crypto/app flags, game code, ARM9i hash, ARM9/7 hashes, binary ranges and RAM bases. The alternate development branch reading the first 16 ROM bytes is not selected. | Header-derived, not cart hardware. Preserve the in-RAM transform and rounding: ARM9i's span is 12 bytes longer than its binary. `runtime/src/vnand.cpp:349` has a ROM transform, not automatically equivalent to those RAM reads/writes. |
| `NDS.cpp:415,432-451`; `NDSCart.cpp:574-585,656-670`; `NDSCart/CartCommon.cpp:89-94` | Slot power 2, both ROM control reset bits, active/reset state, command/data mode 2 and cached DSi capability; EXMEM selects CPU and SPI controls are initialized. | Actual interface state. No card data transfer or filesystem read is needed to set it. Keep this separate from the boot image. |
| `NDS.cpp:417-430`; `ARM.cpp:360`; `NDS.cpp:1830-1843`; `runtime/src/runtime.cpp:879-884` | Both entry addresses seed R12, LR and the CPU jumps. The ARM9 jump monitor checks the cart header and sets `RunningGame`; the recompiled ARM9 context fetches the entry again. | Already parsed at `0x24` and `0x34`. Replace **all** consumers; without a cart the monitor silently skips the transition. `RunningGame` is serialized (`NDS.cpp:763`). |

## Secure area: invoked, not successfully decrypted on this image

The observed loader **did not use raw bytes**. `NDSCart.cpp:366-371` fills
all `0x800` bytes with repeated `0xE7FFDEFF` on failure. That fallback, not
successful decryption, is what reached the game in both runs. The already
decrypted case at `344-351` normalizes the first two words and retains the
rest. Insertion at `539-555` can also re-encrypt a marked dump before reset.
`kq9e/setup.cpp:264-275` zeros the area in the **identity-check copy only**;
the runtime file retains the supplied area. Do not assume all accepted
dumps take the measured failure branch or hard-code the fill universally.

This is the DS secure-area path using the game code and BIOS-based KEY1
logic (`NDSCart.cpp:124-175,334-371`), **not** the console-specific eMMC
crypto described in [STORAGE.md](STORAGE.md). No evidence here requires a
console-unique secret for cart boot. TWL modcrypt is a third, separate
operation: setup preserves it for runtime and removes it for recompilation
(`kq9e/setup.cpp:256-265,290-291`). Do not decrypt the backing title in place.

## What removing the object would change

- Simply omitting `SetNDSCart` leaves null dereferences in the base and DSi
  loaders, modcrypt helper and runtime entry fetch. Even after fixing those,
  `NDSCart.h:93` ties presence to the pointer. `DSi.cpp:813,1452` tests it
  again on reset/power changes. Keep the slot for MMIO and DMA checks
  (`runtime/src/dma_shadow.cpp:377,526`). `Kq9eFastCart` only alters transfer
  delays (`runtime/src/runtime.cpp:2321`, `third_party/CMakeLists.txt:152-163`);
  it neither supplies boot data nor accelerates NAND. Removing the slot code
  would also remove the build-generated definition of that flag.
- **Savestates are a real dependency.** `NDS.cpp:787`, `NDSCart.cpp:238-290`
  store slot state and compare cart type/checksum on load; mismatch returns
  early. `NDSCart/CartCommon.cpp:61-78,96-110` checksums the first `0x40`
  bytes and binary ranges and serializes `NDCS`. `NDSCart/CartRetail.cpp:110`
  includes SRAM. A null cart changes the saved identity and payload even if
  no transfer ever fires. Preserve compatibility, including the distinction
  between the insertion-time ROM copy and the bytes loaded into guest RAM.
- `runtime/src/nitro.cpp:115-128` is a generic cartridge backup shortcut,
  not the DSiWare save path. With no cart its accessors return null/zero
  (`NDSCart.h:104-110`) and it declines the request. No KQ9E hook calls it.
  DSiWare skips SRAM injection. Keep `runtime/src/vnand.cpp:207,451`,
  `runtime/src/dsiware_boot.cpp:21-85` and `runtime/src/runtime.cpp:1512`:
  they supply `00000000.app`, the device list, NAND boot type, permissions
  and `public.sav`. The NAND settings reads at `DSi.cpp:608-630` are not
  cart reads. Mods and NitroFS patching parse their own bytes
  (`kq9e/mods.cpp:295`, `common/src/rom_patch.cpp:104`), not the slot.

## Proposed slice and acceptance

First pass a bounded, read-only view of the **post-mod runtime image** and
derived ID through the existing direct-boot sequence. Keep the cart as the
secure-area oracle and state owner. Compare both sources before switching;
do not replace the slot, alter the NAND image or change save format in that
slice. Only retire the full ROM-owning cart after a compatible state/presence
replacement and equivalent secure-area behavior have been demonstrated.

Gate on stock and size-changing patched images, plus supported secure-area
variants (use synthetic fixtures for unobserved branches). Compare both
CPUs' post-boot registers, `RunningGame`, bank/slot state, header mirrors,
ID and all four RAM payloads including secure and rounded tails **before**
the first instruction. Require matching save/load in both directions with
the old build, replay with zero differences, and serial same-slot 9,000-frame
fresh-seed comparisons of state, scheduler/LCD ledgers, audio and persisted
save. Check slot MMIO/commands separately from transfer events and repeat
the deployed-relay join/warp rollback gate before removing any behavior.
