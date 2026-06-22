cmake_minimum_required(VERSION 3.16)
project(cleaner_cpp CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    add_compile_options(/O2 /arch:AVX2)
else()
    add_compile_options(-O3 -mavx2)
endif()

add_executable(cleaner
    src/main.cpp
    src/platform.cpp
    src/rng.cpp
)

if(WIN32)
    target_link_libraries(cleaner PRIVATE)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(cleaner PRIVATE Threads::Threads)
endif()
