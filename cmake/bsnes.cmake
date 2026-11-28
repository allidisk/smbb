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

# Save states for the recompiled Super Mario World (M6): its native call stack lives on
# bsnes's CPU coroutine, so the state must be the unsynchronized kind, which stores every
# coroutine's stack as is (libco amd64 is serializable, and Thread::create reuses each
# thread's memory, so the addresses inside stay valid for the rest of the session).
# retro_unserialize loads both kinds.
smbg_patch_bsnes(${_b}/target-libretro/libretro.cpp "smbg_serialize_nosync"
  [=[RETRO_API bool retro_unserialize(const void *data, size_t size)
{]=]
  [=[//smbg: an unsynchronized state (coroutine stacks included) into `data`; returns its size
//(nothing is written if `capacity` is smaller).
RETRO_API size_t smbg_serialize_nosync(void *data, size_t capacity)
{
	auto state = emulator->serialize(false);
	if(data && capacity >= state.size()) memcpy(data, state.data(), state.size());
	return state.size();
}

RETRO_API bool retro_unserialize(const void *data, size_t size)
{]=])

# Frame capture for the enhanced SMW renderer (M6, runtime/snes/ppu_capture.cpp): a hook at
# the start of every scanline (after the PPU's own per-line setup) and one before every PPU
# register write, plus read access to the PPU's state.
smbg_patch_bsnes(${_b}/sfc/ppu/ppu.hpp "smbgLine"
  [=[  auto smbgVRAM() -> uint16* { return vram.data; }  //smbg: read by smbgMemory (sfc/cpu/cpu.cpp)
]=]
  [=[  auto smbgVRAM() -> uint16* { return vram.data; }  //smbg: read by smbgMemory (sfc/cpu/cpu.cpp)
  static inline void (*smbgLine)() = nullptr;               //smbg: frame capture, every scanline
  static inline void (*smbgWrite)(uint, uint8) = nullptr;  //smbg: frame capture, every register write
  friend struct SmbgPpuCapture;
]=])

smbg_patch_bsnes(${_b}/sfc/ppu/main.cpp "smbgLine"
  [=[  window.scanline();
  screen.scanline();
]=]
  [=[  window.scanline();
  screen.scanline();
  if(smbgLine) smbgLine();  //smbg: frame capture
]=])

smbg_patch_bsnes(${_b}/sfc/ppu/io.cpp "smbgWrite"
  [=[auto PPU::writeIO(uint addr, uint8 data) -> void {
  cpu.synchronizePPU();
]=]
  [=[auto PPU::writeIO(uint addr, uint8 data) -> void {
  cpu.synchronizePPU();
  if(smbgWrite) smbgWrite(addr, data);  //smbg: frame capture
]=])

# ... and at the end of every frame, as the CPU reaches vertical blank: that is when the
# frame is handed to libretro, possibly before the PPU's own line-225 step runs.
smbg_patch_bsnes(${_b}/sfc/ppu/ppu.hpp "smbgFrame"
  [=[  static inline void (*smbgWrite)(uint, uint8) = nullptr;  //smbg: frame capture, every register write
]=]
  [=[  static inline void (*smbgWrite)(uint, uint8) = nullptr;  //smbg: frame capture, every register write
  static inline void (*smbgFrame)() = nullptr;              //smbg: frame capture, the frame is complete
]=])

smbg_patch_bsnes(${_b}/sfc/cpu/timing.cpp "smbgFrame"
  [=[    if(system.fastPPU()) PPUfast::Line::flush();
    scheduler.leave(Scheduler::Event::Frame);]=]
  [=[    if(system.fastPPU()) PPUfast::Line::flush();
    if(PPU::smbgFrame) PPU::smbgFrame();  //smbg: frame capture
    scheduler.leave(Scheduler::Event::Frame);]=])

# Drawing off (M6): with the enhanced renderer on, nobody looks at the PPU's own pixels (the
# GPU redraws every frame from the capture), so the per-pixel background fetches and the
# pixel pipeline are skipped. Everything the CPU can see stays: sprite evaluation and fetch
# (range/time-over flags, OAM latch) and the PPU's timing.
smbg_patch_bsnes(${_b}/sfc/ppu/ppu.hpp "smbgNoDraw"
  [=[  static inline void (*smbgFrame)() = nullptr;              //smbg: frame capture, the frame is complete
]=]
  [=[  static inline void (*smbgFrame)() = nullptr;              //smbg: frame capture, the frame is complete
  static inline bool smbgNoDraw = false;                     //smbg: skip drawing pixels (enhanced renderer)
]=])

smbg_patch_bsnes(${_b}/sfc/ppu/main.cpp "smbgNoDraw"
  [=[template<uint Cycle>
auto PPU::cycle() -> void {
  if constexpr(Cycle >=  0 && Cycle <= 1016 && (Cycle -  0) % 8 == 0) cycleObjectEvaluate();
  if constexpr(Cycle >=  0 && Cycle <= 1054 && (Cycle -  0) % 4 == 0) cycleBackgroundFetch<(Cycle - 0) / 4 & 7>();
  if constexpr(Cycle == 56                                          ) cycleBackgroundBegin();
  if constexpr(Cycle >= 56 && Cycle <= 1078 && (Cycle - 56) % 4 == 0) cycleBackgroundBelow();
  if constexpr(Cycle >= 56 && Cycle <= 1078 && (Cycle - 56) % 4 == 2) cycleBackgroundAbove();
  if constexpr(Cycle >= 56 && Cycle <= 1078 && (Cycle - 56) % 4 == 2) cycleRenderPixel();
  step();
}]=]
  [=[template<uint Cycle>
auto PPU::cycle() -> void {
  if constexpr(Cycle >=  0 && Cycle <= 1016 && (Cycle -  0) % 8 == 0) cycleObjectEvaluate();
  if(!smbgNoDraw) {  //smbgNoDraw: the enhanced renderer draws instead
  if constexpr(Cycle >=  0 && Cycle <= 1054 && (Cycle -  0) % 4 == 0) cycleBackgroundFetch<(Cycle - 0) / 4 & 7>();
  if constexpr(Cycle == 56                                          ) cycleBackgroundBegin();
  if constexpr(Cycle >= 56 && Cycle <= 1078 && (Cycle - 56) % 4 == 0) cycleBackgroundBelow();
  if constexpr(Cycle >= 56 && Cycle <= 1078 && (Cycle - 56) % 4 == 2) cycleBackgroundAbove();
  if constexpr(Cycle >= 56 && Cycle <= 1078 && (Cycle - 56) % 4 == 2) cycleRenderPixel();
  }
  step();
}]=])

# Smaller unsynchronized states (M6): a coroutine's live memory is its saved registers (the
# first 256 bytes, libco amd64) and its stack from the saved stack pointer to the top, so only
# those are stored (run-ahead saves and loads a state every frame; the stacks are 1 MiB each).
smbg_patch_bsnes(${_b}/sfc/sfc.hpp "smbg: live stack"
  [=[    auto serializeStack(serializer& s) -> void {
      static uint8_t stack[Thread::Size];
      bool active = co_active() == thread;

      if(s.mode() == serializer::Size) {
        s.array(stack, Thread::Size);
        s.boolean(active);
      }

      if(s.mode() == serializer::Load) {
        s.array(stack, Thread::Size);
        s.boolean(active);
        memory::copy(thread, stack, Thread::Size);
        if(active) scheduler.active = thread;
      }

      if(s.mode() == serializer::Save) {
        memory::copy(stack, thread, Thread::Size);
        s.array(stack, Thread::Size);
        s.boolean(active);
      }
    }]=]
  [=[    auto serializeStack(serializer& s) -> void {  //smbg: live stack only
      static uint8_t stack[Thread::Size];
      auto memory = (uint8_t*)thread;
      bool active = co_active() == thread;
      uint32_t begin = 256;

      if(s.mode() == serializer::Size) {  //the largest it can be
        s.integer(begin);
        s.array(stack, 256);
        s.array(stack, Thread::Size);
        s.boolean(active);
      }

      if(s.mode() == serializer::Save) {
        uintptr_t sp = *(uintptr_t*)memory;  //libco amd64 keeps the saved stack pointer first
        uintptr_t base = (uintptr_t)memory;
        if(sp > base + 512 && sp < base + Thread::Size) begin = uint32_t(sp - base - 256) & ~15u;
        s.integer(begin);
        s.array(memory, 256);
        s.array(memory + begin, Thread::Size - begin);
        s.boolean(active);
      }

      if(s.mode() == serializer::Load) {
        s.integer(begin);
        if(begin < 256 || begin > Thread::Size) begin = 256;
        s.array(memory, 256);
        s.array(memory + begin, Thread::Size - begin);
        s.boolean(active);
        if(active) scheduler.active = thread;
      }
    }]=])

# The front-end's audio batch isn't part of a state: run-ahead's extra frame would leave its
# samples in it (and push the real frame's out with its own). Every frame's samples are handed
# over when the frame ends, and whatever is left after a state load is dropped.
smbg_patch_bsnes(${_b}/target-libretro/libretro.cpp "smbg_audio_flush"
  [=[		audio_batch_cb(audio_buffer, audio_buffer_max/2);
		audio_buffer_index = 0;
	}
}
]=]
  [=[		audio_batch_cb(audio_buffer, audio_buffer_max/2);
		audio_buffer_index = 0;
	}
}

//smbg: hand over (keep) or drop the samples still batched
RETRO_API void smbg_audio_flush(bool keep)
{
	if (keep && audio_buffer_index) audio_batch_cb(audio_buffer, audio_buffer_index/2);
	audio_buffer_index = 0;
}
]=])

# Independent music and sound effects for SMW (M6): every write from the CPU to the sound
# chip's ports, so the music and effects voices (runtime/snes/apu_ports.cpp) see the same
# traffic, at the same times, as the real sound chip.
smbg_patch_bsnes(${_b}/sfc/cpu/cpu.hpp "smbgApuWrite"
  [=[  static inline void (*smbgTrace)() = nullptr;
]=]
  [=[  static inline void (*smbgTrace)() = nullptr;
  static inline void (*smbgApuWrite)(uint port, uint8 data) = nullptr;  //smbg: CPU -> sound chip ports
]=])

smbg_patch_bsnes(${_b}/sfc/cpu/io.cpp "smbgApuWrite"
  [=[auto CPU::writeAPU(uint addr, uint8 data) -> void {
  synchronizeSMP();
]=]
  [=[auto CPU::writeAPU(uint addr, uint8 data) -> void {
  synchronizeSMP();
  if(smbgApuWrite) smbgApuWrite(addr & 3, data);  //smbg: independent sound
]=])

# ... and a snapshot of the sound chip (runtime/snes/apu_ports.cpp builds an .spc image from
# it): the voices take the real sound chip's state after every upload instead of replaying the
# upload handshake (SMW's driver only checks its ports on timer ticks, and the voices' ticks
# needn't line up with the real chip's, so a voice could miss the start of an upload).
smbg_patch_bsnes(${_b}/sfc/smp/smp.hpp "SmbgSpcImage"
  [=[  uint8 iplrom[64];

private:]=]
  [=[  uint8 iplrom[64];
  friend struct SmbgSpcImage;  //smbg: runtime/snes/apu_ports.cpp

private:]=])

# No slowdown (M6, runtime/snes/rt65816.cpp): when a frame's vertical blank starts and SMW hasn't
# reached its wait-for-the-next-frame loop yet (a frame that would lag), time stops for
# everything but the CPU (step() returns before any clock moves, like bsnes's own overclock),
# until the game gets there or a cap runs out. The runtime reports the wait loop (smbgIdle).
smbg_patch_bsnes(${_b}/sfc/cpu/cpu.hpp "smbgHoldOn"
  [=[  static inline void (*smbgApuWrite)(uint port, uint8 data) = nullptr;  //smbg: CPU -> sound chip ports
]=]
  [=[  static inline void (*smbgApuWrite)(uint port, uint8 data) = nullptr;  //smbg: CPU -> sound chip ports
  //smbg: no slowdown. Watch: count lag frames; HoldOn: also hold the clock for the game.
  bool smbgWatchWait = false, smbgHoldOn = false;
  bool smbgIdle = false, smbgHold = false;  //in the wait loop; holding now
  int smbgHoldLeft = 0, smbgSinceIdle = 99;
  uint64 smbgLagFrames = 0;
]=])

smbg_patch_bsnes(${_b}/sfc/cpu/timing.cpp "smbgHold"
  [=[template<uint Clocks, bool Synchronize>
auto CPU::step() -> void {
  static_assert(Clocks == 2 || Clocks == 4 || Clocks == 6 || Clocks == 8 || Clocks == 10 || Clocks == 12);
]=]
  [=[template<uint Clocks, bool Synchronize>
auto CPU::step() -> void {
  static_assert(Clocks == 2 || Clocks == 4 || Clocks == 6 || Clocks == 8 || Clocks == 10 || Clocks == 12);
  if(smbgHold) {  //smbg: no slowdown, only the CPU runs
    if(smbgIdle || (smbgHoldLeft -= int(Clocks)) <= 0) {
      if(!smbgIdle) smbgLagFrames++;
      smbgHold = false;
    } else {
      return;
    }
  }
]=])

smbg_patch_bsnes(${_b}/sfc/cpu/timing.cpp "smbgSinceIdle"
  [=[  if(vcounter() == ppu.vdisp()) {
    if(auto device = controllerPort2.device) device->latch();  //light guns
]=]
  [=[  if(vcounter() == ppu.vdisp()) {
    //smbg: no slowdown. A game that reached its wait loop recently but isn't in it now
    //would lag this frame: hold (step()) for at most two frames' worth.
    if(smbgWatchWait && ++smbgSinceIdle <= 2 && !smbgIdle) {
      if(smbgHoldOn) smbgHold = true, smbgHoldLeft = 2 * 262 * 1364;
      else smbgLagFrames++;
    }
    if(auto device = controllerPort2.device) device->latch();  //light guns
]=])

smbg_patch_bsnes(${_b}/sfc/cpu/serialization.cpp "smbgHold"
  [=[  s.array(wram);
]=]
  [=[  s.array(wram);
  s.boolean(smbgIdle); s.boolean(smbgHold); s.integer(smbgHoldLeft); s.integer(smbgSinceIdle);  //smbg
]=])

# ... and the cartridge's battery RAM (RETRO_MEMORY_SAVE_RAM, id 0): recordings store the save they
# started from, and replays put it back (M6).
smbg_patch_bsnes(${_b}/sfc/cpu/cpu.cpp "smbgSaveRam"
  [=[  if(id == 0x100) { *size = sizeof(dsp.apuram); return dsp.apuram; }  //smbg: APU RAM (SPC700 + DSP)
]=]
  [=[  if(id == 0x100) { *size = sizeof(dsp.apuram); return dsp.apuram; }  //smbg: APU RAM (SPC700 + DSP)
  if(id == 0) { *size = cartridge.ram.size(); return cartridge.ram.data(); }  //smbgSaveRam: RETRO_MEMORY_SAVE_RAM
]=])
