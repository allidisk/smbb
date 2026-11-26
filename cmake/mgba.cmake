# mGBA (MPL-2.0) - Game Boy Advance emulation for Wario Land 4 in the Vault.
# Built from the 0.10.5 release as a library only: no frontends, no optional dependencies,
# and no GB core of its own (SameBoy, bundled with bsnes, already runs Game Boy games).
set(BUILD_STATIC ON CACHE BOOL "" FORCE)
set(BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(LIBMGBA_ONLY ON CACHE BOOL "" FORCE)
set(M_CORE_GB OFF CACHE BOOL "" FORCE)
set(M_CORE_GBA ON CACHE BOOL "" FORCE)
foreach(_opt BUILD_QT BUILD_SDL BUILD_GL BUILD_GLES2 BUILD_GLES3 BUILD_LIBRETRO BUILD_PERF BUILD_TEST
             BUILD_SUITE BUILD_CINEMA BUILD_EXAMPLE BUILD_PYTHON BUILD_HEADLESS BUILD_UPDATER
             USE_DEBUGGERS USE_GDB_STUB USE_EDITLINE USE_FFMPEG USE_ZLIB USE_MINIZIP USE_PNG USE_LIBZIP
             USE_SQLITE3 USE_ELF USE_LZMA USE_EPOXY USE_DISCORD_RPC USE_JSON_C USE_LUA ENABLE_SCRIPTING
             ENABLE_GL ENABLE_GLES2 ENABLE_GLES3 DISTBUILD SKIP_GIT)
  set(${_opt} OFF CACHE BOOL "" FORCE)
endforeach()
set(SKIP_GIT ON CACHE BOOL "" FORCE)

FetchContent_Declare(mgba
  GIT_REPOSITORY https://github.com/mgba-emu/mgba.git
  GIT_TAG        26b7884bc25a5933960f3cdcd98bac1ae14d42e2  # 0.10.5
  GIT_SHALLOW    FALSE)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)  # mGBA 0.10 predates CMake 4
FetchContent_MakeAvailable(mgba)
unset(CMAKE_POLICY_VERSION_MINIMUM)

# mGBA's static target is "mgba" (shared is off); expose its public headers with it.
add_library(smbg_mgba INTERFACE)
target_link_libraries(smbg_mgba INTERFACE mgba)
target_include_directories(smbg_mgba INTERFACE ${mgba_SOURCE_DIR}/include ${mgba_BINARY_DIR}/include)
