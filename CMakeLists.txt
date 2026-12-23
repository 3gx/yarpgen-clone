cmake_minimum_required(VERSION 3.22)
project(yarpgen_reimpl VERSION 0.1.0 LANGUAGES CXX)

include(CTest)

add_library(yarpgen_build_options INTERFACE)
target_compile_features(yarpgen_build_options INTERFACE cxx_std_17)
target_compile_options(yarpgen_build_options INTERFACE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Wconversion;-Wsign-conversion>
)

add_executable(yarpgen src/main.cpp)
target_link_libraries(yarpgen PRIVATE yarpgen_build_options)

install(TARGETS yarpgen RUNTIME DESTINATION bin)

if(BUILD_TESTING)
    add_test(NAME cli_version COMMAND yarpgen --version)
    set_tests_properties(cli_version PROPERTIES
        PASS_REGULAR_EXPRESSION "yarpgen-reimpl 0\\.1\\.0"
    )
endif()
