cmake_minimum_required(VERSION 3.16)

project(zazaki_fetch CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(zazaki_fetch
    src/main.cpp
    src/sysinfo.cpp
    src/logo.cpp
    src/modules.cpp
    src/sixel.cpp
)

target_compile_options(zazaki_fetch PRIVATE -Wall -Wextra)
