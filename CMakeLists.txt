cmake_minimum_required(VERSION 3.25)
project(SuperMarioOrigins VERSION 0.0.1 LANGUAGES C CXX)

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
function(smo_target_defaults tgt)
  target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wno-unused-parameter)
  if(MINGW)
    target_link_options(${tgt} PRIVATE -static)
  endif()
endfunction()

# ---------------------------------------------------------------------------
# Embedded assets: fonts only, never ROM data
# ---------------------------------------------------------------------------
set(SMO_EMBED_OUT ${CMAKE_BINARY_DIR}/embedded)
set(SMO_EMBEDDED_SOURCES "")
function(smo_embed file symbol)
  set(out ${SMO_EMBED_OUT}/${symbol}.c)
  add_custom_command(
    OUTPUT  ${out}
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_SOURCE_DIR}/${file} -DOUT=${out} -DSYMBOL=${symbol}
            -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/${file} ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    COMMENT "Embedding ${file}")
  set(SMO_EMBEDDED_SOURCES ${SMO_EMBEDDED_SOURCES} ${out} PARENT_SCOPE)
endfunction()

# UI text (SIL OFL)
smo_embed(assets/fonts/PressStart2P-Regular.ttf smo_font_press_start_2p)
# Logo / titles (private use only; see PLAN.md)
smo_embed(assets/fonts/SuperMario256.ttf smo_font_super_mario_256)
# Nintendo-logo style font, embedded but not used yet
smo_embed(assets/fonts/Pretendo.ttf smo_font_pretendo)

# ---------------------------------------------------------------------------
# smo_rom: ROM import & verification (no SDL dependency)
# ---------------------------------------------------------------------------
add_library(smo_rom STATIC
  host/rom/sha1.cpp
  host/rom/rom_db.cpp
  host/rom/importer.cpp)
target_include_directories(smo_rom PUBLIC host)
target_link_libraries(smo_rom PRIVATE miniz)
smo_target_defaults(smo_rom)

# ---------------------------------------------------------------------------
# smo_nes: NES / Famicom Disk System emulator core (Classic Mode, and the
# reference the recompiler is checked against)
# ---------------------------------------------------------------------------
add_library(smo_nes STATIC
  nes/cpu.cpp
  nes/ppu.cpp
  nes/apu.cpp
  nes/mappers.cpp
  nes/fds.cpp
  nes/nes.cpp)
target_include_directories(smo_nes PUBLIC ${CMAKE_SOURCE_DIR})
smo_target_defaults(smo_nes)
target_compile_options(smo_nes PRIVATE -O2)

# smo_classic: glue between verified ROMs and the emulator cores
add_library(smo_classic STATIC host/classic/nes_carts.cpp)
target_include_directories(smo_classic PUBLIC host)
target_link_libraries(smo_classic PUBLIC smo_rom smo_nes)
smo_target_defaults(smo_classic)

# ---------------------------------------------------------------------------
# Main application
# ---------------------------------------------------------------------------
add_executable(SuperMarioOrigins WIN32
  host/main.cpp
  host/app/app.cpp
  host/app/audio.cpp
  host/app/input.cpp
  host/app/text.cpp
  host/app/view.cpp
  host/app/logo.cpp
  host/app/classic_session.cpp
  ${SMO_EMBEDDED_SOURCES})
target_include_directories(SuperMarioOrigins PRIVATE host ${stb_SOURCE_DIR})
target_link_libraries(SuperMarioOrigins PRIVATE smo_classic SDL3::SDL3-static)
smo_target_defaults(SuperMarioOrigins)

# ---------------------------------------------------------------------------
# smo-tool: console companion (ROM check now; recompiler/verifier helpers later)
# ---------------------------------------------------------------------------
add_executable(smo-tool tools/smo-tool/main.cpp)
target_link_libraries(smo-tool PRIVATE smo_classic miniz)
smo_target_defaults(smo-tool)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
enable_testing()
add_executable(smo-tests tests/test_rom.cpp)
target_link_libraries(smo-tests PRIVATE smo_rom smo_nes)
smo_target_defaults(smo-tests)
add_test(NAME rom_unit COMMAND smo-tests)

# Accuracy test ROMs (downloaded into build/_deps/nes-test-roms; skipped if absent)
set(SMO_TEST_ROMS ${CMAKE_BINARY_DIR}/_deps/nes-test-roms)
if(EXISTS ${SMO_TEST_ROMS})
  include(${CMAKE_SOURCE_DIR}/tests/nes_test_roms.cmake)
endif()
