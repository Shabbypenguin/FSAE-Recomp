# Four Swords Anniversary Edition (KQ9E, DSiWare) on the ntr runtime.
set(KQ9E_CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/config)

# The recompiled game: generated from your own ROM at build time and never committed.
# KQ9E_ROM must be a modcrypt-removed copy of the dump (secure area zeroed) - what setup writes as
# rom_plain.nds before it recompiles, NOT the dump as distributed. The copy kept beside the program
# for the runtime stays in its original form (modcrypt on); feeding ntr-recomp the original fails with
# "unknown module arm7i0", and running the runtime with a modcrypt-removed copy falls into the interpreter.
if(KQ9E_ROM)
  set(KQ9E_GEN_DIR ${CMAKE_BINARY_DIR}/kq9e_generated)
  set(KQ9E_GEN_SOURCES ${KQ9E_GEN_DIR}/func_table.c)
  foreach(i RANGE 63)
    string(LENGTH "${i}" _len)
    if(_len EQUAL 1)
      set(i "00${i}")
    elseif(_len EQUAL 2)
      set(i "0${i}")
    endif()
    list(APPEND KQ9E_GEN_SOURCES ${KQ9E_GEN_DIR}/funcs_${i}.c)
  endforeach()
  add_custom_command(
    OUTPUT ${KQ9E_GEN_SOURCES} ${KQ9E_GEN_DIR}/funcs.h
    COMMAND ntr-recomp --allow-unknown-rom --rom "${KQ9E_ROM}" --config "${KQ9E_CONFIG}" --out "${KQ9E_GEN_DIR}"
            --report "${CMAKE_BINARY_DIR}/kq9e_recomp_report.txt"
    DEPENDS ntr-recomp ${KQ9E_CONFIG}/functions.txt ${KQ9E_CONFIG}/arm7.txt ${KQ9E_CONFIG}/labels.txt ${KQ9E_CONFIG}/hooks.txt ${KQ9E_CONFIG}/regions.txt "${KQ9E_ROM}"
    COMMENT "Recompiling Four Swords from your ROM"
    VERBATIM)
  add_library(kq9e_game MODULE ${KQ9E_GEN_SOURCES})
  target_include_directories(kq9e_game PRIVATE ${KQ9E_GEN_DIR} ${CMAKE_SOURCE_DIR}/runtime/include)
  target_compile_definitions(kq9e_game PRIVATE NTR_GAME_MODULE=1)
  set_target_properties(kq9e_game PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                                             RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                                             C_VISIBILITY_PRESET hidden)
  if(MSVC)
    target_compile_options(kq9e_game PRIVATE /w /GS- /Zl /O1)
    target_link_options(kq9e_game PRIVATE /NODEFAULTLIB /NOENTRY)
  else()
    target_compile_options(kq9e_game PRIVATE -w -ffreestanding -fno-stack-protector -O1)
    target_link_options(kq9e_game PRIVATE -nostdlib)
  endif()
  option(KQ9E_TRACE_ENTRY "Record every recompiled function entry (slow; for --profile and crash reports)" OFF)
  if(KQ9E_TRACE_ENTRY)
    target_compile_definitions(kq9e_game PRIVATE NTR_TRACE_ENTRY)
  endif()
  option(KQ9E_TRACE_SP "Report functions that return with a different stack pointer (debug)" OFF)
  if(KQ9E_TRACE_SP)
    target_compile_definitions(kq9e_game PRIVATE NTR_TRACE_SP)
  endif()
endif()

# Online play: the WM stand-in and the relay connection (used by the hooks), and the relay program.
option(KQ9E_DEV_NET_SWITCHES "Include test-only network switches" ON)
add_library(kq9e_netplay STATIC netplay/wm_net.cpp netplay/net_client.cpp)
target_compile_definitions(kq9e_netplay PUBLIC KQ9E_DEV_NET_SWITCHES=$<BOOL:${KQ9E_DEV_NET_SWITCHES}>)
target_include_directories(kq9e_netplay PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/netplay ${CMAKE_SOURCE_DIR}/runtime/include)
target_link_libraries(kq9e_netplay PUBLIC ntr_runtime)
if(WIN32)
  target_link_libraries(kq9e_netplay PUBLIC ws2_32)
endif()
add_executable(kq9e-relay netplay/relay_main.cpp)
if(WIN32)
  target_link_libraries(kq9e-relay PRIVATE ws2_32)
  if(NOT MSVC)
    target_link_options(kq9e-relay PRIVATE -static -static-libgcc -static-libstdc++)
  endif()
endif()

# [MODS] Mod folder scanner, Stage C archive merger, NitroFS applicator, and netplay hash helper.
add_library(kq9e_mods STATIC mods.cpp archive_patch.cpp)
target_link_libraries(kq9e_mods PUBLIC ntr_common)

# Version header / RC include (single source of truth: VERSION file, read at top-level configure).
set(KQ9E_VERSION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/kq9e_version.h")
file(WRITE "${KQ9E_VERSION_HEADER}"
  "#pragma once\n"
  "#define KQ9E_VERSION_STRING \"${KQ9E_VERSION}\"\n"
  "#define KQ9E_VERSION_DOT4 \"${KQ9E_VERSION_DOT4}\"\n"
  "#define KQ9E_GIT_COMMIT \"${KQ9E_GIT_COMMIT}\"\n")
set(KQ9E_VERSION_RCINC "${CMAKE_CURRENT_BINARY_DIR}/kq9e_version.rcinc")
file(WRITE "${KQ9E_VERSION_RCINC}"
  "#define KQ9E_VER_COMMA ${KQ9E_VERSION_COMMA}\n"
  "#define KQ9E_VER_DOT4 \"${KQ9E_VERSION_DOT4}\"\n"
  "#define KQ9E_VER_STRING \"${KQ9E_VERSION}\"\n")

# Headless test runner.
add_executable(kq9e-headless headless.cpp kq9e_hooks.cpp module_loader.cpp)
target_include_directories(kq9e-headless PRIVATE ${CMAKE_SOURCE_DIR}/runtime/include)
target_link_libraries(kq9e-headless PRIVATE kq9e_mods kq9e_netplay ntr_runtime ntr_common)
if(NOT MSVC AND NOT APPLE)
  target_link_libraries(kq9e-headless PRIVATE "$<LINK_GROUP:RESCAN,ntr_runtime,melonds_core,melonds_net>" ${CMAKE_DL_LIBS})
endif()

# The game window: "Four Swords Recomp". Setup (setup.cpp) is built in: the config files and the module header are
# embedded, and the recompiler is linked in, so the program builds the game from the player's ROM.
set(KQ9E_EMBED_DIR ${CMAKE_CURRENT_BINARY_DIR}/embed)
set(KQ9E_EMBED_FILES "")
# [ARM7-WIN] Include arm7.txt in the embedded config assets so FourSwordsRecomp.exe's built-in setup
# recompiles ARM7 modules too (previously only the dev-mode KQ9E_ROM rule depended on arm7.txt).
foreach(region_dir IN ITEMS "" "eu")
  foreach(f functions.txt arm7.txt labels.txt hooks.txt regions.txt)
    if(region_dir STREQUAL "")
      set(src ${KQ9E_CONFIG}/${f})
      set(dst ${KQ9E_EMBED_DIR}/kq9e/${f})
    else()
      set(src ${CMAKE_SOURCE_DIR}/kq9e/config/${region_dir}/${f})
      set(dst ${KQ9E_EMBED_DIR}/kq9e/${region_dir}/${f})
    endif()
    configure_file(${src} ${dst} COPYONLY)
    list(APPEND KQ9E_EMBED_FILES ${dst})
  endforeach()
endforeach()
configure_file(${CMAKE_SOURCE_DIR}/runtime/include/ntr/recomp.h ${KQ9E_EMBED_DIR}/recomp.h COPYONLY)
list(APPEND KQ9E_EMBED_FILES ${KQ9E_EMBED_DIR}/recomp.h)
foreach(font selawk.ttf KQ9EPagella-Bold.ttf Inconsolata-Regular.ttf)
  configure_file(${CMAKE_SOURCE_DIR}/assets/fonts/${font} ${KQ9E_EMBED_DIR}/fonts/${font} COPYONLY)
  list(APPEND KQ9E_EMBED_FILES ${KQ9E_EMBED_DIR}/fonts/${font})
endforeach()
set(KQ9E_ASSETS ${CMAKE_CURRENT_BINARY_DIR}/kq9e_assets.cpp)
add_custom_command(
  OUTPUT ${KQ9E_ASSETS}
  COMMAND ${CMAKE_COMMAND} -D BASE_DIR=${KQ9E_EMBED_DIR} -D OUTPUT=${KQ9E_ASSETS} -D "FILES=${KQ9E_EMBED_FILES}"
          -P ${CMAKE_SOURCE_DIR}/cmake/EmbedFiles.cmake
  DEPENDS ${KQ9E_EMBED_FILES} ${CMAKE_SOURCE_DIR}/cmake/EmbedFiles.cmake
  VERBATIM)

# Dear ImGui (menus, preferences, setup screen) on SDL3's renderer.
set(KQ9E_IMGUI ${CMAKE_SOURCE_DIR}/third_party/imgui)
add_library(kq9e_imgui STATIC ${KQ9E_IMGUI}/imgui.cpp ${KQ9E_IMGUI}/imgui_draw.cpp ${KQ9E_IMGUI}/imgui_tables.cpp
            ${KQ9E_IMGUI}/imgui_widgets.cpp ${KQ9E_IMGUI}/backends/imgui_impl_sdl3.cpp
            ${KQ9E_IMGUI}/backends/imgui_impl_sdlrenderer3.cpp)
target_include_directories(kq9e_imgui PUBLIC ${KQ9E_IMGUI})
target_compile_definitions(kq9e_imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
target_link_libraries(kq9e_imgui PUBLIC SDL3::SDL3-static)

add_executable(FourSwordsRecomp WIN32 app.cpp app_settings.cpp i18n.cpp paths.cpp online_ui.cpp screen_filter.cpp setup.cpp cia.cpp zip_file.cpp ui_shot.cpp ui_theme.cpp console_ui.cpp rom_server.cpp kq9e_hooks.cpp module_loader.cpp
                ${KQ9E_ASSETS})
target_compile_definitions(FourSwordsRecomp PRIVATE KQ9E_CONSOLE_UI_DEFAULT=$<BOOL:${KQ9E_CONSOLE_UI_DEFAULT}>)
if(WIN32)
  target_sources(FourSwordsRecomp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/res/app.rc)
  set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/res/app.rc PROPERTIES OBJECT_DEPENDS "${KQ9E_VERSION_RCINC}")
  target_compile_options(FourSwordsRecomp PRIVATE "$<$<COMPILE_LANGUAGE:RC>:/I${CMAKE_CURRENT_BINARY_DIR}>")
endif()
target_include_directories(FourSwordsRecomp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/runtime/include ${CMAKE_SOURCE_DIR}/runtime/src
                           ${CMAKE_SOURCE_DIR}/third_party/melonDS/src ${CMAKE_SOURCE_DIR}/third_party/rl-achievements/include ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(FourSwordsRecomp PRIVATE kq9e_mods kq9e_netplay ntr_recomp ntr_runtime ntr_common kq9e_imgui SDL3::SDL3-static)
# Update check (background GitHub release poll; no auto-download) and the public relay list, both
# over the shared HTTPS GET in http_client.cpp.
target_sources(FourSwordsRecomp PRIVATE update_check.cpp http_client.cpp relay_directory.cpp ra.cpp)
target_link_libraries(FourSwordsRecomp PRIVATE rl_achievements)
if(WIN32)
  target_link_libraries(FourSwordsRecomp PRIVATE winhttp shell32)
elseif(APPLE)
  find_package(CURL QUIET)
  if(CURL_FOUND)
    target_link_libraries(FourSwordsRecomp PRIVATE CURL::libcurl)
    target_compile_definitions(FourSwordsRecomp PRIVATE KQ9E_HAVE_CURL=1)
  endif()
else()
  find_package(CURL REQUIRED)
  target_link_libraries(FourSwordsRecomp PRIVATE CURL::libcurl)
  target_compile_definitions(FourSwordsRecomp PRIVATE KQ9E_HAVE_CURL=1)
endif()
if(NOT MSVC AND NOT APPLE)
  target_link_libraries(FourSwordsRecomp PRIVATE "$<LINK_GROUP:RESCAN,ntr_runtime,melonds_core,melonds_net>" ${CMAKE_DL_LIBS})
endif()
if(WIN32 AND NOT MSVC)
  target_link_options(FourSwordsRecomp PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# Bundle UI fonts next to the executable so the app works from the build tree.
add_custom_command(TARGET FourSwordsRecomp POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:FourSwordsRecomp>/fonts"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/assets/fonts" "$<TARGET_FILE_DIR:FourSwordsRecomp>/fonts"
  COMMENT "Copying bundled fonts")


# Developer tool (Linux): screen filters drawn offscreen into image files.
if(NOT WIN32)
  add_executable(filter-preview tools/filter_preview.cpp screen_filter.cpp i18n.cpp)
  target_link_libraries(filter-preview PRIVATE SDL3::SDL3-static)
endif()
