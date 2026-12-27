set(YUVA_NAME mochiyuva_${CMAKE_SYSTEM_PROCESSOR})

if (WIN32)
    set(YUVA_OUTPUT ${CMAKE_CURRENT_SOURCE_DIR}/lib/${YUVA_NAME}.dll)
else()
    set(YUVA_OUTPUT ${CMAKE_CURRENT_SOURCE_DIR}/lib/${YUVA_NAME}.so)
endif()

add_library(mochiyuva SHARED src/mochiyuva.c)

target_include_directories(mochiyuva PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../native
    ${MBJS_INC}
)

set_target_properties(mochiyuva PROPERTIES
    OUTPUT_NAME ${YUVA_NAME}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/lib
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/lib
)
