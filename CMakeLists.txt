cmake_minimum_required(VERSION 3.16)
project(matching_engine CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -march=native")

include_directories(include)
find_package(Threads REQUIRED)

add_executable(demo src/main.cpp)

add_executable(bench_run bench/benchmark.cpp)

add_executable(test_order_book tests/test_order_book.cpp)

add_executable(test_spsc_queue tests/test_spsc_queue.cpp)
target_link_libraries(test_spsc_queue Threads::Threads)

enable_testing()
add_test(NAME order_book_correctness COMMAND test_order_book)
add_test(NAME spsc_queue_concurrency COMMAND test_spsc_queue)
