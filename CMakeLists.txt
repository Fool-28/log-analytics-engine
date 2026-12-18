cmake_minimum_required(VERSION 3.14)
project(log_analytics_engine VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Threads REQUIRED)

add_compile_options(-Wall -Wextra -Wpedantic)

add_library(lae STATIC
  src/timestamp.cpp
  src/parser.cpp
  src/chunk_reader.cpp
  src/stats.cpp
  src/engine.cpp
  src/report.cpp
)
target_include_directories(lae PUBLIC include)
target_link_libraries(lae PUBLIC Threads::Threads)

add_executable(lae_cli src/main.cpp)
set_target_properties(lae_cli PROPERTIES OUTPUT_NAME lae)
target_link_libraries(lae_cli PRIVATE lae)

add_executable(loggen tools/loggen.cpp)
target_link_libraries(loggen PRIVATE lae)

add_executable(lae_bench bench/bench.cpp)
target_link_libraries(lae_bench PRIVATE lae)

enable_testing()
add_executable(lae_tests tests/tests.cpp)
target_link_libraries(lae_tests PRIVATE lae)
add_test(NAME lae_tests COMMAND lae_tests)
