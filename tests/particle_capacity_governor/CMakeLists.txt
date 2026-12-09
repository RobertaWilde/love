cmake_minimum_required(VERSION 3.16)
project(particle_capacity_governor_test LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(particle_capacity_governor_test
  test_particle_capacity_governor.cpp
)

target_include_directories(particle_capacity_governor_test
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src/modules/graphics
)

find_package(Threads REQUIRED)
target_link_libraries(particle_capacity_governor_test PRIVATE Threads::Threads)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(particle_capacity_governor_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
