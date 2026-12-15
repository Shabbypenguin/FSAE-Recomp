# Storage Census & Facade Recommendation

This document records the measured storage usage of **KQ9E (Four Swords Anniversary Edition)** over a 9,000-frame run of `tools/netplay-scripts/warp2p-green.txt`, generated via `NTR_BUS_CENSUS` (storage section `STORAGE_CENSUS v1`) on branch `feature/storage-census` (base `e20385e`).

This slice is **measurement only** — no emulation behavior was changed and no storage path was taken over.

## Summary

| Subsystem | Observed usage (9,000 frames) | Key finding |
|---|---|---|
| **SD/MMC host 0, port 1 (eMMC NAND)** | 524 commands, 11,988 RX (`6,135,952` B), 46 TX (`23,552` B) | **12,034 total transfers** — exact match to `Event_DSi_SDMMCTransfer` (12,034) |
| **SD/MMC host 0, port 0 (SD card)** | 0 commands, 0 transfers | Completely unused |
| **SD/MMC host 1 (SDIO)** | 0 commands, 0 transfers | Completely unused |
| **DSi AES engine** | 243 ops, `384,960` blocks (`6,159,360` B), 0 IRQs | **100% AES-CTR (`mode=2`)**, `key_slot=3`, `in_dma=0`, `out_dma=16`; 1 op per `CMD18`/`CMD25` |
| **Virtual NAND (`vnand.cpp`)** | `11,992` sector reads (`6,138,960` B), `46` writes (`23,552` B) | **98.5% of reads are `00000000.app`**; **100% of writes are `public.sav`** |
| **Save flush (`take_save()`)** | 5 calls (`81,920` B) | 1 initial blank formatted save + 4 runtime flushes |

## 1. SD/MMC (`third_party/melonDS/src/DSi_SD.cpp`)

All 524 commands target **`host=0, port=1`** (the internal eMMC NAND). No command ever touches `port=0` (external SD slot) or `host=1` (SDIO).

### Commands (`sd_cmd_total=524`)

| Cmd | Type | Name | Count | Notes |
|---:|---:|---|---:|---|
| `0` | 0 | `Reset` | 2 | Init |
| `2` | 0 | `AllGetCID` | 2 | Init (CID used by guest for NAND IV) |
| `3` | 0 | `GetRCA` | 2 | Init |
| `6` | 1 | `ACMD6` (`SetBusWidth`) | 4 | Init |
| `7` | 0 | `Select` | 2 | Init |
| `8` | 0 | `SetVoltage` | 2 | Init |
| `9` | 0 | `GetCSD` | 2 | Init |
| `13` | 0 | `GetCSR` | 243 | Exactly 1 per `CMD18`/`CMD25` (209 + 34) |
| `13` | 1 | `ACMD13` (`GetSSR`) | 2 | Init |
| `16` | 0 | `SetBlockLength` | 2 | Init |
| `18` | 0 | `ReadMultipleBlocks` | 209 | Title/save/FAT reads |
| `25` | 0 | `WriteMultipleBlocks` | 34 | `public.sav` writes |
| `41` | 1 | `ACMD41` (`SetOCR`) | 2 | Init |
| `42` | 1 | `ACMD42` (`SetCardDetect`) | 2 | Init |
| `51` | 1 | `ACMD51` (`GetSCR`) | 2 | Init |
| `55` | 0 | `AppCommand` | 12 | Prefix for the 12 ACMDs (`4+2+2+2+2`) |

### Transfers & IRQs (`host=0`)

- **RX:** `11,988` transfers, `6,135,952` bytes
- **TX:** `46` transfers, `23,552` bytes (`46 × 512` B)
- **Total:** `12,034` transfers (matches `Event_DSi_SDMMCTransfer` dispatch count exactly)
- **`IRQStatus` bits set:** bit `0` (`CmdRespEnd`) = `767`, bit `2` (`DataEnd`) = `247`, bit `24` (`RXRDY`) = `4`, bit `25` (`TXRQ`) = `4`
- **`IRQ2_DSi_SDMMC` raised:** bit `2` = `243`, bit `24` = `4`, `data32` = `11,996`

Note: `CMD17` (single-block read), `CMD24` (single-block write), `CMD12` (explicit stop), and `host=1` SDIO are never issued on this route.

## 2. DSi AES Engine (`third_party/melonDS/src/DSi_AES.cpp`)

Every single AES operation uses the exact same configuration:

| `mode` | `key_slot` | `in_dma` | `out_dma` | `irq_en` | `ops` | `zero_ops` | `blocks_req` | `blocks_proc` | `extra_req/proc` | `irqs` |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `2` (CTR) | `3` | `0` | `16` | `0` | `243` | `0` | `384,960` | `384,960` | `0 / 0` | `0` |

- `fifo_reads = 1,539,840` (`384,960 × 4` words)
- `fifo_writes = 1,539,840` (`384,960 × 4` words)
- `aes_done = 243` (100% completion, 0 pending)
- `ops = 243` matches `209 CMD18 + 34 CMD25 = 243` — one AES-CTR operation per NAND transfer, driven by ARM7 NDMA (`origin=NDMA` in the same census: `3,075,328` reads + `3,075,328` writes = `24,602,624` bytes).
- **Key slot correction:** the original census read the slot bits from `WriteCnt` unconditionally and recorded slot 0. melonDS only updates the active slot when bit 24 is set, and that bit is cleared on the writes that matter here, so every CTR operation uses key slot 3 — console-unique eMMC crypto.
- **AES shadow:** compares 243 ops, all CTR, 0 mismatches, `tail_ops=0` — no non-block-multiple lengths occur in this game's data, so the partial-block path is covered only by unit tests (NIST SP 800-38A vectors plus 1/7/15/17/31/33/50-byte cases), not by gameplay.
- **Unused AES paths:** CCM-Decrypt (`mode=0`), CCM-Encrypt (`mode=1`), `RemExtra > 0`, `key_slot != 3`, `irq_en=1`, and zero-block starts.

## 3. Virtual NAND Boundary (`vnand.cpp` + `melon_platform.cpp`)

Today the boundary sits cleanly at melonDS's `Platform::FileHandle` layer:

1. **`runtime/src/runtime.cpp` (`335-341`):** Calls `ntr::vnand::init(rom, options.save_data)` and opens `vnand::kVirtualNandPath` (`"ntr-virtual-nand"`) via `Platform::OpenFile`. Passes the handle to `args.NANDImage`.
2. **`runtime/src/melon_platform.cpp` (`38-115`):** Intercepts `OpenFile`, `IsEndOfFile`, `FilePosition`, `FileSeek`, `FileRewind`, `FileRead`, `FileWrite`, `FileFlush`, and `CloseFile` when `FileHandle::f == nullptr`, forwarding byte reads/writes to `ntr::vnand::read` / `ntr::vnand::write`.
3. **`runtime/src/vnand.cpp`:** Synthesizes an in-memory retail-geometry FAT16 DSi eMMC (~240 MiB, partition 1 at LBA `0x877`, 16 KiB clusters, 512 root entries, 52-sector FATs) with a fixed made-up console ID/CID and a `0x40`-byte no$gba footer. Every read/write to `lba == 0 || lba >= 0x877` is AES-CTR encrypted/decrypted in software by `vnand.cpp` so that melonDS's `DSi_SD` + guest ARM7 driver + melonDS's `DSi_AES` can decrypt/re-encrypt it back to plaintext.
4. **Measured `vnand` activity (`blank_save_created=1`, `app_size=14,496,768`, `save_size=16,384`):**

| Region | Read sectors | Write sectors | Notes |
|---|---:|---:|---|
| `app` (`00000000.app`) | `11,816` | `0` | 98.5% of all sector reads (`6,049,792` B) |
| `fat` | `87` | `0` | FAT16 cluster chain lookups |
| `dir` | `42` | `0` | Directory tree traversal |
| `save` (`public.sav`) | `24` | `46` | 100% of all writes (`23,552` B) |
| `root` | `11` | `0` | Root directory |
| `boot_gap` | `9` | `0` | Unencrypted gap |
| `vbr` | `2` | `0` | Partition 1 VBR |
| `mbr` | `1` | `0` | MBR |
| `overlay` | `0` | `0` | `read_overlay_hits=0` |
| `footer` | `0` | `0` | Read as partial bytes before sector loop? (see note below) |

Total `read_calls=11,992` (`6,138,960` B), `write_calls=46` (`23,552` B).

*(Note: `vnand::read` counts `footer` inside the `offset >= kTotalBytes` branch; `DSi_NAND` reads the footer via `FileRead` during construction, or `kTotalBytes` check — here `read_calls=11,992` equals the exact sum of the 8 sector regions.)*

## 4. Save Path (`public.sav`)

`warp2p-green.txt` **does** exercise the save path end to end:

1. `vnand::init()` receives an empty/missing save and calls `blank_save(16384)`, creating a FAT12 image and setting `g.dirty = true` (`blank_save_created=1`).
2. During boot and gameplay, the guest reads `public.sav` (`24` sectors) and writes it (`34` `CMD25` ops, `46` sectors = `23,552` B).
3. In `vnand::write_sector()`, decryption is followed by a cluster check (`cl >= g.save_c0 && cl < g.save_c0 + g.save_n`). All 46 writes land in `g.save` and set `g.dirty = true`. Zero writes go to `g.overlay` (not even directory timestamps).
4. At the end of each frame (`runtime/src/runtime.cpp:1312-1315`), `if (vnand::save_dirty())` calls `vnand::take_save()` and passes the `16,384`-byte buffer to `host.on_save(...)`. Over 9,000 frames this fires **5 times** (`save_take_calls=5`, `save_bytes_taken=81,920`: 1 initial blank save + 4 runtime saves).

## 5. Recommendation: Minimum Native Facade vs Deletion Candidates

Today, every byte of `00000000.app` and `public.sav` is **encrypted in `vnand.cpp`**, streamed through `melon_platform.cpp` → `DSi_NAND` → `DSi_SDHost` (512-byte blocks, `DATA32` FIFO, 512-cycle `Event_DSi_SDMMCTransfer` delay) → ARM7 NDMA → `DSi_AES` (tiny-AES-c CTR decrypt) → guest RAM. That is why NDMA is the 4th largest bus consumer (`6.15M` events / `24.6 MB`).

### Minimum native facade to keep KQ9E booting, loading, and saving
1. **Keep `vnand` as the logical title/save store** (`app` + `save` + `save_dirty`/`take_save`), optionally dropping the redundant encrypt-then-decrypt when a native storage facade takes over.
2. **Minimal eMMC SD host (`host=0, port=1`)**: handle the 16 observed commands (init sequence `0/2/3/ACMD6/7/8/9/ACMD13/16/ACMD41/ACMD42/ACMD51/55`, `CMD13`, `CMD18` multi-block read, `CMD25` multi-block write), `DATA32` FIFO, and `IRQ2_DSi_SDMMC` (`bit 2`, `bit 24`, `data32`).
3. **Minimal AES-CTR engine**: `mode=2` only (`ProcessBlock_CTR`), `key_slot=3`, NDMA `0x2A`/`0x2B` handshakes, `Cnt` bit 31 busy clear. (CCM-Decrypt, CCM-Encrypt, `RemExtra`, and `IRQ2_DSi_AES` are unused.)
4. **Or, higher-level shortcut**: once the ARM7 NAND driver calls are identified, bypass the entire SD/AES/FAT16 encrypt-decrypt round-trip and serve plaintext reads/writes directly from `vnand`'s `app`/`save` buffers — eliminating `6.15M` NDMA bus events and `384,960` AES block ops per 9,000 frames.

### Deletion candidates once the facade exists
- `DSi_SDHost` **`host=1` (SDIO)** and **`port=0` (external SD card)** paths (0 commands, 0 transfers).
- `DSi_AES` **CCM-Decrypt (`mode=0`), CCM-Encrypt (`mode=1`), `RemExtra`, and AES IRQ** paths (0 ops, 0 IRQs).
- `vnand.cpp` software AES-CTR layer (if the facade serves plaintext directly).
- `FATStorage` / `DSi_NAND` file-backed image plumbing (only needed if supporting real dumped NAND images).

## 6. What This Evidence Does Not Cover

- **Single route only:** All measurements are from `warp2p-green.txt` over 9,000 frames. Other routes (e.g., completing a dungeon, photo/album menus, system settings) were not tested.
- **No pre-existing save:** `blank_save_created=1`; loading an existing non-blank `public.sav` was not exercised.
- **No SD card / homebrew / DSi system menu:** `port=0` SD card and `host=1` SDIO are unused by KQ9E on this route, not necessarily dead for all DSiWare.
- **No CCM/MAC verification:** `AESMode` `0`/`1` and `IRQ2_DSi_AES` were never hit; any future title using CCM would need them.
- **Bus/event reconciliation note:** Total `bus_events=119,089,475` matches the prior bus census exactly. Two sequential `NTR_BUS_CENSUS` runs produced byte-identical files (`FC: no differences encountered`).
