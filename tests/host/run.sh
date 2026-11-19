#!/usr/bin/env bash
# Build and run host unit tests for the portable firmware core.
# Usage: tests/host/run.sh [name-filter]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SRC="$ROOT/firmware/central/src"
OUT="$ROOT/build/host-tests"
mkdir -p "$OUT"
CORE=( "$SRC"/core/*.cpp )
c++ -std=c++17 -O1 -g -DYM_HOST_TEST -Wall -Wextra -Wpedantic -Wshadow -Werror \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I "$SRC" -I "$ROOT/tests/host" \
  "$ROOT"/tests/host/*.cpp "${CORE[@]}" -o "$OUT/tests"
"$OUT/tests" "$@"
