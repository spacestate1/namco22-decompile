cmake_minimum_required(VERSION 3.16)
project(airco22 C)
# Air Combat 22 (SUPER System 22) on the shared Super 22 host (../engine/ss22_*): the lifted 68K (gen/ac_lifted.c, tools/namco22/lift.py) and ONE table
# (src/ac_game.c). Armadillo Racing's / Dirt Dash's build is the template (../adillor/CMakeLists.txt). HARD RULE 3: no copies of the engine.
if(NOT CMAKE_C_COMPILER_ID STREQUAL "GNU")
  message(FATAL_ERROR "gcc required (the lifted code uses computed labels and statement expressions)")
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
add_compile_options(-fno-strict-aliasing -fwrapv)
option(PORTABLE "Bind glibc symbols to baseline versions (runs on glibc >= 2.34)" ON)
if(PORTABLE AND NOT WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
  add_compile_options(-include ${CMAKE_CURRENT_SOURCE_DIR}/../include/glibc_compat.h)
endif()
include_directories(include gen)
include(${CMAKE_CURRENT_SOURCE_DIR}/../engine/engine.cmake)

# gen/ac_lifted_NN.c + gen/ac_lifted_tab.c (tools/pipeline.sh makes them):
#   python3 ../tools/namco22/lift.py decompiled/pcode.txt gen ac airco22_main.bin && python3 ../tools/namco22/lift_split.py gen/ac_lifted.c 16
file(GLOB AC_LIFTED CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen/ac_lifted_*.c)
if(NOT AC_LIFTED)
  message(FATAL_ERROR "gen/ac_lifted_NN.c missing (the lifted 68K program): run tools/pipeline.sh")
endif()
set_source_files_properties(${AC_LIFTED} PROPERTIES COMPILE_OPTIONS "-O1;-w")

# --block F106E..F2C90: the TEST-MODE master programs (the pointer table at ROM 0xF103E; the operator menu uploads them).
# The MASTER DSP program (block at ROM 0xF3490), translated by ../tools/gen/c25_translate.py --game ac. tools/gen/c25.cov: this game's own
# coverage (T4; addresses only). An address neither covered nor reached statically TRAPS.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
# --split 8: gen/ac_c25.c is the dispatcher over gen/ac_c25_NN.c (one file of the whole program needs more than 3.4 GB to compile)
set(AC_C25_SRC gen/ac_c25.c)
foreach(k RANGE 0 7)
  list(APPEND AC_C25_SRC gen/ac_c25_0${k}.c)
endforeach()
set(AC_C25_OUT "")
foreach(f ${AC_C25_SRC})
  list(APPEND AC_C25_OUT ${CMAKE_CURRENT_SOURCE_DIR}/${f})
endforeach()
add_custom_command(OUTPUT ${AC_C25_OUT}
  COMMAND ${Python3_EXECUTABLE} ../tools/gen/c25_translate.py --game ac --roms extracted --block F3490 --block F106E --block F1072 --block F108C --block F1228 --block F13B0 --block F14A0 --block F167E --block F1B28
          --block F1BB6 --block F1F94 --block F23FA --block F2C90
          --cov tools/gen/c25.cov --out gen/ac_c25.c --func ac_c25_exec --split 8
  DEPENDS ../tools/gen/c25_translate.py tools/gen/c25.cov ../engine/c25/c71_bios.inc
  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
  COMMENT "Translating the master DSP program to C")
set_source_files_properties(${AC_C25_SRC} PROPERTIES COMPILE_OPTIONS "-O2;-w")

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
if(WIN32)
  set(ZLIB_USE_STATIC_LIBS ON)
endif()
find_package(ZLIB REQUIRED)
set(OpenGL_GL_PREFERENCE GLVND)
find_package(OpenGL REQUIRED)
include_directories(${SDL2_INCLUDE_DIRS})
# Windows (MinGW-w64): same block as Dirt Dash -- win_compat.h, no console, everything static; OpenGL resolved at run time (gl_dyn.c)
if(WIN32)
  add_compile_options(-include ${CMAKE_CURRENT_SOURCE_DIR}/../include/win_compat.h)
  add_link_options(-mwindows -static-libgcc -static)
  set(SDL2_LIBRARIES ${SDL2_STATIC_LDFLAGS} ws2_32)   # engine/ss22_out.c: the MAME network-output socket (Winsock2)
  set(AC_GL_LIB "")
  set(AC_GL_SRC ${NAMCO22_ENGINE_DIR}/gl_dyn.c)
else()
  set(AC_GL_LIB OpenGL::GL)
  set(AC_GL_SRC "")
endif()

# The SOUND MCU program (acs1data.8k), translated to C from the ROM file by the shared tools/gen/snd_translate.py (--game ac). tools/gen/snd.cov: the
# (address, M/X, length) of every instruction the oracle build executed (addresses only, no ROM data).
add_custom_command(OUTPUT ${CMAKE_CURRENT_SOURCE_DIR}/gen/ac_snd_driver.c
  COMMAND ${Python3_EXECUTABLE} ../tools/gen/snd_translate.py tools/gen/snd.cov --game ac --roms extracted
          --out gen/ac_snd_driver.c
  DEPENDS ../tools/gen/snd_translate.py ../tools/gen/snd_rom.py ../tools/gen/snd_spin.inc ../tools/gen/snd_dispatch.py ../tools/gen/snd_indirect.py ../tools/gen/snd_exits.py ../tools/gen/m7700_decode.py tools/gen/snd.cov
  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
  COMMENT "Translating the sound MCU program to C")
set_source_files_properties(gen/ac_snd_driver.c PROPERTIES COMPILE_OPTIONS "-O1;-w")

set(AC_CORE_SRC src/ac_game.c
    ${NAMCO22_ENGINE_LIFT_SRC} ${NAMCO22_ENGINE_C25_SRC} ${NAMCO22_ENGINE_SND_SRC}
    ${NAMCO22_ENGINE_GL_SRC} ${NAMCO22_ENGINE_SS22_SRC} ${NAMCO22_ENGINE_SS22_HOST_SRC} ${NAMCO22_ENGINE_UI_SRC} ${NAMCO22_ENGINE_ROMZIP_SRC} ${AC_GL_SRC}
    ${AC_LIFTED} ${AC_C25_SRC})

# THE GAME: the 68K lifted, the master DSP and the sound MCU translated -- no interpreter anywhere (HARD RULE 1/2)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen/snd.cov)
add_executable(ac ${AC_CORE_SRC} gen/ac_snd_driver.c)
target_compile_options(ac PRIVATE -Wall)
target_link_libraries(ac ${SDL2_LIBRARIES} ${AC_GL_LIB} ZLIB::ZLIB m)
endif()

# DEV builds (HARD RULE 2: the DSP and the sound MCU INTERPRETED, never shipped): the window / headless run, and the instruction trace for the T3 proof
if(EXISTS ${NAMCO22_TOOLS_DIR}/sndoracle/sound_oracle.c)
add_executable(ac_oracle ${AC_CORE_SRC} ${NAMCO22_C25_ORACLE_SRC}
    ${NAMCO22_TOOLS_DIR}/sndoracle/m37710.c ${NAMCO22_TOOLS_DIR}/sndoracle/sound_oracle.c)
target_compile_options(ac_oracle PRIVATE -Wall)
target_compile_definitions(ac_oracle PRIVATE AC_ORACLE SS22_ORACLE C25_DEV_HOOKS)
target_link_libraries(ac_oracle ${SDL2_LIBRARIES} ${AC_GL_LIB} ZLIB::ZLIB m)

add_executable(ac_trace ${AC_CORE_SRC} ${NAMCO22_C25_ORACLE_SRC}
    ${NAMCO22_TOOLS_DIR}/sndoracle/m37710.c ${NAMCO22_TOOLS_DIR}/sndoracle/sound_oracle.c)
target_compile_options(ac_trace PRIVATE -Wall)
target_compile_definitions(ac_trace PRIVATE RR_TRACE AC_ORACLE SS22_ORACLE C25_DEV_HOOKS)
target_link_libraries(ac_trace ${SDL2_LIBRARIES} ${AC_GL_LIB} ZLIB::ZLIB m)
endif()
