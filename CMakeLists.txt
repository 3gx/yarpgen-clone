cmake_minimum_required(VERSION 3.20)
project(yarpgen CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
add_compile_options(-Wall -Wextra)

add_executable(yarpgen src/yarpgen.cpp)

add_executable(test_rewrites tests/test_rewrites.cpp)
target_include_directories(test_rewrites PRIVATE src)

enable_testing()
add_test(NAME rewrites COMMAND test_rewrites)
