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

# ---------------------------------------------------------------------------
# Hooks for the recompiled Super Mario World (M5): small, marker-guarded patches to
# the downloaded source, applied once at configure time.
#  - CPU::smbgHook replaces CPU::main() while a recompiled game runs (the recompiled code
#    then runs on the CPU's own coroutine and calls bsnes's instruction routines).
#  - CPU::smbgService() is exactly what main() does when it isn't running an instruction
#    (WAI/STP, NMI/IRQ/reset entry), so compiled code takes interrupts at the same points.
#  - CPU::smbgTrace is called before each instruction bsnes interprets (coverage, debugging).
#  - Coroutine stacks grow from 32 KiB to 1 MiB for the recompiled call chains.
function(smbg_patch_bsnes file marker from to)
  file(READ "${file}" _txt)
  string(FIND "${_txt}" "${marker}" _have)
  if(_have EQUAL -1)
    string(FIND "${_txt}" "${from}" _at)
    if(_at EQUAL -1)
      message(FATAL_ERROR "bsnes patch: pattern not found in ${file}")
    endif()
    string(REPLACE "${from}" "${to}" _txt "${_txt}")
    file(WRITE "${file}" "${_txt}")
  endif()
endfunction()

smbg_patch_bsnes(${_b}/sfc/cpu/cpu.hpp "smbgHook"
  [=[  auto main() -> void;
]=]
  [=[  auto main() -> void;
  //smbg (Super Mario Beginnings): recompiled-code hooks
  static inline void (*smbgHook)() = nullptr;
  static inline void (*smbgTrace)() = nullptr;
  auto smbgService() -> int;  //0: run an instruction; 1: entered an interrupt handler; 2: other
]=])

smbg_patch_bsnes(${_b}/sfc/cpu/cpu.cpp "smbgHook"
  [=[auto CPU::main() -> void {
  if(r.wai) return instructionWait();
  if(r.stp) return instructionStop();
  if(!status.interruptPending) return instruction();
]=]
  [=[auto CPU::smbgService() -> int {
  if(r.wai) { instructionWait(); return 2; }
  if(r.stp) { instructionStop(); return 2; }
  if(!status.interruptPending) return 0;
  if(status.nmiPending) {
    status.nmiPending = 0;
    r.vector = r.e ? 0xfffa : 0xffea;
    interrupt();
    return 1;
  }
  if(status.irqPending) {
    status.irqPending = 0;
    r.vector = r.e ? 0xfffe : 0xffee;
    interrupt();
    return 1;
  }
  if(status.resetPending) {
    status.resetPending = 0;
    for(uint repeat : range(22)) step<6,0>();
    r.vector = 0xfffc;
    interrupt();
    return 1;
  }
  status.interruptPending = 0;
  return 2;
}

auto CPU::main() -> void {
  if(smbgHook) return smbgHook();
  if(r.wai) return instructionWait();
  if(r.stp) return instructionStop();
  if(!status.interruptPending) { if(smbgTrace) smbgTrace(); return instruction(); }
]=])

smbg_patch_bsnes(${_b}/sfc/sfc.hpp "128_KiB"
  [=[enum : uint { Size = 4_KiB * sizeof(void*) };]=]
  [=[enum : uint { Size = 128_KiB * sizeof(void*) };  //smbg: 1 MiB for recompiled call chains]=])

# bsnes internals for the SNES runtime and the generated SMW code: same headers, defines
# and language level as the library itself (struct layouts must match).
add_library(smbg_bsnes_internal INTERFACE)
target_include_directories(smbg_bsnes_internal SYSTEM INTERFACE ${_b} ${bsnes_core_SOURCE_DIR})
target_compile_definitions(smbg_bsnes_internal INTERFACE
  BUILD_PERFORMANCE GB_INTERNAL GB_DISABLE_DEBUGGER GB_DISABLE_CHEATS _GNU_SOURCE GB_VERSION="1.0.2")
target_compile_options(smbg_bsnes_internal INTERFACE -fno-strict-aliasing -fwrapv -Wno-multichar -Wno-narrowing)
target_link_libraries(smbg_bsnes_internal INTERFACE smbg_bsnes)

# The libretro front-end queues audio in fixed-size batches and never clears the queue, so
# samples from a previous game load leak into the next one. Start every load empty (this
# also makes back-to-back runs comparable sample for sample).
smbg_patch_bsnes(${_b}/target-libretro/libretro.cpp "smbg: fresh audio"
  [=[RETRO_API bool retro_load_game(const retro_game_info *game)
{
]=]
  [=[RETRO_API bool retro_load_game(const retro_game_info *game)
{
	audio_buffer_index = 0;  //smbg: fresh audio queue for every load
]=])

# The libretro front-end exposes no memory (retro_get_memory_data returns null). Expose work
# RAM and video RAM: the Jukebox reads SMW's "song now playing" byte, and verify-smw hashes
# both every frame.
smbg_patch_bsnes(${_b}/sfc/cpu/cpu.cpp "smbgMemory"
  [=[auto CPU::smbgService() -> int {]=]
  [=[//smbg: memory for the libretro front-end (see target-libretro/libretro.cpp)
auto smbgMemory(unsigned id, unsigned* size) -> void* {
  if(id == 2) { *size = sizeof(cpu.wram); return cpu.wram; }  //RETRO_MEMORY_SYSTEM_RAM
  if(id == 3) {                                                 //RETRO_MEMORY_VIDEO_RAM
    *size = 64 * 1024;
    return system.fastPPU() ? (void*)ppufast.vram : (void*)ppu.smbgVRAM();
  }
  if(id == 0x100) { *size = sizeof(dsp.apuram); return dsp.apuram; }  //smbg: APU RAM (SPC700 + DSP)
  *size = 0;
  return nullptr;
}

auto CPU::smbgService() -> int {]=])

smbg_patch_bsnes(${_b}/target-libretro/libretro.cpp "smbgMemory"
  [=[RETRO_API void *retro_get_memory_data(unsigned id)
{
	return nullptr;
}

RETRO_API size_t retro_get_memory_size(unsigned id)
{
	return 0;
}]=]
  [=[namespace SuperFamicom { auto smbgMemory(unsigned id, unsigned* size) -> void*; }  //smbg: sfc/cpu/cpu.cpp

RETRO_API void *retro_get_memory_data(unsigned id)
{
	unsigned size = 0;
	return SuperFamicom::smbgMemory(id, &size);
}

RETRO_API size_t retro_get_memory_size(unsigned id)
{
	unsigned size = 0;
	SuperFamicom::smbgMemory(id, &size);
	return size;
}]=])

smbg_patch_bsnes(${_b}/sfc/ppu/ppu.hpp "smbgVRAM"
  [=[struct PPU : Thread, PPUcounter {
]=]
  [=[struct PPU : Thread, PPUcounter {
  auto smbgVRAM() -> uint16* { return vram.data; }  //smbg: read by smbgMemory (sfc/cpu/cpu.cpp)
]=])
