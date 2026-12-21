cmake_minimum_required(VERSION 3.20)
project(umineko_rebuild LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_subdirectory(src/platform)
add_subdirectory(src/video)
add_subdirectory(src/audio)
add_subdirectory(src/graphics)

set(APP_SOURCES
    src/core/core.cpp
    src/core/config.cpp
    src/core/config.h
    src/core/vm.cpp
    src/core/vm.h
    src/parser/lexer.cpp
    src/parser/lexer.h
    src/parser/parser.cpp
    src/parser/parser.h
    src/button_manager.cpp
    src/button_manager.h
    src/cleaner/cleaner.cpp
    src/cleaner/cleaner.h
)

if(WIN32)
    list(APPEND APP_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/resources/app.rc")
endif()

add_executable(umineko_rebuild ${APP_SOURCES})

target_include_directories(umineko_rebuild PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(umineko_rebuild PRIVATE
    umi::platform
    umi::video
    umi::audio
    umi::graphics
)

if(MINGW)
    target_link_options(umineko_rebuild PRIVATE "-mwindows")
elseif(MSVC)
    target_link_options(umineko_rebuild PRIVATE "/SUBSYSTEM:WINDOWS" "/ENTRY:mainCRTStartup")
endif()

target_compile_options(umineko_rebuild PRIVATE
    "-Wall"
    "-Wextra"
)
