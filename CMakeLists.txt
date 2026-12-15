cmake_minimum_required(VERSION 3.28)
# The program carries its C/C++ runtime (no Visual C++ redistributable to install), for every target including the fetched ones.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" FSR_VERSION LIMIT_COUNT 1)
string(STRIP "${FSR_VERSION}" FSR_VERSION)
project(FourSwordsRecomp VERSION "${FSR_VERSION}" LANGUAGES C CXX)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

# Version: single source of truth is the VERSION file at repo root.
string(REPLACE "." ";" _fsr_ver_parts "${FSR_VERSION}")
list(LENGTH _fsr_ver_parts _fsr_ver_n)
while(_fsr_ver_n LESS 4)
  list(APPEND _fsr_ver_parts 0)
  list(LENGTH _fsr_ver_parts _fsr_ver_n)
endwhile()
list(GET _fsr_ver_parts 0 FSR_VERSION_MAJOR)
list(GET _fsr_ver_parts 1 FSR_VERSION_MINOR)
list(GET _fsr_ver_parts 2 FSR_VERSION_PATCH)
list(GET _fsr_ver_parts 3 FSR_VERSION_TWEAK)
set(FSR_VERSION_COMMA "${FSR_VERSION_MAJOR},${FSR_VERSION_MINOR},${FSR_VERSION_PATCH},${FSR_VERSION_TWEAK}")
set(FSR_VERSION_DOT4 "${FSR_VERSION_MAJOR}.${FSR_VERSION_MINOR}.${FSR_VERSION_PATCH}.${FSR_VERSION_TWEAK}")

# Optional git commit (best-effort, omitted if git is unavailable).
set(FSR_GIT_COMMIT "")
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${CMAKE_SOURCE_DIR}/.git")
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE _fsr_git_out
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE _fsr_git_rc)
  if(_fsr_git_rc EQUAL 0 AND NOT "${_fsr_git_out}" STREQUAL "")
    set(FSR_GIT_COMMIT "${_fsr_git_out}")
  endif()
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
  # /EHsc: teakra (bundled with melonDS) throws on unimplemented DSP opcodes, and clang-cl disables
  # C++ exceptions without this flag.
  add_compile_options(/W4 /permissive- /utf-8 /wd4100 /wd4201 /EHsc)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  add_compile_options(-Wall -Wextra -Wno-unused-parameter)
endif()

# A build for a release package (tools/package.py): no path of the build machine ends up in the binary or its debug info.
option(KQ9E_PACKAGE "Build for a release package" OFF)
if(KQ9E_PACKAGE)
  if(MSVC)
    add_compile_options("/clang:-ffile-prefix-map=${CMAKE_SOURCE_DIR}=." "/clang:-ffile-prefix-map=${CMAKE_BINARY_DIR}=.build")
    add_link_options(/Brepro "/PDBALTPATH:%_PDB%")
  else()
    add_compile_options("-ffile-prefix-map=${CMAKE_SOURCE_DIR}=." "-ffile-prefix-map=${CMAKE_BINARY_DIR}=.build")
    add_link_options(-static-libstdc++ -static-libgcc)  # (the package runs on systems with other versions of them)
  endif()
endif()

option(KQ9E_BUILD_TESTS "Build unit tests" ON)
option(KQ9E_BUILD_GAME "Build the runtime and game executable (needs the vendored melonDS source in third_party/melonDS)" ON)

# blip-buf (Shay Green, LGPL-2.1-or-later): band-limited resampling. The native SPU's output stage
# uses it to convert the mixer tick rate to the host's, and melonDS's SPU uses it too while melonDS
# is still here. Vendored as our own dependency at third_party/blip-buf rather than used out of
# melonDS's tree, so it does not disappear when melonDS's SPU.cpp does. Declared here, above the
# KQ9E_BUILD_GAME guard, because the ROM-free test build needs it without melonDS.
add_library(blip_buf STATIC third_party/blip-buf/blip_buf.c)
target_include_directories(blip_buf SYSTEM PUBLIC third_party/blip-buf)

add_subdirectory(common)
add_subdirectory(recompiler)
add_subdirectory(tools)
if(KQ9E_BUILD_GAME)
  add_subdirectory(third_party)
  add_subdirectory(runtime)
  add_subdirectory(kq9e)
endif()

if(KQ9E_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
