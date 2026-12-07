#!/usr/bin/env bash
# Build and run the ParticleLighting boundary + performance verification.
#
# The check compiles the real engine core
# (src/modules/graphics/ParticleLighting.cpp) with no SDL2/love dependencies.
# It covers: no lights, light count over the cap, culled particles, zero
# attenuation, normal/Lambert math, batch merge, error evaluation and the
# 10k-particle / 2 ms budget.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
CORE_DIR="${ROOT}/src/modules/graphics"
BUILD_DIR="${SCRIPT_DIR}/build"
REPORT_DIR="${ROOT}/testing/output"
REPORT="${REPORT_DIR}/particle_lighting_report.txt"

mkdir -p "${BUILD_DIR}" "${REPORT_DIR}"

CXX="${CXX:-g++}"
CXXFLAGS_STD="-std=c++17"
WARN_FLAGS="-Wall -Wextra -Wpedantic"

OPTIMIZED_BIN="${BUILD_DIR}/particle_lighting_check"
ASAN_BIN="${BUILD_DIR}/particle_lighting_check_asan"

{
	echo "ParticleLighting verification report"
	echo "date: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
	echo "host: $(uname -a)"
	echo "cpu cores: $(nproc 2>/dev/null || echo unknown)"
	echo "compiler: $(${CXX} --version | head -1)"
	echo "root: ${ROOT}"
	echo
} | tee "${REPORT}"

echo "== building optimized check =="
"${CXX}" ${CXXFLAGS_STD} -O2 ${WARN_FLAGS} -I"${CORE_DIR}" \
	"${SCRIPT_DIR}/test_particle_lighting.cpp" \
	"${CORE_DIR}/ParticleLighting.cpp" \
	-o "${OPTIMIZED_BIN}"

echo "== running optimized check (includes 2 ms budget gate) =="
set +e
"${OPTIMIZED_BIN}" 2>&1 | tee -a "${REPORT}"
OPTIMIZED_EXIT=${PIPESTATUS[0]}
set -e

echo
echo "== building AddressSanitizer + UndefinedBehaviorSanitizer check =="
"${CXX}" ${CXXFLAGS_STD} -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
	-I"${CORE_DIR}" \
	"${SCRIPT_DIR}/test_particle_lighting.cpp" \
	"${CORE_DIR}/ParticleLighting.cpp" \
	-o "${ASAN_BIN}"

echo "== running sanitizer check (perf gate skipped under instrumentation) =="
set +e
ASAN_OPTIONS=detect_leaks=1 "${ASAN_BIN}" --skip-perf-gate 2>&1 | tee -a "${REPORT}"
ASAN_EXIT=${PIPESTATUS[0]}
set -e

echo
echo "report written to ${REPORT}"

if [[ ${OPTIMIZED_EXIT} -ne 0 || ${ASAN_EXIT} -ne 0 ]]; then
	echo "ParticleLighting checks FAILED (optimized=${OPTIMIZED_EXIT}, asan=${ASAN_EXIT})" >&2
	exit 1
fi

echo "ParticleLighting checks PASSED"

echo
echo "== CMake target + CTest =="
CMAKE_BUILD_DIR="${BUILD_DIR}-cmake"
{
	echo
	echo "## CMake/CTest (standalone registered target)"
	cmake -S "${SCRIPT_DIR}" -B "${CMAKE_BUILD_DIR}" -G "${CMAKE_GENERATOR:-Ninja}" -DCMAKE_BUILD_TYPE=Release
	cmake --build "${CMAKE_BUILD_DIR}"
	ctest --test-dir "${CMAKE_BUILD_DIR}" --output-on-failure
} 2>&1 | tee -a "${REPORT}"
CMAKE_EXIT=${PIPESTATUS[0]}

if [[ ${CMAKE_EXIT} -ne 0 ]]; then
	echo "ParticleLighting CMake check FAILED (exit=${CMAKE_EXIT})" >&2
	exit 1
fi

echo "ParticleLighting CMake/CTest PASSED"
