# Starblade (Namco System 21, 1991).  cmake -S starblade -B starblade/build && cmake --build starblade/build --target starblade -j1
# The runtime, the modules and the build are Cyber Sled's (../cybsled/s21.cmake, HARD RULE 3: one copy); here are only its table, its
# controls, its lifted 68000 programs and its translated DSP / sound programs. Variables: ../cybsled/cs_game.cmake explains each.
cmake_minimum_required(VERSION 3.16)
project(starblade C)
set(S21_GAME_DIR ${CMAKE_CURRENT_LIST_DIR})
set(S21_EXE starblade)
set(S21_PFX sb)
set(S21_LIFT_M sm)                                        # gen/sm_lifted.c: the master 68000
set(S21_LIFT_S ss)                                        # gen/ss_lifted.c: the slave
set(S21_GAME_SRC ${CMAKE_CURRENT_LIST_DIR}/src/sb_game.c)
set(S21_INPUT_SRC ${CMAKE_CURRENT_LIST_DIR}/src/sb_input.c ${CMAKE_CURRENT_LIST_DIR}/../engine/twin_stick.c)
set(S21_C67_MASTER_BLOCK 20468)                           # both DSP programs are in the MASTER 68000's ROM here
set(S21_C67_SLAVE_BLOCK 220F0)
set(S21_C67_MASTER_COV ${CMAKE_CURRENT_LIST_DIR}/tools/gen/c67_master.cov)
set(S21_C67_SLAVE_COV ${CMAKE_CURRENT_LIST_DIR}/tools/gen/c67_slave.cov)
set(S21_C67_CHIPS ${CMAKE_CURRENT_LIST_DIR}/extracted/st2_mpu.mpru ${CMAKE_CURRENT_LIST_DIR}/extracted/st2_mpl.mprl)
set(S21_6809_COV ${CMAKE_CURRENT_LIST_DIR}/tools/gen/sb_6809.cov)
set(S21_SND_ROM st1-snd0.bin)
include(${CMAKE_CURRENT_LIST_DIR}/../cybsled/s21.cmake)
