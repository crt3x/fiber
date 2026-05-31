cmake_minimum_required(VERSION 3.25)

project(fiber CXX ASM)

set(CMAKE_CXX_STANDARD 23)
add_executable(fiber fiber.cpp fiber_sysv_x86_64.S main.cpp)