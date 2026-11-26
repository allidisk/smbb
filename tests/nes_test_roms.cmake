# NES accuracy test ROMs (public homebrew test programs by blargg and others).
# The suite is cloned into build/_deps/nes-test-roms; these tests are skipped without it.
#
# Known, accepted failures (not used by any game in the collection):
#   mmc3_test_2/6-MMC3_alt        - MMC3A revision behaviour; we emulate MMC3B/C like the games' boards
#   sprite_overflow_tests/3,4     - sprite evaluation hardware bug details
#   sprdma_and_dmc_dma            - DMC fetch cycle count while sprite DMA is running
#   apu_reset/4017_written        - $4017 value after reset
#   ppu_open_bus                  - open-bus decay timing

set(_smbg_blargg
  instr_test-v5/all_instrs.nes
  instr_timing/instr_timing.nes
  cpu_interrupts_v2/cpu_interrupts.nes
  cpu_dummy_writes/cpu_dummy_writes_oam.nes
  cpu_dummy_writes/cpu_dummy_writes_ppumem.nes
  cpu_exec_space/test_cpu_exec_space_apu.nes
  cpu_exec_space/test_cpu_exec_space_ppuio.nes
  ppu_vbl_nmi/ppu_vbl_nmi.nes
  oam_read/oam_read.nes
  apu_test/apu_test.nes
  apu_reset/4015_cleared.nes
  apu_reset/4017_timing.nes
  apu_reset/irq_flag_cleared.nes
  apu_reset/len_ctrs_enabled.nes
  apu_reset/works_immediately.nes
  mmc3_test_2/rom_singles/1-clocking.nes
  mmc3_test_2/rom_singles/2-details.nes
  mmc3_test_2/rom_singles/3-A12_clocking.nes
  mmc3_test_2/rom_singles/4-scanline_timing.nes
  mmc3_test_2/rom_singles/5-MMC3.nes
)
foreach(rom ${_smbg_blargg})
  string(REPLACE "/" "_" name "${rom}")
  add_test(NAME nes_${name} COMMAND smbg-tool test-rom ${SMBG_TEST_ROMS}/${rom})
  set_tests_properties(nes_${name} PROPERTIES LABELS accuracy)
endforeach()

# Older (2005) tests that leave their result code in zero page $F8.
set(_smbg_legacy
  sprite_hit_tests_2005.10.05/01.basics.nes
  sprite_hit_tests_2005.10.05/02.alignment.nes
  sprite_hit_tests_2005.10.05/03.corners.nes
  sprite_hit_tests_2005.10.05/04.flip.nes
  sprite_hit_tests_2005.10.05/05.left_clip.nes
  sprite_hit_tests_2005.10.05/06.right_edge.nes
  sprite_hit_tests_2005.10.05/07.screen_bottom.nes
  sprite_hit_tests_2005.10.05/08.double_height.nes
  sprite_hit_tests_2005.10.05/09.timing_basics.nes
  sprite_hit_tests_2005.10.05/10.timing_order.nes
  sprite_hit_tests_2005.10.05/11.edge_timing.nes
  sprite_overflow_tests/1.Basics.nes
  sprite_overflow_tests/2.Details.nes
  sprite_overflow_tests/5.Emulator.nes
)
foreach(rom ${_smbg_legacy})
  string(REPLACE "/" "_" name "${rom}")
  add_test(NAME nes_${name} COMMAND smbg-tool test-rom ${SMBG_TEST_ROMS}/${rom} --legacy --seconds 6)
  set_tests_properties(nes_${name} PROPERTIES LABELS accuracy)
endforeach()
