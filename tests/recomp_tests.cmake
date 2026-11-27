# Recompilation lockstep tests: each recompiled game and the interpreter run side by side
# on recorded input and must match exactly (cycles, registers, RAM, picture) every frame,
# with no unknown code falling back to the interpreter. Skipped (exit 77) when the build
# had no ROM to recompile. The movies are synthetic button presses (no game data).

# Super Mario Bros.
foreach(movie smb1_bot_run smb1_resets)
  add_test(NAME recomp_${movie} COMMAND smbg-tool verify smb1 --movie ${CMAKE_SOURCE_DIR}/tests/movies/${movie}.smbgmov --quiet)
  set_tests_properties(recomp_${movie} PROPERTIES LABELS recomp SKIP_RETURN_CODE 77)
endforeach()

# Attract mode (no input) for every recompiled game, then a bot run through gameplay.
foreach(game smb1 smb2u smb3 smb2j)
  add_test(NAME recomp_${game}_attract COMMAND smbg-tool verify ${game} --frames 3600 --quiet)
  set_tests_properties(recomp_${game}_attract PROPERTIES LABELS recomp SKIP_RETURN_CODE 77)
endforeach()
foreach(game smb2u smb3 smb2j)
  add_test(NAME recomp_${game}_bot_run COMMAND smbg-tool verify ${game} --movie ${CMAKE_SOURCE_DIR}/tests/movies/${game}_bot_run.smbgmov --quiet)
  set_tests_properties(recomp_${game}_bot_run PROPERTIES LABELS recomp SKIP_RETURN_CODE 77)
endforeach()

# Save states: save -> play -> load -> replay must reproduce the pictures exactly, for
# every Classic game.
foreach(game smb1 smb2j smb2u smb3 smw)
  add_test(NAME savestate_${game} COMMAND smbg-tool state-test ${game})
  set_tests_properties(savestate_${game} PROPERTIES LABELS savestate)
endforeach()

# Super Mario World (M5): the recompiled code on bsnes's hardware against bsnes's own CPU,
# every frame (picture, audio, work RAM, video RAM), with nothing left to the interpreter.
add_test(NAME recomp_smw_attract COMMAND smbg-tool verify-smw --frames 6000 --strict)
set_tests_properties(recomp_smw_attract PROPERTIES LABELS recomp SKIP_RETURN_CODE 77)
foreach(movie smw_yi1_bot_run smw_yi2_bot_run)
  add_test(NAME recomp_${movie} COMMAND smbg-tool verify-smw --movie ${CMAKE_SOURCE_DIR}/tests/movies/${movie}.smbgmov --strict)
  set_tests_properties(recomp_${movie} PROPERTIES LABELS recomp SKIP_RETURN_CODE 77)
endforeach()

# Jukebox (MJ): every track of every list plays through its game's own sound code (the
# first 10 seconds of each must have sound). Skipped without the ROM.
foreach(game smb1 smb2u smb3 smw themes)
  add_test(NAME jukebox_${game} COMMAND smbg-tool jukebox ${game} --check WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(jukebox_${game} PROPERTIES LABELS jukebox SKIP_RETURN_CODE 77)
endforeach()

# Save states in the recompiled NES games (M6): the parked native call stack is part of the
# state; save -> play -> load -> replay must reproduce the pictures exactly.
foreach(game smb1 smb2j smb2u smb3)
  add_test(NAME savestate_${game}_recompiled COMMAND smbg-tool state-test ${game} --recompiled)
  set_tests_properties(savestate_${game}_recompiled PROPERTIES LABELS savestate SKIP_RETURN_CODE 77)
endforeach()

# Enhanced renderer (M6): the reference compositor rebuilds every captured frame exactly as
# the PPU drew it, in each NES game's bot run.
foreach(game smb1 smb2j smb2u smb3)
  add_test(NAME compose_${game} COMMAND smbg-tool compose-test ${game} --movie ${CMAKE_SOURCE_DIR}/tests/movies/${game}_bot_run.smbgmov --pair-check)
  set_tests_properties(compose_${game} PROPERTIES LABELS enhanced SKIP_RETURN_CODE 77)
endforeach()

# Run-ahead (M6): each frame run ahead in the recompiled game must match the real frame that
# follows whenever the input doesn't change (the temp state restores everything).
foreach(game smb1 smb2j smb2u smb3)
  add_test(NAME runahead_${game} COMMAND smbg-tool runahead-test ${game} --recompiled --movie ${CMAKE_SOURCE_DIR}/tests/movies/${game}_bot_run.smbgmov)
  set_tests_properties(runahead_${game} PROPERTIES LABELS enhanced SKIP_RETURN_CODE 77)
endforeach()
