cmake_minimum_required(VERSION 3.16)

set(RC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/rcheevos/src)

file(GLOB RC_RUNTIME ${RC}/runtime/*.c)
file(GLOB RC_UTIL    ${RC}/util/*.c)
file(GLOB RC_CLIENT  ${RC}/client/*.c)
file(GLOB RC_API     ${RC}/api/*.c)

add_library(rl_achievements STATIC
  src/rl_achievements.c
  src/rl_ra.c
  third_party/cjson/cJSON.c
  ${RC_RUNTIME}
  ${RC_UTIL}
  ${RC_CLIENT}
  ${RC_API}
  ${RC}/hash/rc_hash.c
  ${RC}/hash/rc_hash_rom.c
  ${RC}/hash/rc_hash_disc.c
  ${RC}/hash/rc_cdreader.c)

target_include_directories(rl_achievements
  PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/rcheevos/include
          ${CMAKE_CURRENT_SOURCE_DIR}/third_party/rcheevos/src
          ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cjson)

target_compile_definitions(rl_achievements PRIVATE
  RC_DISABLE_LUA
  RL_ACH_WITH_RA
  RC_CLIENT_SUPPORTS_HASH
  RC_HASH_NO_ENCRYPTED
  RC_HASH_NO_ZIP)

if(NOT WIN32)
  find_package(Threads REQUIRED)
  target_link_libraries(rl_achievements PUBLIC Threads::Threads m ${CMAKE_DL_LIBS})
endif()

if(WIN32 AND MINGW)
  target_link_libraries(rl_achievements PUBLIC pthread)
endif()