# bsnes (GPL-3) - the accuracy-focused Super NES emulator, used for Super Mario World
# in Classic Mode and as the reference the SMW recompilation is checked against (M5).
# Built from a pinned commit as a static library through its libretro front-end.

FetchContent_Declare(bsnes_core
  GIT_REPOSITORY https://github.com/bsnes-emu/bsnes.git
  GIT_TAG        d217a2c6a465959876c142076a526dac3c9329f4)
FetchContent_MakeAvailable(bsnes_core)  # no CMakeLists upstream: this only downloads

set(_b ${bsnes_core_SOURCE_DIR}/bsnes)

set(_bsnes_cpp
  ${_b}/target-libretro/libretro.cpp
  ${_b}/emulator/emulator.cpp
  ${_b}/filter/filter.cpp
  ${_b}/lzma/lzma.cpp
  ${_b}/processor/arm7tdmi/arm7tdmi.cpp
  ${_b}/processor/spc700/spc700.cpp
  ${_b}/processor/wdc65816/wdc65816.cpp
  ${_b}/sfc/cartridge/cartridge.cpp
  ${_b}/sfc/controller/controller.cpp
  ${_b}/sfc/coprocessor/coprocessor.cpp
  ${_b}/sfc/cpu/cpu.cpp
  ${_b}/sfc/dsp/dsp.cpp
  ${_b}/sfc/expansion/expansion.cpp
  ${_b}/sfc/interface/interface.cpp
  ${_b}/sfc/memory/memory.cpp
  ${_b}/sfc/ppu-fast/ppu.cpp
  ${_b}/sfc/ppu/ppu.cpp
  ${_b}/sfc/slot/slot.cpp
  ${_b}/sfc/smp/smp.cpp
  ${_b}/sfc/system/system.cpp)

# Super Game Boy support (SameBoy) and the coroutine library are C.
set(_bsnes_c
  ${bsnes_core_SOURCE_DIR}/libco/libco.c
  ${_b}/gb/Core/apu.c ${_b}/gb/Core/camera.c ${_b}/gb/Core/display.c ${_b}/gb/Core/gb.c
  ${_b}/gb/Core/joypad.c ${_b}/gb/Core/mbc.c ${_b}/gb/Core/memory.c ${_b}/gb/Core/printer.c
  ${_b}/gb/Core/random.c ${_b}/gb/Core/rewind.c ${_b}/gb/Core/rumble.c ${_b}/gb/Core/save_state.c
  ${_b}/gb/Core/sgb.c ${_b}/gb/Core/sm83_cpu.c ${_b}/gb/Core/timing.c)

add_library(smbg_bsnes STATIC ${_bsnes_cpp} ${_bsnes_c})
set_target_properties(smbg_bsnes PROPERTIES CXX_STANDARD 17 C_STANDARD 11)
target_include_directories(smbg_bsnes PRIVATE ${_b} ${bsnes_core_SOURCE_DIR})
target_include_directories(smbg_bsnes INTERFACE ${_b}/target-libretro ${_b}/gb/Core)  # libretro.h, SameBoy
target_compile_definitions(smbg_bsnes PRIVATE
  BUILD_PERFORMANCE GB_INTERNAL GB_DISABLE_DEBUGGER GB_DISABLE_CHEATS _GNU_SOURCE
  GB_VERSION="1.0.2" NDEBUG)
target_compile_options(smbg_bsnes PRIVATE
  -O3 -fno-strict-aliasing -fwrapv -Wno-everything -Wno-multichar -Wno-narrowing)
target_link_libraries(smbg_bsnes PUBLIC ws2_32 ole32)
