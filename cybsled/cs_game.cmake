# cs_game.cmake -- Cyber Sled's build settings for the shared System 21 build (s21.cmake and the module directories under src/).
# Another game sets the same variables in its own CMakeLists.txt (../starblade/CMakeLists.txt). Paths absolute.
set(S21_GAME_DIR ${CMAKE_CURRENT_LIST_DIR})               # the directory with extracted/ and gen/
set(S21_EXE cs21)                                         # the program
set(S21_PFX cs)                                           # the translated programs' name prefix = the translators' --game
set(S21_LIFT_M cm)                                        # gen/<name>_lifted.c: the master 68000
set(S21_LIFT_S cs)                                        # ... the slave
set(S21_GAME_SRC ${CMAKE_CURRENT_LIST_DIR}/src/board/cs_game.c)        # the game's table (src/board/s21_game.h)
set(S21_INPUT_SRC ${CMAKE_CURRENT_LIST_DIR}/src/host/s21_input.c ${CMAKE_CURRENT_LIST_DIR}/../engine/twin_stick.c)   # the cabinet's controls
set(S21_C67_MASTER_BLOCK 0)                               # where the two DSP programs' count words are in the ROM the translator reads
set(S21_C67_SLAVE_BLOCK 1E16)
set(S21_C67_MASTER_COV ${CMAKE_CURRENT_LIST_DIR}/tools/gen/c67_master.cov)
set(S21_C67_SLAVE_COV ${CMAKE_CURRENT_LIST_DIR}/tools/gen/c67_slave.cov)
set(S21_C67_CHIPS ${CMAKE_CURRENT_LIST_DIR}/extracted/cy1-data-u.3a ${CMAKE_CURRENT_LIST_DIR}/extracted/cy1-data-l.1a)
set(S21_6809_COV ${CMAKE_CURRENT_LIST_DIR}/tools/gen/cs_6809.cov)
set(S21_SND_ROM cy1-snd0.8j)
