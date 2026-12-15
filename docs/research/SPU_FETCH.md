# SPU sample fetches (`SPU_FETCH`)

Design note. No code changes in this slice.

## 1. Where the traffic comes from

`SPU_FETCH` is tagged in two places, both melonDS's own FIFO buffering:

- `third_party/melonDS/src/SPU.cpp:415` `SPUChannel::FIFO_BufferData()` — the loop at
  `SPU.cpp:435` (`NtrBusOriginScope origin(NtrBusOrigin_SpuFetch)`) reads 4 bytes at a time
  via `NDS.ARM7Read32(SrcAddr + FIFOReadOffset)` into the channel FIFO.
- `runtime/src/spu_shadow.cpp:38-45` `ndsMemRead()` — our mixer's own `fifoBufferData()`
  (`spu_shadow.cpp:301`) calls `mem_read_` -> `nds->ARM7Read32(addr)` under the same
  `NtrBusOrigin_SpuFetch` scope, so our fetches are counted in the same bucket.

So the 13.1M / 52 MB is **melonDS's ADPCM decoder feeding its own FIFO, plus our native
mixer doing the same read independently**. It is not "something else" — it is sample memory
being fetched twice, once by each decoder. Our mixer already decodes ADPCM and already reads
sample memory itself (`spu_shadow.cpp:301` -> `ndsMemRead` -> `ARM7Read32`); the fetches are
not melonDS feeding our mixer.

## 2. What our mixer consumes today

`ntr::SpuShadow` (the native mixer) reads sample memory directly through `mem_read_`
(`spu_shadow.cpp:53`, `ndsMemRead` at `spu_shadow.cpp:38`), which calls
`RecompNDS::ARM7Read32` (`spu_shadow.cpp:42`). It does **not** use melonDS's channel state
or FIFO; it keeps its own `State::fifo[]` (`spu_shadow.hpp:66`) and decodes ADPCM from it.
`RuntimeImpl` never maps sample addresses itself — every read goes through melonDS's
`ARM7Read32`.

## 3. What a native fetch would have to own

Sample addresses are ARM7 bus addresses (`SrcAddr` + `FIFOReadOffset`, typically main RAM
`0x02xxxxxx`). Reading them "natively" means decoding those addresses ourselves instead of
calling `nds->ARM7Read32()`. That is exactly the ARM7 address-decode work that the
CPU slow path (`bus_census` CPU_SLOW, 34.7M events) exists for — there is no separate
"sample memory" region; samples live in ordinary RAM. A sample address landing in WRAM, TCM,
or an I/O region would need the same decoding the CPU uses, and any region we do not map yet
would silently return 0 (or worse, alias), corrupting audio.

## 4. Honest cost

This is **not** a bounded slice. It collapses into owning the ARM7 bus. The mixer already
has the right abstraction (`mem_read_` is a function pointer, `spu_shadow.cpp:53`), so the
seam exists, but the implementation behind it would be the bus slice, not a sample slice.
Additionally, even with our own fetches, melonDS's SPU still runs (register/state semantics,
capture) and its `FIFO_BufferData` keeps fetching — so the 13.1M would not drop to zero
until melonDS's SPU is removed entirely (the M9 end goal), which is out of scope here.

## Recommendation

**Wait.** Do not schedule this as a slice. It is a trap: the apparent "small" change (point
the mixer at our own memory) is actually the bus-ownership slice in disguise, and it would
not even eliminate the traffic while melonDS's SPU keeps running. Revisit only after the
bus slow-path slice (or as part of melonDS removal). The same reasoning applies to any
subsystem whose data lives in ordinary RAM and is currently fetched through melonDS's bus —
none of them can be made independent without the bus first.

## Census (for reference)

SPU_FETCH 13.1M / 52 MB over 9,000 frames = ~1,455 fetches/frame, ~5.8 KB/frame.
Two fetchers: melonDS `FIFO_BufferData` (`SPU.cpp:415-435`) and our mixer
(`spu_shadow.cpp:38-45`, `:301`), both under `NtrBusOrigin_SpuFetch`.
