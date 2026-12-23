cmake_minimum_required(VERSION 3.22)
project(yarpgen_reimpl VERSION 0.1.0 LANGUAGES CXX)

include(CTest)
option(YARPGEN_ENABLE_SANITIZERS "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_library(yarpgen_build_options INTERFACE)
target_compile_features(yarpgen_build_options INTERFACE cxx_std_17)
target_compile_options(yarpgen_build_options INTERFACE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Wconversion;-Wsign-conversion>
)
if(YARPGEN_ENABLE_SANITIZERS)
    target_compile_options(yarpgen_build_options INTERFACE
        -fsanitize=address,undefined -fno-omit-frame-pointer
    )
    target_link_options(yarpgen_build_options INTERFACE -fsanitize=address,undefined)
endif()

add_library(yarpgen_core src/value.cpp src/expr.cpp src/generator.cpp src/emit.cpp)
target_include_directories(yarpgen_core PUBLIC src)
target_link_libraries(yarpgen_core PUBLIC yarpgen_build_options)

add_executable(yarpgen src/main.cpp)
target_link_libraries(yarpgen PRIVATE yarpgen_core)

install(TARGETS yarpgen RUNTIME DESTINATION bin)

if(BUILD_TESTING)
    add_test(NAME cli_version COMMAND yarpgen --version)
    set_tests_properties(cli_version PROPERTIES
        PASS_REGULAR_EXPRESSION "yarpgen-reimpl 0\\.1\\.0"
    )

    add_executable(value_tests tests/value_tests.cpp)
    target_link_libraries(value_tests PRIVATE yarpgen_core)
    add_test(NAME value_semantics COMMAND value_tests)

    add_executable(expr_tests tests/expr_tests.cpp)
    target_link_libraries(expr_tests PRIVATE yarpgen_core)
    add_test(NAME expression_rewrites COMMAND expr_tests)

    add_executable(generator_tests tests/generator_tests.cpp)
    target_link_libraries(generator_tests PRIVATE yarpgen_core)
    add_test(NAME generator_properties COMMAND generator_tests)

    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME generated_differential
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration_test.py
            --generator $<TARGET_FILE:yarpgen>
            --work-dir ${CMAKE_CURRENT_BINARY_DIR}/generated-integration
            --seeds 2
            --valgrind
    )
    set_tests_properties(generated_differential PROPERTIES TIMEOUT 240 RESOURCE_LOCK heavy_integration)

    add_test(NAME campaign_smoke
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/campaign_test.py
            --generator $<TARGET_FILE:yarpgen>
            --work-dir ${CMAKE_CURRENT_BINARY_DIR}/campaign-integration
    )
    set_tests_properties(campaign_smoke PROPERTIES TIMEOUT 300 RESOURCE_LOCK heavy_integration)

    add_test(NAME reduction_workflow
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/reduction_test.py
            --work-dir ${CMAKE_CURRENT_BINARY_DIR}/reduction-integration
    )
    set_tests_properties(reduction_workflow PROPERTIES TIMEOUT 360 RESOURCE_LOCK heavy_integration)

    add_test(NAME policy_evaluation_smoke
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/evaluation_test.py
            --generator $<TARGET_FILE:yarpgen>
            --work-dir ${CMAKE_CURRENT_BINARY_DIR}/evaluation-integration
    )
    set_tests_properties(policy_evaluation_smoke PROPERTIES TIMEOUT 300 RESOURCE_LOCK heavy_integration)
endif()
