# blargg's Super NES sound chip emulator (SPC700 CPU + S-DSP; Shay Green, LGPL 2.1), from
# game-music-emu 0.6.4 (libgme). Used for Super Mario World's independent music and sound
# effects (M6): bsnes runs the game's own sound chip and can only exist once per process, so the
# music and effects "voices" are two extra instances of this one. Only its SNES sound files are
# built.
FetchContent_Declare(libgme
  GIT_REPOSITORY https://github.com/libgme/game-music-emu.git
  GIT_TAG        0.6.4)
FetchContent_Populate(libgme)  # sources only (its own CMake build isn't used)

set(_g ${libgme_SOURCE_DIR}/gme)
add_library(smbg_snes_spc STATIC
  ${_g}/Snes_Spc.cpp ${_g}/Spc_Cpu.cpp ${_g}/Spc_Dsp.cpp ${_g}/Spc_Filter.cpp)
target_include_directories(smbg_snes_spc PUBLIC ${_g})
target_compile_definitions(smbg_snes_spc PUBLIC BLARGG_LITTLE_ENDIAN=1)
target_compile_options(smbg_snes_spc PRIVATE -O2 -Wno-everything)
set_target_properties(smbg_snes_spc PROPERTIES CXX_STANDARD 11)
