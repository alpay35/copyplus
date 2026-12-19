cmake_minimum_required(VERSION 3.16)
project(copy-commando VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

add_executable(copy-commando
    src/main.cpp
    src/copy_engine.cpp
    src/crc32.cpp
)

target_link_libraries(copy-commando PRIVATE Threads::Threads)

if(MSVC)
    target_compile_options(copy-commando PRIVATE /W4 /O2)
    target_compile_definitions(copy-commando PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(copy-commando PRIVATE -Wall -Wextra -O3)
endif()
