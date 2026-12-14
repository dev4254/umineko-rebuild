cmake_minimum_required(VERSION 3.20)

add_library(umi_video STATIC
    video.cpp
    video.h
)
add_library(umi::video ALIAS umi_video)

target_compile_features(umi_video PUBLIC cxx_std_20)

target_include_directories(umi_video
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/.."
)

find_package(SDL2 REQUIRED)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
        libavformat
        libavcodec
        libswscale
        libswresample
        libavutil
    )
    target_link_libraries(umi_video PUBLIC PkgConfig::FFMPEG)
else()
    find_path(FFMPEG_INCLUDE_DIR libavformat/avformat.h REQUIRED)
    find_library(AVFORMAT_LIB avformat REQUIRED)
    find_library(AVCODEC_LIB avcodec REQUIRED)
    find_library(SWSCALE_LIB swscale REQUIRED)
    find_library(SWRESAMPLE_LIB swresample REQUIRED)
    find_library(AVUTIL_LIB avutil REQUIRED)

    target_include_directories(umi_video PUBLIC "${FFMPEG_INCLUDE_DIR}")
    target_link_libraries(umi_video PUBLIC
        "${AVFORMAT_LIB}"
        "${AVCODEC_LIB}"
        "${SWSCALE_LIB}"
        "${SWRESAMPLE_LIB}"
        "${AVUTIL_LIB}"
    )
endif()

if(TARGET SDL2::SDL2)
    target_link_libraries(umi_video PUBLIC SDL2::SDL2)
else()
    target_include_directories(umi_video PUBLIC ${SDL2_INCLUDE_DIRS})
    target_link_libraries(umi_video PUBLIC ${SDL2_LIBRARIES})
endif()

target_compile_options(umi_video PRIVATE -Wall -Wextra)
