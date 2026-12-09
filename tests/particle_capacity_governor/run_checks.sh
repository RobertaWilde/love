#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"
CXX_BIN="${CXX:-g++}"
OUT_DIR="${OUT_DIR:-/tmp/particle-capacity-governor}"
TEST_SOURCE="${SCRIPT_DIR}/test_particle_capacity_governor.cpp"
INCLUDE_DIR="${ROOT_DIR}/src/modules/graphics"
COMMON_FLAGS=(-std=c++17 -O2 -g -Wall -Wextra -Wpedantic -Werror -I"${INCLUDE_DIR}" -pthread)

mkdir -p "${OUT_DIR}"

"${CXX_BIN}" "${COMMON_FLAGS[@]}" "${TEST_SOURCE}" -o "${OUT_DIR}/particle_capacity_governor_test"
"${OUT_DIR}/particle_capacity_governor_test" --bench

"${CXX_BIN}" -std=c++17 -O1 -g -Wall -Wextra -Wpedantic -Werror \
  -I"${INCLUDE_DIR}" -fsanitize=address,undefined -fno-omit-frame-pointer \
  "${TEST_SOURCE}" -pthread -o "${OUT_DIR}/particle_capacity_governor_test_asan"
"${OUT_DIR}/particle_capacity_governor_test_asan"

"${CXX_BIN}" -std=c++17 -O1 -g -Wall -Wextra -Wpedantic -Werror \
  -I"${INCLUDE_DIR}" -fsanitize=thread -fno-omit-frame-pointer \
  "${TEST_SOURCE}" -pthread -o "${OUT_DIR}/particle_capacity_governor_test_tsan"
"${OUT_DIR}/particle_capacity_governor_test_tsan"

if [[ "${STRESS_SECONDS:-0}" != "0" ]]; then
  "${OUT_DIR}/particle_capacity_governor_test" --stress-seconds "${STRESS_SECONDS}"
fi

echo "particle capacity governor checks completed"
