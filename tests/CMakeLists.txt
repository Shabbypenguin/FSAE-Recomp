if(TARGET tcc)
    add_executable(test_tcc test_tcc.cpp)
    target_link_libraries(test_tcc PRIVATE tcc)
    target_compile_definitions(test_tcc PRIVATE
        KQ9E_TCC_INCLUDE_DIR="${CMAKE_SOURCE_DIR}/third_party/tinycc/include")
    add_test(NAME tcc COMMAND test_tcc)
endif()

add_executable(test_common test_common.cpp)
target_link_libraries(test_common PRIVATE ntr_common)
add_test(NAME common COMMAND test_common)

add_executable(test_log_redaction ${PROJECT_SOURCE_DIR}/runtime/tests/test_log_redaction.cpp)
target_link_libraries(test_log_redaction PRIVATE ntr_common)
add_test(NAME log_redaction COMMAND test_log_redaction)

# CIA extraction validates synthetic container metadata only; no game data.
add_executable(test_cia test_cia.cpp ${PROJECT_SOURCE_DIR}/kq9e/cia.cpp)
target_include_directories(test_cia PRIVATE ${PROJECT_SOURCE_DIR}/kq9e)
target_link_libraries(test_cia PRIVATE ntr_common)
add_test(NAME cia COMMAND test_cia)

# ZIP extraction validates synthetic archives (stored + deflate entries).
add_executable(test_zip test_zip.cpp ${PROJECT_SOURCE_DIR}/kq9e/zip_file.cpp)
target_include_directories(test_zip PRIVATE ${PROJECT_SOURCE_DIR}/kq9e)
target_link_libraries(test_zip PRIVATE ntr_common)
add_test(NAME zip COMMAND test_zip)

# RetroAchievements SDK: availability + rcheevos NDS hash (no ROM, no network).
add_executable(test_ra test_ra.cpp)
target_include_directories(test_ra PRIVATE ${PROJECT_SOURCE_DIR}/third_party/rl-achievements/third_party/rcheevos/include
        ${PROJECT_SOURCE_DIR}/kq9e ${PROJECT_SOURCE_DIR}/runtime/include)
target_link_libraries(test_ra PRIVATE rl_achievements)
add_test(NAME ra COMMAND test_ra)

# AES, against the published test vectors (no game data).
add_executable(test_aes test_aes.cpp)
target_link_libraries(test_aes PRIVATE ntr_common)
add_test(NAME aes COMMAND test_aes)

# Summary-only bus census collector (synthetic accesses; no ROM or melonDS loop).
# Frame interpolation's stream matching and blending (no melonDS or game data needed).
add_executable(test_gx test_gx.cpp ${PROJECT_SOURCE_DIR}/runtime/src/gx_match.cpp)
target_include_directories(test_gx PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
add_test(NAME gx COMMAND test_gx)

# What the DS sees of the host's buttons (taps, mashing) against a game that reads them every second frame.
add_executable(test_input test_input.cpp ${PROJECT_SOURCE_DIR}/tests/test_bus_census.cpp ${PROJECT_SOURCE_DIR}/runtime/tests/test_interp_census.cpp ${PROJECT_SOURCE_DIR}/runtime/src/bus_census.cpp ${PROJECT_SOURCE_DIR}/runtime/src/interp_census.cpp ${PROJECT_SOURCE_DIR}/runtime/tests/test_spu_out.cpp ${PROJECT_SOURCE_DIR}/runtime/tests/test_lcd_state.cpp ${PROJECT_SOURCE_DIR}/runtime/src/lcd_state.cpp ${PROJECT_SOURCE_DIR}/runtime/tests/test_timers.cpp ${PROJECT_SOURCE_DIR}/runtime/src/timers.cpp ${PROJECT_SOURCE_DIR}/runtime/tests/test_ipc.cpp ${PROJECT_SOURCE_DIR}/runtime/src/ipc.cpp ${PROJECT_SOURCE_DIR}/runtime/tests/test_dma.cpp ${PROJECT_SOURCE_DIR}/runtime/src/dma.cpp ${PROJECT_SOURCE_DIR}/runtime/tests/test_spi.cpp ${PROJECT_SOURCE_DIR}/runtime/src/spi.cpp ${PROJECT_SOURCE_DIR}/runtime/tests/test_rtc.cpp ${PROJECT_SOURCE_DIR}/runtime/src/rtc.cpp ${PROJECT_SOURCE_DIR}/runtime/tests/test_dsi_aes.cpp ${PROJECT_SOURCE_DIR}/runtime/src/dsi_aes.cpp ${PROJECT_SOURCE_DIR}/runtime/tests/test_mem_map.cpp ${PROJECT_SOURCE_DIR}/runtime/src/mem_map.cpp ${PROJECT_SOURCE_DIR}/runtime/tests/test_sched.cpp ${PROJECT_SOURCE_DIR}/runtime/src/sched.cpp)
target_include_directories(test_input PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
# test_spu_out drives SpuOut directly, so it needs blip-buf even in a ROM-free build with no melonDS.
target_link_libraries(test_input PRIVATE blip_buf ntr_common)
if(TARGET ntr_runtime)
    target_sources(test_input PRIVATE ${PROJECT_SOURCE_DIR}/runtime/tests/test_dma_timing.cpp
                                      ${PROJECT_SOURCE_DIR}/runtime/tests/test_spu_shadow.cpp
                                      ${PROJECT_SOURCE_DIR}/runtime/tests/test_sched_shadow.cpp)
    target_include_directories(test_input PRIVATE ${PROJECT_SOURCE_DIR}/runtime/include ${PROJECT_SOURCE_DIR}/third_party/melonDS/src)
    target_link_libraries(test_input PRIVATE ntr_runtime)
    target_compile_definitions(test_input PRIVATE NTR_TEST_SPU=1)
else()
    # ROM-free: runtime.cpp (which defines ntr::fatal and ntr::log) is not built, but ntr::Rtc calls
    # fatal when the vendored RTC state layout changes under it. Supply the two symbols.
    target_sources(test_input PRIVATE ${PROJECT_SOURCE_DIR}/runtime/tests/diag_stub.cpp)
endif()
add_test(NAME input COMMAND test_input)

# Native 2D golden pixels from synthetic registers, OAM, palette and VRAM only.
# A default NDS supplies GPU state and melonDS's free BIOS images; no ROM is
# loaded and no CPU/emulation loop is run. Cases whose feature explicitly falls
# back on this build report SKIP; they become active as soon as it is native.
if(TARGET ntr_runtime)
    add_executable(test_native2d test_native2d.cpp ${PROJECT_SOURCE_DIR}/runtime/src/native2d.cpp)
    target_include_directories(test_native2d PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
    target_link_libraries(test_native2d PRIVATE ntr_runtime)
    add_test(NAME native2d COMMAND test_native2d)
endif()

# [MODS] Mod loader, BLZ/LZ11 codecs, TWL NitroFS patching, and Stage C per-entry archive merging (synthetic fixtures only).
if(TARGET kq9e_mods)
    add_executable(test_mods test_mods.cpp)
    target_include_directories(test_mods PRIVATE ${PROJECT_SOURCE_DIR}/kq9e)
    target_link_libraries(test_mods PRIVATE kq9e_mods ntr_common)
    add_test(NAME mods COMMAND test_mods)
endif()

# On-disk layout derived from a base directory (no game data, no ROM).
add_executable(test_kq9e_layout test_kq9e_layout.cpp ${PROJECT_SOURCE_DIR}/kq9e/paths.cpp)
target_include_directories(test_kq9e_layout PRIVATE ${PROJECT_SOURCE_DIR}/kq9e)
target_link_libraries(test_kq9e_layout PRIVATE ntr_common)
add_test(NAME kq9e_layout COMMAND test_kq9e_layout)

# Region-specific game language choices and safe fallback (no game data).
add_executable(test_game_language test_game_language.cpp)
target_include_directories(test_game_language PRIVATE ${PROJECT_SOURCE_DIR}/kq9e)
add_test(NAME game_language COMMAND test_game_language)

# UI translations: lookup, language switching, and a sanity pass over every registered table.
add_executable(test_i18n test_i18n.cpp ${PROJECT_SOURCE_DIR}/kq9e/i18n.cpp)
target_include_directories(test_i18n PRIVATE ${PROJECT_SOURCE_DIR}/kq9e)
add_test(NAME i18n COMMAND test_i18n)

# Settings save/load round-trip and filter-index clamp (needs SDL for key/gamepad name helpers).
# app_settings.cpp translates the Controls/Video labels, so it needs i18n.cpp.
if(TARGET SDL3::SDL3-static)
    add_executable(test_settings test_settings.cpp ${PROJECT_SOURCE_DIR}/kq9e/app_settings.cpp
                   ${PROJECT_SOURCE_DIR}/kq9e/i18n.cpp)
    target_include_directories(test_settings PRIVATE ${PROJECT_SOURCE_DIR}/kq9e ${PROJECT_SOURCE_DIR}/runtime/include)
    target_link_libraries(test_settings PRIVATE SDL3::SDL3-static ntr_common)
    add_test(NAME settings COMMAND test_settings)
endif()

# Protocol wire format round-trip (header only, no game data).
add_executable(test_protocol test_protocol.cpp)
target_include_directories(test_protocol PRIVATE ${PROJECT_SOURCE_DIR}/kq9e/netplay)
add_test(NAME protocol COMMAND test_protocol)

add_executable(test_console_ui test_console_ui.cpp)
target_include_directories(test_console_ui PRIVATE ${PROJECT_SOURCE_DIR}/kq9e)
add_test(NAME console_ui COMMAND test_console_ui)

# Region-specific netplay hash block sets (synthetic table data only).
add_executable(test_desync_blocks test_desync_blocks.cpp)
target_include_directories(test_desync_blocks PRIVATE ${PROJECT_SOURCE_DIR}/kq9e/netplay)
add_test(NAME desync_blocks COMMAND test_desync_blocks)

# Smoke test for the shipped ImGui front end (FourSwordsRecomp.exe).
# No ROM and no display are required: the script runs the binary under SDL's
# dummy video/audio drivers and checks start-up initialization only (does not
# exercise the setup screen) without crashing. It does not exercise gameplay.
# Windows-only: the script is Windows-shaped (copies sibling .dlls and defaults
# to a .exe) and the front end is a WIN32 GUI binary. Linux ctest runs are not
# covered; gating is honest rather than claiming portability we cannot verify.
if(WIN32 AND TARGET FourSwordsRecomp)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME ui_smoke
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/ui_smoke.py
                    $<TARGET_FILE:FourSwordsRecomp>)
        set_tests_properties(ui_smoke PROPERTIES TIMEOUT 30)
    endif()
endif()

# Guard: melonds-local.patch must reverse-apply cleanly against the vendored
# melonDS tree (base 48afbe4). Catches merge/path-prefix drift.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME melonds_patch
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_melonds_patch.py
                --repo-root ${CMAKE_SOURCE_DIR})
endif()

# Update-check: pure semver/JSON parsing (no network; ROM-free).
add_executable(test_update_check test_update_check.cpp ${PROJECT_SOURCE_DIR}/kq9e/update_check.cpp
               ${PROJECT_SOURCE_DIR}/kq9e/http_client.cpp)
target_include_directories(test_update_check PRIVATE ${PROJECT_SOURCE_DIR}/kq9e)
if(WIN32)
  target_link_libraries(test_update_check PRIVATE winhttp)
endif()
add_test(NAME update_check COMMAND test_update_check)

# Relay list: parsing/validation, the on-disk cache, and the official/user merge (no network).
if(TARGET SDL3::SDL3-static)
    add_executable(test_relays test_relays.cpp ${PROJECT_SOURCE_DIR}/kq9e/relay_directory.cpp
                   ${PROJECT_SOURCE_DIR}/kq9e/http_client.cpp ${PROJECT_SOURCE_DIR}/kq9e/app_settings.cpp
                   ${PROJECT_SOURCE_DIR}/kq9e/i18n.cpp)
    target_include_directories(test_relays PRIVATE ${PROJECT_SOURCE_DIR}/kq9e ${PROJECT_SOURCE_DIR}/runtime/include)
    # The relays.json published at the repo root must parse against this build's protocol version.
    target_compile_definitions(test_relays PRIVATE KQ9E_SHIPPED_RELAYS_JSON="${PROJECT_SOURCE_DIR}/relays.json")
    target_link_libraries(test_relays PRIVATE SDL3::SDL3-static ntr_common)
    if(WIN32)
      target_link_libraries(test_relays PRIVATE winhttp)
    endif()
    add_test(NAME relays COMMAND test_relays)
endif()
