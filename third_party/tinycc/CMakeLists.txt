if(WIN32)
  set(TCC_SOURCES
    libtcc.c tcctools.c tccpp.c tccgen.c tccdbg.c tccelf.c tccasm.c tccrun.c
    x86_64-gen.c x86_64-link.c i386-asm.c tccpe.c)
else()
  set(TCC_SOURCES
    libtcc.c tcctools.c tccpp.c tccgen.c tccdbg.c tccelf.c tccasm.c tccrun.c
    x86_64-gen.c x86_64-link.c i386-asm.c)
endif()
add_library(tcc STATIC ${TCC_SOURCES})
target_include_directories(tcc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(WIN32)
  target_include_directories(tcc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/shim)
  target_compile_definitions(tcc PRIVATE TCC_TARGET_X86_64 TCC_TARGET_PE ONE_SOURCE=0
    TCC_VERSION="${PROJECT_VERSION}" CONFIG_TCCDIR=".")
else()
  target_include_directories(tcc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_compile_definitions(tcc PRIVATE TCC_TARGET_X86_64 ONE_SOURCE=0
    TCC_VERSION="${PROJECT_VERSION}" CONFIG_TCCDIR=".")
endif()
if(MSVC)
  target_compile_options(tcc PRIVATE /w)
  target_compile_definitions(tcc PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(tcc PRIVATE -w)
endif()
