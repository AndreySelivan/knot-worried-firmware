#!/usr/bin/env bash
# Build and run host unit tests for the portable firmware core.
# Usage: tests/host/run.sh [name-filter]
#   YM_TEST_OUT=<dir>: build the test binary there instead of build/host-tests (tools/release.sh uses a temp dir)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SRC="$ROOT/firmware/central/src"
OUT="${YM_TEST_OUT:-$ROOT/build/host-tests}"
mkdir -p "$OUT"
CORE=( "$SRC"/core/*.cpp )
c++ -std=c++17 -O1 -g -DYM_HOST_TEST -Wall -Wextra -Wpedantic -Wshadow -Werror \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I "$SRC" -I "$ROOT/tests/host" \
  "$ROOT"/tests/host/*.cpp "${CORE[@]}" -o "$OUT/tests"
"$OUT/tests" "$@"
