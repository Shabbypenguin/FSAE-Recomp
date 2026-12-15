# KQ9V (EU) Port Research Note

Generated from local comparison of KQ9E (USA) and KQ9V (EU) ROM dumps. Contains addresses, hashes, and analysis facts only (no ROM bytes).

## ROM Identity

Identity SHA-1 is computed identically to `kq9e/setup.cpp`: ensure modcrypt is applied (if `arm9i_plain(rom)` is true, re-encrypt via `ntr::vnand::modcrypt_decrypt`), zero `0x4000..0x4800` (KEY1-encrypted ARM9 secure area), then take SHA-1 of the entire image.

| Region | Gamecode | Size (bytes) | Modcrypt on disk | Identity SHA-1 |
|---|---|---:|---|---|
| USA | `KQ9E` | `14,496,768` | encrypted (`was_plain = false`) | `8d77ab26c662a587d7cdebeffea4f512539ee0d6` |
| EU | `KQ9V` | `14,848,000` | encrypted (`was_plain = false`) | `aca4b2fd6fd8b212ab7bc29703b138206dea4600` |

- Pure-Python modcrypt self-test (matching `runtime/src/vnand.cpp`):
  - USA normalized SHA-1: `8d77ab26c662a587d7cdebeffea4f512539ee0d6` (**PASS**).
  - Decrypted ARM9i autoload check (`arm9i_plain`): **PASS** for both USA and EU.
- ARM7 (`0x25860` B) is **byte-identical** (SHA-256 `a96394d986dced7cbe6f3b3d2f82464b3970b82f336e3d26500419dbe380de1c`).
- ARM9 (`0x02004000`) grows by **`+0x20`** (`0x1235E0` -> `0x123600`) solely because `GetLanguage` at `0x02082838` expands from `0x60` B to `0x80` B.
  - Below `0x02082838`: shift = **`+0x0`**.
  - Above `0x02082898` (USA): shift = **`+0x20`**.

## `kq9e/kq9e_hooks.cpp` Address Mapping

### System / ARM7 / ITCM / DTCM (unchanged)

| Symbol / Role | USA | EU | Delta | Verification |
|---|---|---|---|---|
| `kOsIrqTable` (DTCM) | `0x02FE0020` | `0x02FE0020` | `+0x0` | DTCM base `0x02FE0000` unchanged |
| `kOsIrqHandlerThreadSwitch` (ITCM) | `0x01FF8148` | `0x01FF8148` | `+0x0` | ITCM unchanged |
| `OS_IrqHandler` (ITCM) | `0x01FF80F0` | `0x01FF80F0` | `+0x0` | ITCM unchanged |
| ARM7 `OS_IrqHandler` | `0x037C3DD0` | `0x037C3DD0` | `+0x0` | ARM7 byte-identical |
| ARM7 IRQ table (IE/IF) | `0x037E4F84` | `0x037E4F84` | `+0x0` | ARM7 byte-identical |
| ARM7 IRQ table (IE2/IF2) | `0x037E4F48` | `0x037E4F48` | `+0x0` | ARM7 byte-identical |
| ARM7 saved regs | `0x037FC4C8` | `0x037FC4C8` | `+0x0` | ARM7 byte-identical |
| ARM7 `OS_IrqHandler_ThreadSwitch` | `0x037C3E90` | `0x037C3E90` | `+0x0` | ARM7 byte-identical |
| Frame counter (BIOS/sys RAM) | `0x027FFC3C` | `0x027FFC3C` | `+0x0` | Fixed Nitro sys RAM |

### ARM9 Code Addresses

| Symbol / Role | USA | EU | Delta |
|---|---|---|---|
| `kq9e_link_inputs_ready` | `0x02028944` | `0x02028944` | `+0x0` |
| `kq9e_link_take_inputs` | `0x02029650` | `0x02029650` | `+0x0` |
| `0x0202877C` (init comment) | `0x0202877C` | `0x0202877C` | `+0x0` |
| `0x020289E0` (branch comment) | `0x020289E0` | `0x020289E0` | `+0x0` |
| `0x02015AC8` (`MI_CpuCopy8` / copy) | `0x02015AC8` | `0x02015AC8` | `+0x0` |
| `kq9e_pxi_send_word` | `0x0201A1DC` | `0x0201A1DC` | `+0x0` |
| `kq9e_wm_receive` | `0x0201EEDC` | `0x0201EEDC` | `+0x0` |
| `kWmStepDataSharing` | `0x02020564` | `0x02020564` | `+0x0` |
| `guest_call` (inside `link_inputs_ready` / `take_inputs`) | `0x020909A8` | **`0x020909C8`** | **`+0x20`** |
| `guest_call` (inside `link_inputs_ready`) | `0x0208DA2C` | **`0x0208DA4C`** | **`+0x20`** |
| `guest_call` (inside `link_inputs_ready`) | `0x0208DE34` | **`0x0208DE54`** | **`+0x20`** |
| `guest_call` (inside `link_inputs_ready`) | `0x02092190` | **`0x020921B0`** | **`+0x20`** |

### ARM9 BSS / RAM Globals (verified against EU literal pools)

Verified by scanning every 4-byte aligned literal pool word in USA ARM9 and confirming the corresponding shifted pool slot in EU ARM9 holds `addr + 0x20`:

| Symbol / Role | USA | EU | Delta | Literal-pool refs matched |
|---|---|---|---|---|
| `kLinkFrame` | `0x0212C518` | **`0x0212C538`** | `+0x20` | **7 / 7** |
| `kPadNow` | `0x0212C564` | **`0x0212C584`** | `+0x20` | **40 / 40** |
| `kPadTrig` | `0x0212C56C` | **`0x0212C58C`** | `+0x20` | **43 / 43** |
| `kLinkState` | `0x0212C988` | **`0x0212C9A8`** | `+0x20` | **40 / 40** |
| Copy src (`link_inputs_ready`) | `0x0212C998` | **`0x0212C9B8`** | `+0x20` | **4 / 4** |
| Copy dst (`link_inputs_ready`) | `0x0212C9CC` | **`0x0212C9EC`** | `+0x20` | **4 / 4** |
| `kInputRing` | `0x02134C90` | **`0x02134CB0`** | `+0x20` | **9 / 9** |
| `kStatus` (`WMStatus` trace) | `0x021CC860` | TBD (likely `+0x20`) | ? | **0 / 0** direct literal refs in ARM9 (heap/computed base — verify at runtime from the WM `ENABLE` command block) |

### Secure-Area BIOS SVC Wrappers (`0x02004000..0x020047FF`, KEY1-encrypted)

Nintendo's build shuffled wrapper offsets inside the encrypted 2 KB secure area between KQ9E and KQ9V:

- **Mapped via direct `ARM_BLX` callers outside the secure area (2)**:
  - `kq9e_svc_WaitByLoop` (`svc 0x03`): `0x02004146` -> **`0x020046B8`** (`+0x572`, 8 callers).
  - `kq9e_svc_GetCRC16` (`svc 0x0E`): `0x020044AA` -> **`0x0200457C`** (`+0xD2`, 2 callers).
- **Unmapped (16)** — no direct callers outside `0x02004000..0x020047FF`; emitted as `# UNMAPPED` comments in `kq9e/config/eu/hooks.txt` and `kq9e/config/eu/functions.txt`:
  `BitUnPack`, `Div`, `RLUnCompReadByCallbackWrite16bit`, `CpuSet`, `CpuFastSet`, `HuffUnCompReadByCallback`, `RLUnCompReadNormalWrite8bit`, `LZ77UnCompReadByCallbackWrite16bit`, `SoftReset`, `Mod`, `IntrWait`, `IsDebugger`, `Halt`, `VBlankIntrWait`, `Sqrt`, `LZ77UnCompReadNormalWrite8bit`.
  Decrypting the EU secure area (or finding runtime call sites) is required to map any of those 16 that are actually invoked at runtime.

## Behavioral Differences (Outside `GetLanguage`)

### 1. 32-bit literal `0x00401345` -> `0x00800602` (3 sites)

- USA `0x02091714` (EU `0x02091734`), loaded at `0x02091654` (`ldr r2, [pc, #0xb8]`).
- USA `0x02091FE4` (EU `0x02092004`), loaded at `0x02091F5C` (`ldr r3, [pc, #0x80]`).
- USA `0x02092734` (EU `0x02092754`), loaded at `0x02092640` (`ldr r0, [pc, #0xec]`, immediately followed by `cmp r1, r0` / `bne`).
- Appears to be a region-specific save-data/protocol magic or version tag (checked for equality on load, written on save). Does not require recompiler changes.

### 2. Immediate `0x11` -> `0x21` in function at USA `0x020A73F0` (EU `0x020A7410`)

Full instruction pair that changed (EU addresses shown):
- `0x020A7438`: `mov ip, #0x11` (`e3a0c011`) -> **`mov ip, #0x21`** (`e3a0c021`), stored via `strb ip, [r3, lr]` at `0x020A7448` (`base + 0x50*(arg&7) + 4`).
- `0x020A744C`: `sub r3, ip, #0x91` (`e24c3091`) -> **`sub r3, ip, #0xa1`** (`e24c30a1`). Both produce `r3 = 0x80` (`0x11 - 0x91 = 0x80` and `0x21 - 0xa1 = 0x80`), stored via `strb r3, [r2, lr]` at `0x020A7454` (`base + 0x50*(arg&7) + 0x47`).
- Sets a 1-byte region/version tag (`0x11` USA vs `0x21` EU) in an array of `0x50`-byte entries while preserving the secondary byte (`0x80`). Does not require recompiler changes.

### 3. Latin-1 character grid at USA `0x020DEC00` (EU `0x020DEC20`)

- Two 13x5 tables of UTF-16 code points (uppercase block + lowercase block, used for on-screen keyboard / name entry).
- EU inserts **`Á`, `Í`, `Ó`, `Ú`** (and lowercase **`á`, `í`, `ó`, `ú`**) for Italian/Spanish/European names, displacing `:`, `!`, `?`, `Ð`/`ð` in those slots.
- Data only; does not require recompiler changes.

### Also changed (expected localization strings)

- `0x020DF1D6` (EU `0x020DF1F6`): `manpages_narc_us.blz` -> `manpages_narc_eu.blz`.
- `0x0211ACFC` (EU `0x0211AD1C`): `us.kmsg` -> `eu.kmsg`.

## Language Selection (`0x02082838`)

Both builds call `0x020198D4` (`OS_GetOwnerInfo`) into `sp` and inspect `ownerInfo.language` (`ldrb r0, [sp, #0]`):

The language source was isolated with two USA ID-2 boots to frame 9,000, changing only one source at a time. With firmware user data set to 2 and TWLCFG0 byte `0x02000406` set to 1, both screen pixel hashes matched the ordinary English boot: top `88aa76c5837d128b4fe935893270cf346805d5aebb908f5ea03e5db2b1667fe6`, bottom `366edd81c22c1196ef02a2fdaa142ed8d1683bb51ac444ce10b64f3da7e96479`. With firmware set to 1 and TWLCFG0 set to 2, both matched the ordinary French boot: top `f731d5c3ddc508c05c0949ea11e9a0f45b6f04a7414aad06257d7f46c8f066ca`, bottom `a3c2846ee5cfc12447dca467ebce955e1efd13b2913c9f4cc7d57dacbb3754d0`. Therefore `OS_GetOwnerInfo()` uses **TWLCFG0**, not the firmware user-data copy. Production boot setup writes both consistently.

- **USA** (`0x02082838`, size `0x60`): `1 -> 1` (en), `2 -> 2` (fr), `5 -> 3` (es), else `1`.
- **EU** (`0x02082838`, size `0x80`): `cmp r0, #5; addls pc, pc, r0, lsl #2`:
  - `1` (English) -> `4` (`zeldat_eu_en.bin`, `subtask_eu_en.cmp`)
  - `2` (French) -> `5` (`zeldat_eu_fr.bin`, `subtask_eu_fr.cmp`)
  - `3` (German) -> `6` (`zeldat_eu_gr.bin`, `subtask_eu_gr.cmp`)
  - `4` (Italian) -> `8` (`zeldat_eu_it.bin`, `subtask_eu_it.cmp`)
  - `5` (Spanish) -> `7` (`zeldat_eu_sp.bin`, `subtask_eu_sp.cmp`)
  - `0` / default -> `4` (English)

`options.language = 1` (English) works unchanged for EU. Setting it to `2`/`3`/`4`/`5` selects Fr/De/It/Es.

## Regenerating `kq9e/config/eu/`

```powershell
python -I tools/make_eu_config.py `
  --usa-rom "<usa-rom.nds>" `
  --eu-rom "<eu-rom.nds>" `
  --usa-config kq9e/config `
  --out kq9e/config/eu
```

Expected exit code is `1` until the 16 unmapped encrypted secure-area SVC entries are resolved (all 16 are emitted as `# UNMAPPED` comments, not live entries).
