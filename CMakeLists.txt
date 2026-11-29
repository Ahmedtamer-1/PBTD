cmake_minimum_required(VERSION 3.16)
project(MiniMakePBTD VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(MINIMAKE_ENABLE_OPENMP "Enable optional OpenMP comparison backend" OFF)

find_package(Threads REQUIRED)

set(MINIMAKE_CORE_SOURCES
    src/json_parser.cpp
    src/build_parser.cpp
    src/validator.cpp
    src/workload.cpp
    src/scheduler.cpp
    src/profiler.cpp
    src/dag_generator.cpp
)

add_library(minimake_core STATIC ${MINIMAKE_CORE_SOURCES})
target_include_directories(minimake_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(minimake_core PUBLIC Threads::Threads)

if(MSVC)
    target_compile_options(minimake_core PUBLIC /W4 /EHsc /permissive-)
else()
    target_compile_options(minimake_core PUBLIC -Wall -Wextra -Wpedantic)
endif()

if(MINIMAKE_ENABLE_OPENMP)
    find_package(OpenMP)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(minimake_core PUBLIC OpenMP::OpenMP_CXX)
        target_compile_definitions(minimake_core PUBLIC MINIMAKE_HAS_OPENMP=1)
    endif()
endif()

# Main CLI executable
add_executable(mini-make src/main.cpp)
target_link_libraries(mini-make PRIVATE minimake_core)

# Benchmark suite executable
add_executable(mini-make-bench src/benchmark_main.cpp)
target_link_libraries(mini-make-bench PRIVATE minimake_core)

# Unit & concurrency test executable
add_executable(mini-make-tests tests/test_suite.cpp)
target_link_libraries(mini-make-tests PRIVATE minimake_core)

enable_testing()
add_test(NAME MiniMakeUnitTests COMMAND mini-make-tests)
