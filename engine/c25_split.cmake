# namco22_c25_files(<stem>): the files tools/gen/c25_translate.py --split 8 writes for `--out gen/<stem>.c`:
#   C25_SRC = gen/<stem>.c (the dispatcher) and gen/<stem>_00.c .. _07.c, C25_OUT = the same as absolute paths (a custom command's OUTPUT).
# One file of a whole DSP program needs more than 3.3 GB to compile; an eighth of it peaks at 0.6 GB.
macro(namco22_c25_files stem)
  set(C25_SRC gen/${stem}.c)
  foreach(_k RANGE 0 7)
    list(APPEND C25_SRC gen/${stem}_0${_k}.c)
  endforeach()
  set(C25_OUT "")
  foreach(_f ${C25_SRC})
    list(APPEND C25_OUT ${CMAKE_CURRENT_SOURCE_DIR}/${_f})
  endforeach()
endmacro()
