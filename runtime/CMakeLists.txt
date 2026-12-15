# ntr runtime: services for recompiled ARM9 code on top of the melonDS core.
add_library(ntr_runtime STATIC
  src/runtime.cpp
  src/native2d.cpp
  src/spu_shadow.cpp
  src/lcd_ledger.cpp
  src/sched_ledger.cpp
  src/bus_census.cpp
  src/sched.cpp
  src/sched_owner.cpp
  src/sched_shadow.cpp
  src/lcd_state.cpp
  src/lcd_shadow.cpp
  src/lcd_native.cpp
  src/timers.cpp
  src/timer_shadow.cpp
  src/ipc.cpp
  src/ipc_shadow.cpp
  src/dma.cpp
  src/dma_shadow.cpp
  src/spi.cpp
  src/spi_shadow.cpp
  src/rtc.cpp
  src/rtc_shadow.cpp
  src/dsi_aes.cpp
  src/aes_shadow.cpp
  src/mem_map.cpp
  src/mem_map_shadow.cpp
  src/arm7core.cpp
  src/interp_census.cpp
  src/swi.cpp
  src/dsi_swi.cpp
  src/vnand.cpp
  src/dsiware_boot.cpp
  src/third_party_aes/aes.c
  src/nitro.cpp
  src/fiber.cpp
  src/gl_between.cpp
  src/gx_match.cpp
  src/gx_stream.cpp
  src/local_wireless.cpp
  src/instance_lan.cpp
  src/melon_platform.cpp)
target_include_directories(ntr_runtime PUBLIC include PRIVATE src)
# blip_buf is PUBLIC: spu_out.hpp includes blip_buf.h and is included from runtime_internal.hpp.
target_link_libraries(ntr_runtime PUBLIC melonds_core ntr_common blip_buf PRIVATE melonds_net)
# [ARM7-WIN] fiber.cpp uses AT&T inline asm on Windows; clang-cl defaults to Intel asm syntax unless overridden.
if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  set_source_files_properties(src/fiber.cpp PROPERTIES COMPILE_OPTIONS "/clang:-mllvm;/clang:-x86-asm-syntax=att")
endif()
