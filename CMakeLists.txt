cmake_minimum_required(VERSION 3.25)

project(fiber CXX ASM)
set(CMAKE_CXX_STANDARD 23)

enable_testing()
add_subdirectory(tests)

add_executable(fiber fiber.cpp fiber_sysv_x86_64.S threaded_mem_pool.cpp main.cpp)
target_compile_options(fiber PRIVATE -fsanitize=thread)
target_link_options(fiber PRIVATE -fsanitize=thread)
