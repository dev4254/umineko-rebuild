cmake_minimum_required(VERSION 3.20)

add_library(umi_platform STATIC)
add_library(umi::platform ALIAS umi_platform)

target_compile_features(umi_platform PUBLIC cxx_std_17)

target_include_directories(umi_platform
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/.."
)


if(WIN32)
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64")
        message(FATAL_ERROR "Windows builds currently support x86_64 only! Detected: ${CMAKE_SYSTEM_PROCESSOR}")
    endif()

    target_sources(umi_platform
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/win32/filesystem_win32.cpp"
    )

elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(umi_platform
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/linux/filesystem_linux.cpp"
    )

elseif(ANDROID)
    target_sources(umi_platform
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/android/filesystem_android.cpp"
    )

    target_link_libraries(umi_platform PRIVATE android log)

elseif(APPLE)
    target_sources(umi_platform
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/apple/filesystem_apple.cpp"
    )
    target_link_libraries(umi_platform PRIVATE "-framework Foundation")

else()
    message(FATAL_ERROR "Unsupported platform for umineko-rebuild.")
endif()
