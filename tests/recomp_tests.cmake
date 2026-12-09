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

# Save states in the recompiled games (M6): the native call stack is part of the state (NES:
# the parked runner stack; SMW: bsnes's coroutine stacks); save -> play -> load -> replay must
# reproduce the pictures exactly.
foreach(game smb1 smb2j smb2u smb3 smw)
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

# Enhanced SMW renderer (M6): the Super NES reference compositor rebuilds every captured frame
# exactly as bsnes's accurate PPU drew it (attract mode and both bot runs, recompiled game).
add_test(NAME snes_compose_attract COMMAND smbg-tool snes-compose-test --frames 6000 --recompiled)
set_tests_properties(snes_compose_attract PROPERTIES LABELS enhanced SKIP_RETURN_CODE 77)
foreach(movie smw_yi1_bot_run smw_yi2_bot_run)
  add_test(NAME snes_compose_${movie} COMMAND smbg-tool snes-compose-test --movie ${CMAKE_SOURCE_DIR}/tests/movies/${movie}.smbgmov --recompiled)
  set_tests_properties(snes_compose_${movie} PROPERTIES LABELS enhanced SKIP_RETURN_CODE 77)
endforeach()
# ... and the GPU compositor (the enhanced renderer's shader, at alpha 1) against the reference.
# Needs Direct3D 11 (skipped without it, or without the ROM).
foreach(movie smw_yi1_bot_run smw_yi2_bot_run)
  add_test(NAME snes_gpu_${movie} COMMAND smbg-gputest --movie ${CMAKE_SOURCE_DIR}/tests/movies/${movie}.smbgmov --frames 0)
  set_tests_properties(snes_gpu_${movie} PROPERTIES LABELS enhanced SKIP_RETURN_CODE 77)
endforeach()
# Mode 7 smoothing (M6): no recording reaches a mode 7 scene yet, so synthetically, a frame turned
# by 20 then 24 degrees: the in-between picture lands on the halfway angle (rounding aside).
add_test(NAME snes_gpu_mode7_blend COMMAND smbg-gputest --m7 --frames 300)
set_tests_properties(snes_gpu_mode7_blend PROPERTIES LABELS enhanced SKIP_RETURN_CODE 77)
# ... and turning the PPU's own drawing off (the enhanced renderer draws instead) must not change
# the game: work RAM and the rebuilt picture match frame for frame.
add_test(NAME snes_nodraw_smw_yi1_bot_run COMMAND smbg-tool snes-nodraw-test --movie ${CMAKE_SOURCE_DIR}/tests/movies/smw_yi1_bot_run.smbgmov)
set_tests_properties(snes_nodraw_smw_yi1_bot_run PROPERTIES LABELS enhanced SKIP_RETURN_CODE 77)

# Run-ahead must not change the sound (M6): the real frames' audio with run-ahead matches a
# plain run sample for sample (SMW: the frame run ahead must not touch bsnes's resampler).
foreach(game smb1 smb2j smb2u smb3)
  add_test(NAME runahead_audio_${game} COMMAND smbg-tool runahead-audio-test ${game} --recompiled --movie ${CMAKE_SOURCE_DIR}/tests/movies/${game}_bot_run.smbgmov)
  set_tests_properties(runahead_audio_${game} PROPERTIES LABELS enhanced SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME runahead_audio_smw COMMAND smbg-tool runahead-audio-test smw --recompiled --movie ${CMAKE_SOURCE_DIR}/tests/movies/smw_yi1_bot_run.smbgmov)
set_tests_properties(runahead_audio_smw PROPERTIES LABELS enhanced SKIP_RETURN_CODE 77)

# Independent music and sound effects (M6, classic/sound_split.hpp): with the sound split into
# music and effects voices, the game is unchanged (RAM, every frame), the sound keeps its pace
# and loudness, run-ahead doesn't touch it, and save states bring it back exactly.
foreach(game smb1 smb2j smb2u smb3)
  add_test(NAME split_sound_${game} COMMAND smbg-tool split-sound-test ${game} --movie ${CMAKE_SOURCE_DIR}/tests/movies/${game}_bot_run.smbgmov)
  add_test(NAME runahead_audio_split_${game} COMMAND smbg-tool runahead-audio-test ${game} --recompiled --split --movie ${CMAKE_SOURCE_DIR}/tests/movies/${game}_bot_run.smbgmov)
  add_test(NAME savestate_split_${game} COMMAND smbg-tool state-test ${game} --recompiled --split)
  # F7 pressed mid-game (on the title screen's music): the voices have followed the game from
  # power-on, so nothing that was playing gets stuck in the effects voice.
  add_test(NAME split_sound_late_${game} COMMAND smbg-tool split-sound-test ${game} --split-at 300 --movie ${CMAKE_SOURCE_DIR}/tests/movies/${game}_bot_run.smbgmov)
  set_tests_properties(split_sound_${game} split_sound_late_${game} runahead_audio_split_${game} savestate_split_${game} PROPERTIES LABELS sound SKIP_RETURN_CODE 77)
endforeach()
# No slowdown (M6, classic/no_slowdown.hpp): with it on gameplay never lags, and the sound
# keeps its pace. The recording with the most gameplay lag is the user's SMB2 one (crowds of
# Shyguys: 98 frames). --max-lag: the frames that still lag are all loading screens and room
# transitions (screenshots checked with SMBG_LAG_FRAMES / SMBG_LAG_PNG), where the game works
# for longer than the two frames a hold may last; the screen is changing anyway.
set(_lag_smb1 0)
set(_lag_smb2j 0)
set(_lag_smb2u 2)
set(_lag_smb3 6)
foreach(game smb1 smb2j smb2u smb3)
  add_test(NAME no_slowdown_${game} COMMAND smbg-tool lag-test ${game} --max-lag ${_lag_${game}} --movie ${CMAKE_SOURCE_DIR}/tests/movies/${game}_bot_run.smbgmov)
  set_tests_properties(no_slowdown_${game} PROPERTIES LABELS lag SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME no_slowdown_smb2u_crowds COMMAND smbg-tool lag-test smb2u --max-lag 4 --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb2u_crowds.smbgmov)
add_test(NAME no_slowdown_smw_yi1 COMMAND smbg-tool lag-test smw --max-lag 38 --movie ${CMAKE_SOURCE_DIR}/tests/movies/smw_yi1_bot_run.smbgmov)
add_test(NAME no_slowdown_smw_yi2 COMMAND smbg-tool lag-test smw --max-lag 30 --movie ${CMAKE_SOURCE_DIR}/tests/movies/smw_yi2_bot_run.smbgmov)
set_tests_properties(no_slowdown_smb2u_crowds no_slowdown_smw_yi1 no_slowdown_smw_yi2 PROPERTIES LABELS lag SKIP_RETURN_CODE 77)

# Infinite lives (M6, classic/lives.hpp): with them, no life is ever lost (the deaths in the
# recordings), and 1-Ups pay out as the approved table says. SMB1 and SMW also start with 99
# coins mid-run, so the next coin is the 100th (no life, no 1-up sound). The user's SMB2 and SMB3
# recordings meet a 1-up mushroom (a heart) and a 1-up brick (a 10-coin brick).
foreach(game smb1 smb2j smb2u smb3)
  add_test(NAME lives_${game} COMMAND smbg-tool lives-test ${game} --movie ${CMAKE_SOURCE_DIR}/tests/movies/${game}_bot_run.smbgmov)
  set_tests_properties(lives_${game} PROPERTIES LABELS lives SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME lives_smb1_coins COMMAND smbg-tool lives-test smb1 --poke 75e=63@600 --expect BC1B --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb1_bot_run.smbgmov)
add_test(NAME lives_smb2u_mushroom COMMAND smbg-tool lives-test smb2u --expect 904C --expect 9056 --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb2u_crowds.smbgmov)
add_test(NAME lives_smb3_block COMMAND smbg-tool lives-test smb3 --expect B716 --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb3_blocks_pipes.smbgmov)
add_test(NAME lives_smw COMMAND smbg-tool lives-test smw --poke dbf=63@3900 --expect 8F2F --movie ${CMAKE_SOURCE_DIR}/tests/movies/smw_yi2_bot_run.smbgmov)
add_test(NAME lives_smb1_block COMMAND smbg-tool lives-test smb1 --expect BCEE --expect BD0F --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb1_hidden_1up.smbgmov)
add_test(NAME lives_smb2j_block COMMAND smbg-tool lives-test smb2j --expect 88AF --expect 88D0 --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb2j_1up_block.smbgmov)
add_test(NAME lives_smb2u_bonus_chance COMMAND smbg-tool lives-test smb2u --expect EA76 --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb2u_bonus_chance.smbgmov)
add_test(NAME lives_smw_yoshi_egg COMMAND smbg-tool lives-test smw --noslow --expect 89FE --movie ${CMAKE_SOURCE_DIR}/tests/movies/smw_yoshi_egg.smbgmov)
set_tests_properties(lives_smw_yoshi_egg lives_smb2u_bonus_chance lives_smb1_coins lives_smb2u_mushroom lives_smb3_block lives_smw lives_smb1_block lives_smb2j_block PROPERTIES LABELS lives SKIP_RETURN_CODE 77)

# Recordings keep the save they started from (M6), and older recordings still load.
add_test(NAME movie_format COMMAND smbg-tool movie-test ${CMAKE_SOURCE_DIR}/tests/movies/smb1_bot_run.smbgmov)

# SMB3's pipe into 1-1's bonus room runs code the recompiler doesn't cover (the interpreter):
# its calls to the sound routine have to reach the voices too, or they fall silent.
add_test(NAME split_sound_smb3_blocks_pipes COMMAND smbg-tool split-sound-test smb3 --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb3_blocks_pipes.smbgmov)
set_tests_properties(split_sound_smb3_blocks_pipes PROPERTIES LABELS sound SKIP_RETURN_CODE 77)

# The enhanced NES renderer itself (M6): at alpha 1 it must draw exactly what the reference
# compositor does with no sprite limit, including the PPU's sprite priority (SMB3 hides items
# coming out of blocks and Mario in pipes behind "behind" sprites). Needs Direct3D 11.
foreach(game smb1 smb2j smb2u smb3)
  add_test(NAME nes_gpu_${game} COMMAND smbg-gputest --nes ${game} --movie ${CMAKE_SOURCE_DIR}/tests/movies/${game}_bot_run.smbgmov --frames 0 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(nes_gpu_${game} PROPERTIES LABELS enhanced SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME nes_gpu_smb3_blocks_pipes COMMAND smbg-gputest --nes smb3 --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb3_blocks_pipes.smbgmov --frames 0 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(nes_gpu_smb3_blocks_pipes PROPERTIES LABELS enhanced SKIP_RETURN_CODE 77)
# ... and Super Mario World (two more Super NES sound chips beside bsnes's).
foreach(movie smw_yi1_bot_run smw_yi2_bot_run)
  add_test(NAME split_sound_${movie} COMMAND smbg-tool split-sound-test smw --movie ${CMAKE_SOURCE_DIR}/tests/movies/${movie}.smbgmov)
  set_tests_properties(split_sound_${movie} PROPERTIES LABELS sound SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME runahead_audio_split_smw COMMAND smbg-tool runahead-audio-test smw --recompiled --split --movie ${CMAKE_SOURCE_DIR}/tests/movies/smw_yi2_bot_run.smbgmov)
add_test(NAME savestate_split_smw COMMAND smbg-tool state-test smw --recompiled --split)
set_tests_properties(runahead_audio_split_smw savestate_split_smw PROPERTIES LABELS sound SKIP_RETURN_CODE 77)

# Rewind (M6): step back 300 snapshots and replay; pictures and sound must come back exactly.
foreach(game smb1 smb2j smb2u smb3 smw)
  add_test(NAME rewind_${game} COMMAND smbg-tool rewind-test ${game} --recompiled --split)
  set_tests_properties(rewind_${game} PROPERTIES LABELS savestate SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME rewind_smb3_every2 COMMAND smbg-tool rewind-test smb3 --recompiled --split --every 2)
set_tests_properties(rewind_smb3_every2 PROPERTIES LABELS savestate SKIP_RETURN_CODE 77)

# Widescreen (M7): SMB1's patch layer places every sprite on the right side of the wide
# picture (none jumps a screen width while it moves a few pixels in OAM).
foreach(movie smb1_bot_run smb1_resets)
  add_test(NAME wide_${movie} COMMAND smbg-tool wide-shot smb1 --movie ${CMAKE_SOURCE_DIR}/tests/movies/${movie}.smbgmov
           WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(wide_${movie} PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
endforeach()
# ... 1-2's warp zone still opens (a slot stays free for its object), over the ceiling or not;
add_test(NAME wide_smb1_warp_zone COMMAND smbg-tool wide-12 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME wide_smb1_warp_zone_ground COMMAND smbg-tool wide-12 --ground WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(wide_smb1_warp_zone wide_smb1_warp_zone_ground PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
# Mario's fireballs burst at the original edges (their range) instead of disappearing.
add_test(NAME wide_smb1_fireballs COMMAND smbg-tool wide-fire WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME moves_smb3_checkpoints COMMAND smbg-tool checkpoints3 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(moves_smb3_checkpoints PROPERTIES LABELS moves SKIP_RETURN_CODE 77)
add_test(NAME wide_smb3_far COMMAND smbg-tool wide-far3 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(wide_smb3_far PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
add_test(NAME wide_smb3_effects COMMAND smbg-tool wide-effects3 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(wide_smb3_effects PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
add_test(NAME wide_smb3_sweep COMMAND smbg-tool wide-survey --world 1 --sweep --frames 1400 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(wide_smb3_sweep PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
add_test(NAME wide_smb3_fireballs COMMAND smbg-tool wide-fire3 --at 300 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME wide_smb3_fireball_hit COMMAND smbg-tool wide-fire3 --at 150 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(wide_smb1_fireballs wide_smb3_fireballs wide_smb3_fireball_hit PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
# SMB3: no sprite on the wrong side; its working state rewinds.
foreach(movie smb3_bot_run smb3_blocks_pipes)
  add_test(NAME wide_${movie} COMMAND smbg-tool wide-shot smb3 --movie ${CMAKE_SOURCE_DIR}/tests/movies/${movie}.smbgmov
           WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(wide_${movie} PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME rewind_smb3_wide COMMAND smbg-tool rewind-test smb3 --recompiled --split --wide)
set_tests_properties(rewind_smb3_wide PROPERTIES LABELS "widescreen;savestate" SKIP_RETURN_CODE 77)
# SMW: Mario's fireballs fly past the original edge and hit there; the patches rewind.
add_test(NAME wide_smw_fireball COMMAND smbg-tool wide-firew --movie ${CMAKE_SOURCE_DIR}/tests/movies/smw_yi2_bot_run.smbgmov --at 300
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME rewind_smw_wide COMMAND smbg-tool rewind-test smw --recompiled --split --wide)
# SMW cluster sprites: a Boo ring is there whenever it reaches the view; castle candles go on.
add_test(NAME wide_smw_clusters COMMAND smbg-tool wide-clustersw --movie ${CMAKE_SOURCE_DIR}/tests/movies/smw_yi1_bot_run.smbgmov
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
# SMW small effects (brick pieces, smoke, block coins, bouncing blocks, score) out to the view's edges.
add_test(NAME wide_smw_effects COMMAND smbg-tool wide-effectsw --movie ${CMAKE_SOURCE_DIR}/tests/movies/smw_yi1_bot_run.smbgmov
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(wide_smw_fireball wide_smw_clusters wide_smw_effects PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
set_tests_properties(rewind_smw_wide PROPERTIES LABELS "widescreen;savestate" SKIP_RETURN_CODE 77)
# SMB2: no sprite on the wrong side, horizontal areas wide throughout; its working state rewinds.
foreach(movie smb2u_crowds smb2u_bonus_chance)
  add_test(NAME wide_${movie} COMMAND smbg-tool wide-shot smb2u --movie ${CMAKE_SOURCE_DIR}/tests/movies/${movie}.smbgmov
           WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(wide_${movie} PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME wide_smb2u_areas COMMAND smbg-tool wide-survey2 --level 0-1 --quiet --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb2u_crowds.smbgmov
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME rewind_smb2u_wide COMMAND smbg-tool rewind-test smb2u --recompiled --split --wide)
set_tests_properties(wide_smb2u_areas PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
set_tests_properties(rewind_smb2u_wide PROPERTIES LABELS "widescreen;savestate" SKIP_RETURN_CODE 77)
# The Lost Levels (SMB1's patches): no sprite on the wrong side in worlds 1 and A, or in a recording.
add_test(NAME wide_smb2j_1up_block COMMAND smbg-tool wide-shot smb2j --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb2j_1up_block.smbgmov
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
foreach(world 0 9)
  add_test(NAME wide_smb2j_world${world} COMMAND smbg-tool wide-surveyj --world ${world} --quiet --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb2j_bot_run.smbgmov
           WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(wide_smb2j_world${world} PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME rewind_smb2j_wide COMMAND smbg-tool rewind-test smb2j --recompiled --split --wide)
set_tests_properties(wide_smb2j_1up_block PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
set_tests_properties(rewind_smb2j_wide PROPERTIES LABELS "widescreen;savestate" SKIP_RETURN_CODE 77)
# SMB1's whole wide picture is in play; every area's enemies appear outside it (and none on the wrong side).
add_test(NAME wide_smb1_play COMMAND smbg-tool wide-play WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME wide_smb1_starts COMMAND smbg-tool wide-start WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME wide_smb1_areas COMMAND smbg-tool wide-survey1 --world 0-2 --quiet WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(wide_smb1_play wide_smb1_starts wide_smb1_areas PROPERTIES LABELS widescreen SKIP_RETURN_CODE 77)
# Ability backports (M7b): every move, on and off.
add_test(NAME moves_smb1 COMMAND smbg-tool moves smb1 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME moves_smb3 COMMAND smbg-tool moves3 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME rewind_smb3_moves COMMAND smbg-tool rewind-test smb3 --recompiled --split --wide --moves)
add_test(NAME moves_smb2j COMMAND smbg-tool moves smb2j --movie ${CMAKE_SOURCE_DIR}/tests/movies/smb2j_bot_run.smbgmov
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME rewind_smb1_moves COMMAND smbg-tool rewind-test smb1 --recompiled --split --wide --moves)
set_tests_properties(rewind_smb1_moves PROPERTIES LABELS "moves;savestate" SKIP_RETURN_CODE 77)
set_tests_properties(moves_smb1 moves_smb3 rewind_smb3_moves moves_smb2j PROPERTIES LABELS moves SKIP_RETURN_CODE 77)
add_test(NAME moves_smb2u COMMAND smbg-tool moves-smb2 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME rewind_smb2u_moves COMMAND smbg-tool rewind-test smb2u --recompiled --split --wide --moves)
add_test(NAME moves_smb2u_checkpoints COMMAND smbg-tool checkpoints-smb2 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(moves_smb2u moves_smb2u_checkpoints PROPERTIES LABELS moves SKIP_RETURN_CODE 77)
set_tests_properties(rewind_smb2u_moves PROPERTIES LABELS "moves;savestate" SKIP_RETURN_CODE 77)
# Fixes for the games' own bugs (classic/fixes.hpp): SMB2's coin from Subspace.
add_test(NAME fixes_smb2u_subspace_coin COMMAND smbg-tool smb2-subspace-coin WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(fixes_smb2u_subspace_coin PROPERTIES LABELS fixes SKIP_RETURN_CODE 77)
add_test(NAME moves_smw COMMAND smbg-tool moves-smw WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME rewind_smw_moves COMMAND smbg-tool rewind-test smw --recompiled --split --wide --moves)
set_tests_properties(moves_smw PROPERTIES LABELS moves SKIP_RETURN_CODE 77)
set_tests_properties(rewind_smw_moves PROPERTIES LABELS "moves;savestate" SKIP_RETURN_CODE 77)
add_test(NAME smw_yoshi_message COMMAND smbg-tool smw-yoshi-message WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(smw_yoshi_message PROPERTIES LABELS savestate SKIP_RETURN_CODE 77)
# SMB1: its working state rewinds with the machine (rewind, quick saves, run-ahead).
add_test(NAME rewind_smb1_wide COMMAND smbg-tool rewind-test smb1 --recompiled --split --wide)
set_tests_properties(rewind_smb1_wide PROPERTIES LABELS "widescreen;savestate" SKIP_RETURN_CODE 77)
