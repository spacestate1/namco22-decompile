cmake_minimum_required(VERSION 3.16)
project(motoxgo C)
# Motocross Go! (Namco System 23) on the SHARED System 23 host (../tc2/host.cmake): this directory adds only the game's table
# (src/mx_game.c), its lifted main program (gen/motoxgo_lifted_NN.c) and its two translated H8 programs.
# gen/motoxgo_lifted_NN.c: ghidra/run_all.sh, then (see PLAN.md)
#   LIFT_IDLE_LOOPS=tools/idle_loops.txt python3 ../tc2/tools/lift/lift.py decompiled/pcode.txt gen motoxgo prog.bin
#   python3 ../tc2/tools/lift/lift_split.py gen/motoxgo_lifted.c 16 && rm gen/motoxgo_lifted.c
# MEMORY: each lifted part needs ~1 GB of gcc; the machine has no swap -- build with few jobs (-j2 under a memory cap).
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
add_compile_options(-fno-strict-aliasing -fwrapv)
include(${CMAKE_CURRENT_SOURCE_DIR}/../tc2/host.cmake)
file(GLOB MX_LIFTED CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen/motoxgo_lifted_*.c)
if(NOT MX_LIFTED)
  message(FATAL_ERROR "gen/motoxgo_lifted_NN.c missing: run the lift (see the comment above)")
endif()
set_source_files_properties(${MX_LIFTED} PROPERTIES COMPILE_OPTIONS "-O1;-w;-include;${TC2_HOST_DIR}/include/tc2_mips_rt.h")
# THE TWO H8 PROGRAMS, translated at build time with tc2's translator from sub.bin / io.bin (tools/make_prog.py) and MAME's coverage of them
file(GLOB H8SUB_COV CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/cov/h8sub_*.pcs)
file(GLOB H8IO_COV CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/cov/h8io_*.pcs)
string(REPLACE ".pcs" "" H8SUB_PREFIX "${H8SUB_COV}")
string(REPLACE ".pcs" "" H8IO_PREFIX "${H8IO_COV}")
set(H8T ${TC2_HOST_DIR}/tools/h8)
set(H8_TOOLS ${H8T}/h8_translate.py ${H8T}/h8_decode.py ${H8T}/h8_ops.txt ${H8T}/h8_timing.txt)
add_custom_command(OUTPUT ${CMAKE_CURRENT_SOURCE_DIR}/gen/mx_sub.c
    COMMAND python3 ${H8T}/h8_translate.py sub.bin 1 tc2sub gen/mx_sub.c ${H8SUB_PREFIX}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/sub.bin ${H8_TOOLS} ${H8SUB_COV} WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_custom_command(OUTPUT ${CMAKE_CURRENT_SOURCE_DIR}/gen/mx_io.c
    COMMAND ${CMAKE_COMMAND} -E env H8_ROMSIZE=0x4000 python3 ${H8T}/h8_translate.py io.bin 0 tc2io gen/mx_io.c ${H8IO_PREFIX}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/io.bin ${H8_TOOLS} ${H8IO_COV} WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
# THE AMC BOARD'S PROGRAM (MB90611A, F2MC-16), translated at build time from exio.bin (tools/make_prog.py) and the static walk of it
# (cov/amc_static.pcs: ../tools/f2mc16/f2mc_walk.py -- every instruction reachable from the vectors; no computed jumps)
set(F2T ${CMAKE_CURRENT_SOURCE_DIR}/../tools/f2mc16)
add_custom_command(OUTPUT ${CMAKE_CURRENT_SOURCE_DIR}/gen/mx_amc.c
    COMMAND python3 ${F2T}/f2mc_translate.py exio.bin FE0000 cov/amc_static.pcs --name mx_amc_run --out gen/mx_amc.c
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/exio.bin ${F2T}/f2mc_translate.py ${CMAKE_CURRENT_SOURCE_DIR}/cov/amc_static.pcs WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
set(MX_SRC ${TC2_HOST_SRC} src/mx_game.c gen/mx_sub.c gen/mx_io.c gen/mx_amc.c ${MX_LIFTED})
option(PORTABLE "Bind glibc symbols to baseline versions (runs on glibc >= 2.34)" ON)
if(PORTABLE AND NOT WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
  add_compile_options(-include ${TC2_HOST_DIR}/include/glibc_compat.h)
endif()
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
if(WIN32)
  set(ZLIB_USE_STATIC_LIBS ON)
endif()
find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)
if(WIN32)
  # Windows (MinGW-w64, ./build-windows.sh): Time Crisis 2's block -- no console, one static .exe, opengl32, Winsock for the recoil output
  add_compile_options(-include ${TC2_HOST_DIR}/include/win_compat.h)
  set(MX_TARGETS motoxgo)
  set(MX_SYS_LIBS opengl32 ws2_32)
  set(MX_LINK_OPTS -mwindows -static -static-libgcc)
else()
  set(OpenGL_GL_PREFERENCE GLVND)
  find_package(OpenGL REQUIRED)
  set(MX_TARGETS motoxgo motoxgo_trace)
  set(MX_SYS_LIBS OpenGL::GL m)
  set(MX_LINK_OPTS "")
endif()
foreach(t ${MX_TARGETS})
  add_executable(${t} ${MX_SRC})
  # include/ first: its tc2_lifted.h names THIS game's lifted program
  target_include_directories(${t} PRIVATE include gen ${TC2_HOST_INCLUDE} ${SDL2_INCLUDE_DIRS})
  if(WIN32)
    target_link_libraries(${t} ${SDL2_STATIC_LDFLAGS} ZLIB::ZLIB Threads::Threads ${MX_SYS_LIBS})
  else()
    target_link_libraries(${t} ${SDL2_LIBRARIES} ZLIB::ZLIB Threads::Threads ${MX_SYS_LIBS})
  endif()
  target_link_options(${t} PRIVATE ${MX_LINK_OPTS})
endforeach()
# DEV ONLY: motoxgo_amcoracle runs the AMC board on MAME's F2MC-16 INTERPRETER instead of the translation when $TC2_AMC=oracle -- the
# oracle the translation is gated against (PLAN.md T4: identical $TC2_AMC_TRACE files). Built only where MAME master's f2mc16.h/.cpp
# are (work/mame_master, fetched from mamedev/mame; not committed); the game binary never links an interpreter.
set(MX_MAME ${CMAKE_CURRENT_SOURCE_DIR}/work/mame_master)
if(NOT WIN32 AND EXISTS ${MX_MAME}/f2mc16.cpp AND EXISTS ${MX_MAME}/f2mc16.h)
  enable_language(CXX)
  set(F2O ${F2T}/oracle)
  add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/f2o/f2o_core.cpp ${CMAKE_CURRENT_BINARY_DIR}/f2o/f2o_core.h
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/f2o
      COMMAND python3 ${F2O}/gen_core.py ${MX_MAME} ${CMAKE_CURRENT_BINARY_DIR}/f2o
      DEPENDS ${F2O}/gen_core.py ${MX_MAME}/f2mc16.cpp ${MX_MAME}/f2mc16.h)
  add_executable(motoxgo_amcoracle ${MX_SRC} ${CMAKE_CURRENT_BINARY_DIR}/f2o/f2o_core.cpp ${F2O}/f2o_glue.cpp ${F2T}/f2mc16d.cpp)
  target_include_directories(motoxgo_amcoracle PRIVATE include gen ${TC2_HOST_INCLUDE} ${SDL2_INCLUDE_DIRS} ${CMAKE_CURRENT_BINARY_DIR}/f2o ${F2O} ${F2T})
  target_link_libraries(motoxgo_amcoracle ${SDL2_LIBRARIES} ZLIB::ZLIB Threads::Threads ${MX_SYS_LIBS})
  set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/f2o/f2o_core.cpp ${F2O}/f2o_glue.cpp ${F2T}/f2mc16d.cpp PROPERTIES COMPILE_OPTIONS "-std=c++17;-w")
endif()
if(TARGET motoxgo_trace)
  target_compile_definitions(motoxgo_trace PRIVATE RR_TRACE)
endif()
