cmake_minimum_required(VERSION 3.25)
project(SuperMarioBeginnings VERSION 0.0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

# ---------------------------------------------------------------------------
# Third-party dependencies (fetched at configure time, pinned)
# ---------------------------------------------------------------------------
include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# SDL3, built statically so the release is a single .exe
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
  GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
  GIT_TAG        release-3.4.20
  GIT_SHALLOW    TRUE)

# miniz: reading the user's .zip ROM archives
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_FUZZERS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(INSTALL_PROJECT OFF CACHE BOOL "" FORCE)
FetchContent_Declare(miniz
  GIT_REPOSITORY https://github.com/richgel999/miniz.git
  GIT_TAG        3.1.2
  GIT_SHALLOW    TRUE)

# stb: stb_truetype for rasterizing the UI font
FetchContent_Declare(stb
  GIT_REPOSITORY https://github.com/nothings/stb.git
  GIT_TAG        6b5799bae8a1fe3792691ef4b72ae26434c3e799)

FetchContent_MakeAvailable(SDL3 miniz stb)  # stb has no CMakeLists; this just downloads it

# ---------------------------------------------------------------------------
# Common warnings / static runtime
# ---------------------------------------------------------------------------
function(smbg_target_defaults tgt)
  target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wno-unused-parameter)
  if(MINGW)
    target_link_options(${tgt} PRIVATE -static)
  endif()
endfunction()

# ---------------------------------------------------------------------------
# Embedded assets: fonts only, never ROM data
# ---------------------------------------------------------------------------
set(SMBG_EMBED_OUT ${CMAKE_BINARY_DIR}/embedded)
set(SMBG_EMBEDDED_SOURCES "")
function(smbg_embed file symbol)
  set(out ${SMBG_EMBED_OUT}/${symbol}.c)
  add_custom_command(
    OUTPUT  ${out}
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_SOURCE_DIR}/${file} -DOUT=${out} -DSYMBOL=${symbol}
            -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/${file} ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    COMMENT "Embedding ${file}")
  set(SMBG_EMBEDDED_SOURCES ${SMBG_EMBEDDED_SOURCES} ${out} PARENT_SCOPE)
endfunction()

# UI text (SIL OFL)
smbg_embed(assets/fonts/PressStart2P-Regular.ttf smbg_font_press_start_2p)
# The logo and splash fonts (Super Mario 256, Pretendo) aren't in the repo: the app loads them
# from assets/fonts/ if they're there, and uses Press Start 2P otherwise.

# ---------------------------------------------------------------------------
# smbg_rom: ROM import & verification (no SDL dependency)
# ---------------------------------------------------------------------------
add_library(smbg_rom STATIC
  host/rom/sha1.cpp
  host/rom/rom_db.cpp
  host/rom/importer.cpp)
target_include_directories(smbg_rom PUBLIC host)
target_link_libraries(smbg_rom PRIVATE miniz)
smbg_target_defaults(smbg_rom)

# ---------------------------------------------------------------------------
# smbg_nes: NES / Famicom Disk System emulator core (Classic Mode, and the
# reference the recompiler is checked against)
# ---------------------------------------------------------------------------
# smbg_common: pieces shared by the NES and Super NES renderers
add_library(smbg_common STATIC common/sprite_pairing.cpp)
target_include_directories(smbg_common PUBLIC ${CMAKE_SOURCE_DIR})
smbg_target_defaults(smbg_common)
target_compile_options(smbg_common PRIVATE -O2)

add_library(smbg_nes STATIC
  nes/cpu.cpp
  nes/ppu.cpp
  nes/compositor.cpp
  nes/apu.cpp
  nes/mappers.cpp
  nes/fds.cpp
  nes/nes.cpp)
target_include_directories(smbg_nes PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(smbg_nes PUBLIC smbg_common)
smbg_target_defaults(smbg_nes)
target_compile_options(smbg_nes PRIVATE -O2)

# smbg_snes: the Super NES frame compositor (rebuilds captured PPU frames; M6)
add_library(smbg_snes STATIC snes/compositor.cpp)
target_include_directories(smbg_snes PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(smbg_snes PUBLIC smbg_common)
smbg_target_defaults(smbg_snes)
target_compile_options(smbg_snes PRIVATE -O2)

# PDFium (manual viewer)
include(${CMAKE_SOURCE_DIR}/cmake/pdfium.cmake)

# bsnes (Super Mario World)
include(${CMAKE_SOURCE_DIR}/cmake/bsnes.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/mgba.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/snes_spc.cmake)

# Jukebox track lists (games/<game>/tracks.cfg), embedded in smbg_classic so the app and
# the tools share them.
set(SMBG_TRACK_SOURCES "")
foreach(g smb1 smb2j smb2u smb3 smw themes)
  set(_out ${SMBG_EMBED_OUT}/smbg_tracks_${g}.c)
  add_custom_command(
    OUTPUT  ${_out}
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_SOURCE_DIR}/games/${g}/tracks.cfg -DOUT=${_out} -DSYMBOL=smbg_tracks_${g}
            -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/games/${g}/tracks.cfg ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    COMMENT "Embedding games/${g}/tracks.cfg")
  list(APPEND SMBG_TRACK_SOURCES ${_out})
endforeach()

# Independent music and sound effects (M6): each game's sound layout (games/<game>/sound.cfg).
foreach(g smb1 smb2j smb2u smb3 smw)
  set(_out ${SMBG_EMBED_OUT}/smbg_sound_${g}.c)
  add_custom_command(
    OUTPUT  ${_out}
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_SOURCE_DIR}/games/${g}/sound.cfg -DOUT=${_out} -DSYMBOL=smbg_sound_${g}
            -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/games/${g}/sound.cfg ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    COMMENT "Embedding games/${g}/sound.cfg")
  list(APPEND SMBG_TRACK_SOURCES ${_out})
endforeach()

# No slowdown (M6): where each game waits for the next frame (games/<game>/lag.cfg).
foreach(g smb1 smb2j smb2u smb3 smw)
  set(_out ${SMBG_EMBED_OUT}/smbg_lag_${g}.c)
  add_custom_command(
    OUTPUT  ${_out}
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_SOURCE_DIR}/games/${g}/lag.cfg -DOUT=${_out} -DSYMBOL=smbg_lag_${g}
            -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/games/${g}/lag.cfg ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    COMMENT "Embedding games/${g}/lag.cfg")
  list(APPEND SMBG_TRACK_SOURCES ${_out})
endforeach()

# smbg_classic: glue between verified ROMs and the emulator cores
add_library(smbg_classic STATIC
  host/classic/jukebox.cpp
  host/classic/music_player.cpp
  host/classic/stb_vorbis_impl.c
  ${SMBG_TRACK_SOURCES}
  host/classic/nes_carts.cpp
  host/classic/no_slowdown.cpp
  host/classic/lives.cpp
  host/classic/abilities.cpp
  host/classic/abilities_smb2.cpp
  host/classic/fixes.cpp
  host/classic/abilities_smb3.cpp
  host/classic/abilities_smw.cpp
  host/classic/widescreen.cpp
  host/classic/widescreen_smw.cpp
  host/classic/nes_core.cpp
  host/classic/sound_split.cpp
  host/classic/snes_sound_split.cpp
  host/classic/snes_core.cpp
  host/classic/movie.cpp
  host/classic/vault.cpp
  host/classic/gb_core.cpp
  host/classic/gba_core.cpp)
target_include_directories(smbg_classic PUBLIC host)
target_include_directories(smbg_classic PRIVATE ${stb_SOURCE_DIR})  # stb_vorbis (Jukebox)
target_link_libraries(smbg_classic PRIVATE miniz)
target_link_libraries(smbg_classic PUBLIC smbg_rom smbg_nes smbg_snes smbg_snes_spc smbg_bsnes smbg_mgba smbg_recomp_smw smbg_rt_nes smbg_recomp_smb1 smbg_recomp_smb2u smbg_recomp_smb3 smbg_recomp_smb2j)
smbg_target_defaults(smbg_classic)

# ---------------------------------------------------------------------------
# Static recompilation (M3+): the recompiler, its runtime, and the generated games
# ---------------------------------------------------------------------------
add_executable(recomp6502 tools/recomp6502/main.cpp)
target_link_libraries(recomp6502 PRIVATE smbg_rom)
target_include_directories(recomp6502 PRIVATE ${CMAKE_SOURCE_DIR})
smbg_target_defaults(recomp6502)

add_library(smbg_rt_nes STATIC runtime/nes/runner.cpp)
target_include_directories(smbg_rt_nes PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(smbg_rt_nes PUBLIC smbg_nes PRIVATE smbg_bsnes)  # libco (coroutines), built with bsnes
target_include_directories(smbg_rt_nes PRIVATE ${bsnes_core_SOURCE_DIR}/libco)
smbg_target_defaults(smbg_rt_nes)

# Generated from the user's own ROM at build time (into build/, never committed).
# Without the ROM the recompiler writes a stub and the game falls back to the interpreter.
function(smbg_recompile game)
  set(gen ${CMAKE_BINARY_DIR}/generated/${game}_recomp.cpp)
  add_custom_command(
    OUTPUT  ${gen}
    COMMAND recomp6502 --game ${game}
            --config ${CMAKE_SOURCE_DIR}/games/${game}/recomp.cfg
            --config ${CMAKE_SOURCE_DIR}/games/${game}/entries.cfg
            --out ${gen}
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    DEPENDS recomp6502 ${CMAKE_SOURCE_DIR}/games/${game}/recomp.cfg ${CMAKE_SOURCE_DIR}/games/${game}/entries.cfg
    COMMENT "Recompiling ${game} from your ROM")
  add_library(smbg_recomp_${game} STATIC ${gen})
  target_link_libraries(smbg_recomp_${game} PUBLIC smbg_rt_nes)
  target_compile_options(smbg_recomp_${game} PRIVATE -O2 -Wno-unused-label)
endfunction()
smbg_recompile(smb1)
smbg_recompile(smb2u)
smbg_recompile(smb3)
smbg_recompile(smb2j)

# Super Mario World (M5): 65816 recompiler and its runtime. The runtime and the generated
# code use bsnes's internal headers (bsnes is the hardware the recompiled code runs on),
# so they build at bsnes's language level.
add_executable(recomp65816 tools/recomp65816/main.cpp)
target_link_libraries(recomp65816 PRIVATE smbg_rom)
target_include_directories(recomp65816 PRIVATE ${CMAKE_SOURCE_DIR})
smbg_target_defaults(recomp65816)

add_library(smbg_rt_snes STATIC runtime/snes/rt65816.cpp runtime/snes/ppu_capture.cpp runtime/snes/apu_ports.cpp)
target_include_directories(smbg_rt_snes PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(smbg_rt_snes PUBLIC smbg_bsnes_internal)
set_target_properties(smbg_rt_snes PROPERTIES CXX_STANDARD 17)
target_compile_options(smbg_rt_snes PRIVATE -O2)

set(SMBG_SMW_CHUNKS 8)
set(_smw_gen_dir ${CMAKE_BINARY_DIR}/generated/smw)
set(_smw_gen ${_smw_gen_dir}/smw_module.cpp)
math(EXPR _last "${SMBG_SMW_CHUNKS} - 1")
foreach(i RANGE ${_last})
  list(APPEND _smw_gen ${_smw_gen_dir}/smw_${i}.cpp)
endforeach()
add_custom_command(
  OUTPUT  ${_smw_gen} ${_smw_gen_dir}/smw_fns.hpp
  COMMAND recomp65816
          --config ${CMAKE_SOURCE_DIR}/games/smw/recomp.cfg
          --config ${CMAKE_SOURCE_DIR}/games/smw/entries.cfg
          --out-dir ${_smw_gen_dir} --chunks ${SMBG_SMW_CHUNKS}
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  DEPENDS recomp65816 ${CMAKE_SOURCE_DIR}/games/smw/recomp.cfg ${CMAKE_SOURCE_DIR}/games/smw/entries.cfg
  COMMENT "Recompiling Super Mario World from your ROM")
add_library(smbg_recomp_smw STATIC ${_smw_gen})
target_include_directories(smbg_recomp_smw PRIVATE ${_smw_gen_dir})
target_link_libraries(smbg_recomp_smw PUBLIC smbg_rt_snes)
set_target_properties(smbg_recomp_smw PROPERTIES CXX_STANDARD 17)
target_compile_options(smbg_recomp_smw PRIVATE -O1 -Wno-unused-label)

# ---------------------------------------------------------------------------
# Main application
# ---------------------------------------------------------------------------
add_executable(SuperMarioBeginnings WIN32
  host/main.cpp
  host/app/app.cpp
  host/app/audio.cpp
  host/app/input.cpp
  host/app/settings.cpp
  host/app/text.cpp
  host/app/view.cpp
  host/app/logo.cpp
  host/app/classic_session.cpp
  host/app/manual_viewer.cpp
  host/app/enhanced_nes.cpp
  host/app/enhanced_snes.cpp
  ${SMBG_EMBEDDED_SOURCES})
target_include_directories(SuperMarioBeginnings PRIVATE host ${stb_SOURCE_DIR})
target_link_libraries(SuperMarioBeginnings PRIVATE smbg_classic SDL3::SDL3-static)
add_custom_command(TARGET SuperMarioBeginnings POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SMBG_PDFIUM_DLL} $<TARGET_FILE_DIR:SuperMarioBeginnings>
  COMMENT "Copying pdfium.dll next to the exe")
smbg_target_defaults(SuperMarioBeginnings)

# ---------------------------------------------------------------------------
# smbg-tool: console companion (ROM check now; recompiler/verifier helpers later)
# ---------------------------------------------------------------------------
# smbg-gputest: the enhanced SMW renderer's GPU compositor against the reference (needs Direct3D 11)
add_executable(smbg-gputest tools/gputest/main.cpp host/app/enhanced_snes.cpp host/app/enhanced_nes.cpp)
target_include_directories(smbg-gputest PRIVATE host)
target_link_libraries(smbg-gputest PRIVATE smbg_classic SDL3::SDL3-static)
smbg_target_defaults(smbg-gputest)

add_executable(smbg-tool tools/smbg-tool/main.cpp tools/smbg-tool/memory.cpp tools/smbg-tool/widescreen.cpp tools/smbg-tool/moves.cpp tools/smbg-tool/moves_smw.cpp tools/smbg-tool/smb2_routes.cpp tools/smbg-tool/smw_wide_diff.cpp tools/smbg-tool/smw_yoshi_msg.cpp tools/smbg-tool/smw_trace.cpp)
target_link_libraries(smbg-tool PRIVATE smbg_classic miniz)
smbg_target_defaults(smbg-tool)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
enable_testing()
add_executable(smbg-tests tests/test_rom.cpp)
target_link_libraries(smbg-tests PRIVATE smbg_rom smbg_nes)
smbg_target_defaults(smbg-tests)
add_test(NAME rom_unit COMMAND smbg-tests)

# Accuracy test ROMs (downloaded into build/_deps/nes-test-roms; skipped if absent)
set(SMBG_TEST_ROMS ${CMAKE_BINARY_DIR}/_deps/nes-test-roms)
if(EXISTS ${SMBG_TEST_ROMS})
  include(${CMAKE_SOURCE_DIR}/tests/nes_test_roms.cmake)
endif()
include(${CMAKE_SOURCE_DIR}/tests/recomp_tests.cmake)
