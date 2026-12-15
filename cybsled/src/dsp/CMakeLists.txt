# cybsled/src/dsp -- the System 21 DSP board (module B). Standalone:  cmake -S src/dsp -B build_dsp && make -C build_dsp
# Included by cybsled/CMakeLists.txt: it exports the library `s21_dsp` (game code) and, in dev, `s21_dsp_dev` + the gate.
cmake_minimum_required(VERSION 3.10)
project(s21_dsp C)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
set(CMAKE_C_STANDARD 11)
get_filename_component(S21_REPO "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
get_filename_component(S21_CS "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(S21_ENGINE_C25 "${S21_REPO}/engine/c25")
set(S21_ORACLE "${S21_REPO}/tools/c25oracle")

# THE GAME (HARD RULE 3: ../../s21.cmake sets these for another System 21 game; alone, this directory builds Cyber Sled's)
if(NOT S21_GAME_DIR)
  include(${S21_CS}/cs_game.cmake)
endif()

# engine/c25 carries what the C67 programs need (TBLR/TBLW under RPT, the OV flag with BV/BNV, SST/SST1 direct = page 0), 2026-10-06.

# THE C67 PROGRAMS, TRANSLATED (HARD RULE 1, module E): the shared ../tools/gen/c25_translate.py --game cs turns c67.bin (the
# BIOS, program 0) + the data ROM's two uploaded blocks (master program: count word at data 0x0, slave program: at 0x1E16; both
# land at program 0x8000) into one C function per chip, from tools/gen/c67_{master,slave}.cov (addresses + program tag, no ROM
# data; regrow: PLAN.md "Module E"). Untranslated code TRAPS. gen/ is ROM-derived: never committed.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(S21_C67_GEN "")
foreach(chip master slave)
  if(chip STREQUAL "master")
    set(blk ${S21_C67_MASTER_BLOCK})
    set(cov ${S21_C67_MASTER_COV})
  else()
    set(blk ${S21_C67_SLAVE_BLOCK})
    set(cov ${S21_C67_SLAVE_COV})
  endif()
  set(out ${S21_GAME_DIR}/gen/${S21_PFX}_c67_${chip}.c)
  # --split 8: the step form in 8 files (one file needs ~3 GB to compile); --chain 8: the running form (engine/c25/c25_chain.h)
  set(stem ${S21_GAME_DIR}/gen/${S21_PFX}_c67_${chip})
  set(outs ${out} ${stem}_chain.c)
  foreach(k RANGE 0 7)
    list(APPEND outs ${stem}_0${k}.c ${stem}_chain_0${k}.c)
  endforeach()
  add_custom_command(OUTPUT ${outs}
    COMMAND ${Python3_EXECUTABLE} ${S21_REPO}/tools/gen/c25_translate.py --game ${S21_PFX} --roms extracted --block ${blk}
            --cov ${cov} --out gen/${S21_PFX}_c67_${chip}.c --func ${S21_PFX}_c67_${chip} --split 8 --chain 8
    WORKING_DIRECTORY ${S21_GAME_DIR}
    DEPENDS ${S21_REPO}/tools/gen/c25_translate.py ${cov} ${S21_GAME_DIR}/extracted/c67.bin ${S21_C67_CHIPS}
    COMMENT "translating the C67 ${chip} DSP program")
  set_source_files_properties(${outs} PROPERTIES COMPILE_OPTIONS "-O2;-w;-g0${S21_GEN_OPT}")
  list(APPEND S21_C67_GEN ${outs})
endforeach()

if(NOT TARGET s21_gametab)                    # the game's table (src/board/s21_game.h): every module reads its chips and settings there
  add_library(s21_gametab STATIC ${S21_GAME_SRC})
  target_include_directories(s21_gametab PUBLIC ${S21_CS}/src/board)
  target_compile_definitions(s21_gametab PUBLIC S21_PFX=${S21_PFX})
  target_link_libraries(s21_gametab PUBLIC m)
endif()

# the game library: the board glue + the C67 bus on the engine's C25 core + the translated programs. No interpreter.
add_library(s21_dsp STATIC s21_dsp.c ${S21_ENGINE_C25}/c25_core.c ${S21_C67_GEN})
target_include_directories(s21_dsp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${S21_ENGINE_C25})
target_include_directories(s21_dsp PRIVATE ${S21_REPO}/engine)   # wide_cull.h
target_compile_options(s21_dsp PRIVATE -Wall -fno-strict-aliasing -fwrapv)
target_link_libraries(s21_dsp PUBLIC s21_gametab)

# DEV: the same with the interpreter oracle (tools/c25oracle) and the engine's dev hooks: s21_dsp_use_oracle(), s21_dsp_lockstep()
if(EXISTS "${S21_ORACLE}/c25_interp.c")
  add_library(s21_dsp_dev STATIC s21_dsp.c ${S21_ENGINE_C25}/c25_core.c ${S21_ORACLE}/c25_interp.c ${S21_C67_GEN})
  target_include_directories(s21_dsp_dev PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${S21_ENGINE_C25} ${S21_ORACLE})
  target_compile_definitions(s21_dsp_dev PUBLIC C25_DEV_HOOKS)
  target_compile_options(s21_dsp_dev PRIVATE -Wall -fno-strict-aliasing -fwrapv)
  target_include_directories(s21_dsp_dev PRIVATE ${S21_REPO}/engine)
  target_link_libraries(s21_dsp_dev PUBLIC s21_gametab)
  add_executable(s21_dsp_gate s21_dsp_gate.c)
  target_link_libraries(s21_dsp_gate s21_dsp_dev)
  # the GAME library driven by the same replay: the shipped path's numbers (no hooks, c71_run's spin fast-forward compiled in)
  add_executable(s21_dsp_gate_game s21_dsp_gate.c)
  target_compile_definitions(s21_dsp_gate_game PRIVATE S21_GATE_GAME)
  target_include_directories(s21_dsp_gate_game PRIVATE ${S21_ENGINE_C25})
  target_link_libraries(s21_dsp_gate_game s21_dsp)
endif()
