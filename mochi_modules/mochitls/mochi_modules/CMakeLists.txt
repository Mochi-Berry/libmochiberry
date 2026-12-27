cmake_minimum_required(VERSION 3.16)
project(mb_mochitls C)

# ENGINE_INC: directory holding mbjs.h + mbjs_runtime.h (no absolute host paths).
set(ENGINE_INC "${ENGINE_INC}" CACHE PATH "engine native headers dir")
if(NOT ENGINE_INC)
  set(ENGINE_INC "${CMAKE_CURRENT_SOURCE_DIR}/../libmochiberry/native")
endif()
add_library(mb_mochitls SHARED src/mochitls.c)
target_include_directories(mb_mochitls PRIVATE "${ENGINE_INC}" "${CMAKE_CURRENT_SOURCE_DIR}/include")
if(WIN32)
  target_link_libraries(mb_mochitls PRIVATE secur32 crypt32 ws2_32)
endif()
set_target_properties(mb_mochitls PROPERTIES PREFIX "" OUTPUT_NAME "mochitls_x86_64"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/lib")
