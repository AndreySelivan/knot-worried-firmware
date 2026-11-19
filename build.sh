#!/usr/bin/env bash
# Compile sketches with arduino-cli. Never uploads.
# Usage: ./build.sh [central|i2c_scan|all]   (default: all = central)
# Test builds of the central: YM_VERSION=3.1.1 [YM_EXTRA="-DYM_FORCE_SELFTEST_FAIL=1"] ./build.sh central
#   -> build/central-<version>/out (the normal build/central is left alone)
# Prototype build (debug serial commands, simulation): YM_PROTOTYPE=1 ./build.sh central -> build/central-proto/out
set -euo pipefail

CORE="esp32:esp32"
CORE_VERSION="3.3.12"

# ESP32-S3 module N16R8: 16 MB QIO flash, 8 MB octal (OPI) PSRAM.
# PartitionScheme=custom: the table comes from partitions.csv in the sketch folder.
# CDCOnBoot=cdc: Serial goes to the S3's built-in USB port (how the boards are connected).
FQBN="esp32:esp32:esp32s3:FlashSize=16M,FlashMode=qio,PSRAM=opi,PartitionScheme=custom,CDCOnBoot=cdc"

ROOT="$(cd "$(dirname "$0")" && pwd)"
PARTITIONS="$ROOT/partitions/yacht_16MB_ota_littlefs.csv"
# "custom" lifts the core's size limit to 16 MB, so check against our 3 MB OTA slot.
APP_SLOT_BYTES=$((0x300000))
TARGET="${1:-all}"

installed="$(arduino-cli core list | awk -v c="$CORE" '$1==c {print $2}')"
if [[ "$installed" != "$CORE_VERSION" ]]; then
  echo "ERROR: need $CORE@$CORE_VERSION, found '${installed:-none}'." >&2
  echo "Install: arduino-cli core install $CORE@$CORE_VERSION" >&2
  exit 1
fi

build() {
  local name="$1"
  local sketch="$ROOT/firmware/$name"
  if ! cmp -s "$PARTITIONS" "$sketch/partitions.csv"; then
    echo "ERROR: $sketch/partitions.csv is missing or differs from $PARTITIONS" >&2
    echo "Fix:   cp '$PARTITIONS' '$sketch/partitions.csv'" >&2
    exit 1
  fi
  local fqbn="$FQBN"
  local out="$name" props=() flags="${YM_EXTRA:-}"
  if [[ "$name" == "central" && -n "${YM_VERSION:-}" ]]; then
    out="central-$YM_VERSION"
    flags="-DYM_FW_VERSION=\"$YM_VERSION\" $flags"
  fi
  if [[ "$name" == "central" && "${YM_PROTOTYPE:-0}" == "1" ]]; then
    out="$out-proto"
    flags="-DYM_PROTOTYPE=1 $flags"
  fi
  if [[ -n "${flags// /}" ]]; then
    props=(--build-property "compiler.cpp.extra_flags=$flags")
  fi
  echo "=== $out ($fqbn)"
  local log="$ROOT/build/$out.log"
  mkdir -p "$ROOT/build"
  # --clean: warnings are only printed when a file is compiled, so never reuse objects.
  if ! arduino-cli compile \
    --fqbn "$fqbn" \
    --warnings all \
    --clean \
    --build-path "$ROOT/build/$out" \
    --output-dir "$ROOT/build/$out/out" \
    ${props[@]+"${props[@]}"} \
    "$sketch" >"$log" 2>&1; then
    cat "$log"
    echo "ERROR: $name failed to compile" >&2
    exit 1
  fi
  # Our code must build without warnings (core/library warnings are reported but allowed).
  local own; own=$(grep -E "^($ROOT/firmware/[^:]+):[0-9]+:[0-9]+: warning:" "$log" || true)
  grep -E "Sketch uses|Global variables" "$log" || true
  if [[ -n "$own" ]]; then
    grep -A3 -E "^$ROOT/firmware/[^:]+:[0-9]+:[0-9]+: warning:" "$log"
    echo "ERROR: $name has warnings in project code" >&2
    exit 1
  fi
  local other; other=$(grep -c "warning:" "$log" || true)
  echo "Warnings: 0 in project code, $other elsewhere"
  local bin="$ROOT/build/$out/out/$name.ino.bin"
  local size; size=$(wc -c < "$bin" | tr -d ' ')
  printf 'App image: %d bytes (%d%% of %d-byte OTA slot)\n' \
    "$size" $((size * 100 / APP_SLOT_BYTES)) "$APP_SLOT_BYTES"
  if (( size > APP_SLOT_BYTES )); then
    echo "ERROR: $name image does not fit the OTA slot." >&2
    exit 1
  fi
}

case "$TARGET" in
  central|i2c_scan) build "$TARGET" ;;
  all) build central ;;
  *) echo "Usage: $0 [central|i2c_scan|all]" >&2; exit 2 ;;
esac
