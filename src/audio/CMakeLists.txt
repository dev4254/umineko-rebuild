cmake_minimum_required(VERSION 3.20)

add_library(umi_audio STATIC
    audio.cpp
    audio.h
)
add_library(umi::audio ALIAS umi_audio)

target_compile_features(umi_audio PUBLIC cxx_std_20)

target_include_directories(umi_audio
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/.."
)

find_package(SDL2 REQUIRED)

if(TARGET SDL2::SDL2)
    target_link_libraries(umi_audio PUBLIC SDL2::SDL2)
else()
    target_include_directories(umi_audio PUBLIC ${SDL2_INCLUDE_DIRS})
    target_link_libraries(umi_audio PUBLIC ${SDL2_LIBRARIES})
endif()

target_compile_options(umi_audio PRIVATE -Wall -Wextra)
