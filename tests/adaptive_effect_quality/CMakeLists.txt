cmake_minimum_required(VERSION 3.16)
project(adaptive_effect_quality_governor_test LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(adaptive_effect_quality_test
    test_adaptive_effect_quality.cpp
)

target_include_directories(adaptive_effect_quality_test
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src/modules/graphics
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(adaptive_effect_quality_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
