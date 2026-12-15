# Cyber Sled (Namco System 21).  The build itself is s21.cmake, shared with every System 21 game.  cmake -S cybsled -B cybsled/build_a
cmake_minimum_required(VERSION 3.16)
project(cybsled C)
include(${CMAKE_CURRENT_LIST_DIR}/cs_game.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/s21.cmake)
