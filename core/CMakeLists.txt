
file(GLOB_RECURSE CORE
        "*.cpp"
        "*.h"
)

add_library(ECORE ${CORE})

target_include_directories(ECORE PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})