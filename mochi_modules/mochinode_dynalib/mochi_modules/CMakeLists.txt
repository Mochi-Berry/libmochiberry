cmake_minimum_required(VERSION 3.16)
project(mb_mochinode_dynalib C)
# ENGINE_INC: directory holding mbjs.h + mbjs_runtime.h (no absolute host paths).
set(ENGINE_INC "${ENGINE_INC}" CACHE PATH "engine native headers dir")
if(NOT ENGINE_INC)
  set(ENGINE_INC "${CMAKE_CURRENT_SOURCE_DIR}/../../libmochiberry/native")
endif()
add_library(mb_mochinode_dynalib SHARED src/mochinode_dynalib.c)
target_include_directories(mb_mochinode_dynalib PRIVATE "${ENGINE_INC}" "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${DYNALIB_DIR}")
# DYNALIB_DIR: checkout of the sevm repo (libdynalib/). src/mochinode_dynalib.c
# includes "../libdynalib/dynalib.h". Default assumes both repos are siblings.
if(WIN32 AND NOT "${ENGINE_INC}" STREQUAL "")
  target_link_libraries(mb_mochinode_dynalib PRIVATE )
endif()
set_target_properties(mb_mochinode_dynalib PROPERTIES PREFIX "" OUTPUT_NAME "mochinode_dynalib_x86_64"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/lib")
