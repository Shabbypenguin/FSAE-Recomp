add_library(ntr_common STATIC
  src/aes.cpp
  src/blz.cpp
  src/process.cpp
  src/rom.cpp
  # [MODS] Runtime NitroFS + TWL digest repacking support.
  src/rom_patch.cpp
  src/sha1.cpp
  src/known_roms.cpp
)
target_include_directories(ntr_common PUBLIC include)
