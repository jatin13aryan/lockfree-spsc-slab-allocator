cmake_minimum_required(VERSION 3.16)
project(lockfree_spsc_slab_allocator LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

add_executable(test_correctness tests/test_correctness.cpp)
target_include_directories(test_correctness PRIVATE include)
target_link_libraries(test_correctness PRIVATE pthread)

add_executable(bench_throughput benchmarks/bench_throughput.cpp)
target_include_directories(bench_throughput PRIVATE include)
target_link_libraries(bench_throughput PRIVATE pthread)