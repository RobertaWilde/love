# Standalone build for the ParticleLighting accumulator verification.
#
# This target compiles the engine core (src/modules/graphics/ParticleLighting.cpp)
# together with its boundary/performance checks without requiring SDL2 or the
# rest of LÖVE. For the usual workflow use run_check.sh instead.
#
#   cmake -S testing/particle_lighting -B testing/particle_lighting/build-cmake
#   cmake --build testing/particle_lighting/build-cmake
#   testing/particle_lighting/build-cmake/particle_lighting_check

cmake_minimum_required(VERSION 3.16)
project(particle_lighting_check CXX)

# The 2 ms budget is measured in an optimized build, matching how LÖVE itself
# is compiled. Default to Release when the caller did not pick a config.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
	set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(LOVE_GRAPHICS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../src/modules/graphics")

add_executable(particle_lighting_check
	test_particle_lighting.cpp
	"${LOVE_GRAPHICS_DIR}/ParticleLighting.cpp"
)

target_include_directories(particle_lighting_check PRIVATE "${LOVE_GRAPHICS_DIR}")

if(MSVC)
	target_compile_options(particle_lighting_check PRIVATE /W4 /permissive-)
else()
	target_compile_options(particle_lighting_check PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()
add_test(NAME particle_lighting_check COMMAND particle_lighting_check)
