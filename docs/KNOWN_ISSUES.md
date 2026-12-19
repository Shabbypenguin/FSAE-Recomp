# Known issues

Limitations for the beta build, recorded before players find them. Each entry states the
symptom, the cause in one sentence, and the workaround (or that there is none).

## 1. melonDS still owns parts of the machine during gameplay and netplay

- **Symptom:** None observed in the tested gameplay and netplay routes; players should not
  expect melonDS to be absent underneath.
- **Cause:** Wi-Fi stays on melonDS (measured as not worth modelling in
  [WIFI.md](research/WIFI.md)), and the cart object is retained for slot state
  ([CART_BOOT.md](research/CART_BOOT.md)).
- **Workaround:** None needed to play. This bounds any future melonDS-removal work, not
  current play.
- **Impact:** Cosmetic for players on the tested routes; an architectural risk only for
  removing melonDS.

## 2. Rollback is disabled in this release

- **Symptom:** Every online session runs on delay-based lockstep. Rollback netcode exists in
  the engine but cannot be turned on in the desktop app.
- **Cause:** Disabled for this release: the Preferences control has been removed, the desktop
  app forces rollback off, and a legacy `rollback = auto` value in `settings.ini` is ignored.
  The engine path remains for headless tests (`KQ9E_NET_ROLLBACK=1`;
  `tools/netplay-test.ps1 -Rollback`); when enabled there, a PC too slow to serialise the
  machine (measured at 19.2 MB) every frame falls back to delay-based play for the session.
- **Workaround:** None in the desktop app. Latency is absorbed by the negotiated input delay;
  if the network gets slower than that delay the game slows down instead of desyncing.
- **Impact:** Degraded-but-playable on high-latency connections (extra input delay instead of
  prediction).

## 3. Direct connections have only limited real-network coverage

- **Symptom:** Direct connections are proven on loopback, on two local machines and in the
  owner's own real-network tests; wider coverage is welcome.
- **Cause:** The direct path has not been exercised more widely; NAT traversal and asymmetric
  latency beyond the owner's tests are covered by the relay path only.
- **Workaround:** Use the relay path (direct connections are off by default).
- **Impact:** Degraded-but-playable via the relay; a real risk if you are relying on the
  direct path itself.

## 4. The 4-player warp route is experimental

- **Symptom:** The four-player lobby, join and the fairy conversation work, but the warp route
  is still not solved.
- **Cause:** Not diagnosed; this is independent of joining, which is measured working.
- **Workaround:** No workaround for the 4-player warp route; use the verified 2-player route
  for warp play/testing.
- **Impact:** Real risk for 4-player warp progression.

## 5. Unexercised paths (ROM-free unit tests only)

- **Symptom:** None in this game on the tested routes; the following paths are never exercised
  in-game: RTC IRQs, IPC error and send-done paths, SPI 16-bit mode, DMA timing modes, and
  NWRAM multi-part write fan-out.
- **Cause:** This game does not use them — for example it delivers zero RTC IRQs, enables no
  IPCSync/IPCSendDone, makes no 16-bit SPI transfers, uses no DMA timing modes, and no page
  has more than one NWRAM write target.
- **Workaround:** None needed for KQ9E. Each path is covered only by ROM-free unit tests, not
  by gameplay, so do not assume it for other titles or mods without further testing.
- **Impact:** Cosmetic for KQ9E on the tested routes; a real risk beyond them.

## 6. Audio is matched at signal level, not byte level

- **Symptom:** WAV and audio buffers differ between native audio and melonDS settings if
  compared byte-for-byte (measured: max abs 38, median 0, 126-sample length delta over
  9,000 frames).
- **Cause:** Native audio is the default and its output stage uses band-limited resampling,
  so it differs from melonDS's output by design and is judged at signal level.
- **Workaround:** Compare audio at signal level, not byte level. A fallback to melonDS audio
  for an unmodeled voice is counted but non-fatal in normal play. It only fails an explicit
  evidence run (`NTR_SPU` set) unless `NTR_SPU_ALLOW_FALLBACK=1` is set.
- **Impact:** Cosmetic for supported voices; degraded-but-playable (melonDS audio) if an
  unmodeled voice occurs.

**Grouped volume limits:** Preferences → Audio separates only Music (including fanfares and
jingles), Sound effects and the low-health warning beep. The other ~279 sound effects cannot
be split further without cataloguing each one, and there are no separate voice, UI or ambient
sliders; about 10% of channel starts are unresolved in the measured scenes and stay at master
volume. The gains are host settings only — never part of savestates or the desync hash — and
output at 100 is bit-identical.

## Updating from an earlier build

The generated game module embeds the SHA-1 and config id of the ROM it was built from
(module ABI version 3), and the runtime checks them at startup. A `game/` folder from an
earlier version is therefore rejected: Setup rebuilds it once from the kept `game/rom.nds`
copy, with no need to choose the dump again. If that copy is missing, run Setup with your
dump again (`FourSwordsRecomp.exe --setup-only <rom-or-cia>` is the unattended path). If a
module still does not match at startup, the game shows a message asking you to run Setup
again instead of crashing.

## Residual limits from the code-freeze review

- **Relay and client protocol versions must match.** The public relay runs protocol 5 and must
  be redeployed whenever `kProtocol` changes; a mismatched pair fails silently
  ([testing/netplay.md](testing/netplay.md)).
- **Netplay payload ordering.** A genuinely different older revision of a payload that
  arrives after a correction cannot be ordered without a protocol sequence number. (The
  common case — a payload equal to the superseded one — is rejected.)
- **Silent peer hold.** Rarely, a peer that stays "heard" but never delivers a required
  set can hold the session until the existing away/timeout logic applies.
- **Linux packages.** The self-contained portable Linux tar.gz and the AppImage built from the
  same build are experimental and not boot-tested here. The AppImage's own mount is read only, so
  it now stores the game, saves and settings in a per-user writable folder ($XDG_DATA_HOME/FourSwordsRecomp or ~/.local/share/FourSwordsRecomp) itself, so no `--data` flag is needed (override with `--data <folder>` or `RECOMPLAUNCHER_DATA`).
  Windows is the supported, verified package.
- **Desync detector coverage.** The detector still samples ~507/508 blocks; some
  language/UI blocks are ignored by design.

Note: A GUI desync banner (regions 1/3/5) was seen once in early beta, not reproduced since,
including in recent real two-machine netplay testing. If it recurs, `logs/log-<pid>.log`
(one of the last 10 retained, each capped at 2 MiB) carries a desync report to
capture the differing regions.


## Laptops with two GPUs
Preferences → Video offers renderer selection and a power-saving GPU preference. On Windows,
Settings → Display → Graphics is the authoritative per-app GPU override.

## RetroAchievements
- PS5 sign-in uses the in-game on-screen keyboard, which lacks some punctuation characters.
- The achievement set currently lists the Europe (KQ9V) hash; USA (KQ9E) copies show "No achievement set for this copy of the game" until RetroAchievements adds them.
