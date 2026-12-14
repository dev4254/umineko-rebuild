cmake_minimum_required(VERSION 3.20)

add_library(umi_graphics STATIC
    bg/bg.cpp
    bg/bg.h
    sprite/sprite.cpp
    sprite/sprite.h
    sprite/mouth.cpp
    sprite/mouth.h
    eq/eq.cpp
    eq/eq.h
    textbox/text.cpp
    textbox/text.h
    textbox/box.cpp
    textbox/box.h
)
add_library(umi::graphics ALIAS umi_graphics)

target_compile_features(umi_graphics PUBLIC cxx_std_20)

target_include_directories(umi_graphics
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/.."
)

find_package(SDL2 REQUIRED)

if(TARGET SDL2::SDL2)
    target_link_libraries(umi_graphics PUBLIC SDL2::SDL2)
else()
    target_include_directories(umi_graphics PUBLIC ${SDL2_INCLUDE_DIRS})
    target_link_libraries(umi_graphics PUBLIC ${SDL2_LIBRARIES})
endif()

target_compile_options(umi_graphics PRIVATE -Wall -Wextra)
