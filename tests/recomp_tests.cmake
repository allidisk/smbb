# Recompilation lockstep tests: the recompiled game and the interpreter run side by side
# on recorded input and must match exactly (cycles, registers, RAM, picture) every frame.
# Skipped (exit 77) when the build had no ROM to recompile. The movies are synthetic
# button presses (no game data).
foreach(movie smb1_bot_run smb1_resets)
  add_test(NAME recomp_${movie} COMMAND smbg-tool verify smb1 --movie ${CMAKE_SOURCE_DIR}/tests/movies/${movie}.smbgmov --quiet)
  set_tests_properties(recomp_${movie} PROPERTIES LABELS recomp SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME recomp_smb1_attract COMMAND smbg-tool verify smb1 --frames 3600 --quiet)
set_tests_properties(recomp_smb1_attract PROPERTIES LABELS recomp SKIP_RETURN_CODE 77)

# Save states: save -> play -> load -> replay must reproduce the pictures exactly, for
# every Classic game.
foreach(game smb1 smb2j smb2u smb3 smw)
  add_test(NAME savestate_${game} COMMAND smbg-tool state-test ${game})
  set_tests_properties(savestate_${game} PROPERTIES LABELS savestate)
endforeach()
