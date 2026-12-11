#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"
CXX_BIN="${CXX:-g++}"
OUT_DIR="${OUT_DIR:-/tmp/adaptive-effect-quality-governor}"
TEST_SOURCE="${SCRIPT_DIR}/test_adaptive_effect_quality.cpp"
INCLUDE_DIR="${ROOT_DIR}/src/modules/graphics"
COMMON_FLAGS=(-std=c++17 -O2 -g -Wall -Wextra -Wpedantic -Werror -I"${INCLUDE_DIR}")

mkdir -p "${OUT_DIR}"

"${CXX_BIN}" "${COMMON_FLAGS[@]}" "${TEST_SOURCE}" -o "${OUT_DIR}/adaptive_effect_quality_test"
"${OUT_DIR}/adaptive_effect_quality_test"
"${OUT_DIR}/adaptive_effect_quality_test" --bench

cmake -S "${SCRIPT_DIR}" -B "${OUT_DIR}/cmake" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "${OUT_DIR}/cmake" --parallel 4 >/dev/null
"${OUT_DIR}/cmake/adaptive_effect_quality_test" --quick

UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
"${CXX_BIN}" -std=c++17 -O1 -g -Wall -Wextra -Wpedantic -Werror \
  -I"${INCLUDE_DIR}" -fsanitize=address,undefined -fno-omit-frame-pointer \
  "${TEST_SOURCE}" -o "${OUT_DIR}/adaptive_effect_quality_test_asan"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  "${OUT_DIR}/adaptive_effect_quality_test_asan" --quick

TSAN_OPTIONS=halt_on_error=1 \
"${CXX_BIN}" -std=c++17 -O1 -g -Wall -Wextra -Wpedantic -Werror \
  -I"${INCLUDE_DIR}" -fsanitize=thread -fno-omit-frame-pointer \
  "${TEST_SOURCE}" -o "${OUT_DIR}/adaptive_effect_quality_test_tsan"
TSAN_OPTIONS=halt_on_error=1 "${OUT_DIR}/adaptive_effect_quality_test_tsan" --quick

echo "adaptive effect quality checks completed"
