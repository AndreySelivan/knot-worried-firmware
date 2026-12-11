#!/usr/bin/env bash
# Sign the current release build with the owner's release key. The key passphrase is asked in this terminal.
# Usage: tools/sign_release.sh VERSION [KEY_ID]
#   VERSION  must be the version of the build: build/central-VERSION/out (YM_VERSION=VERSION ./build.sh central)
#            if it exists, else build/central/out (./build.sh central)
#   KEY_ID   slot of the release key in the firmware that RECEIVES the file: 0 for boards on 3.4.1 and newer
#            (default), 1 only for a board still on 3.4.0 (docs/KEYS.md)
# Output: build/release-VERSION/yacht-monitor-VERSION.ymfw, checked with tools/verify_ymfw.py; prints the size and
# sha256 the server announces in "update". Then build/release-VERSION/yacht-monitor-VERSION.factory.bin from the same
# build (tools/make_factory.py: bootloader, partitions, boot_app0, application; write from 0x0, docs/DIY.md), with
# the application checked against the image inside the signed file. Last, the ELF and map of the build as
# build/release-VERSION/yacht-monitor-VERSION.elf / .map (the ELF checked against the image).
set -euo pipefail
# tools/release.sh may hand the key passphrase in YM_SIGN_PASSPHRASE: only the signing process gets it, not
# verify_ymfw.py, make_factory.py or anything else started here.
SIGN_PASS="${YM_SIGN_PASSPHRASE-}"
unset YM_SIGN_PASSPHRASE
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VER="${1:-}"
KEY_ID="${2:-0}"
KEY="${YM_RELEASE_KEY:-$HOME/.ota-keys/release/ota_release_key.pem}"
BIN="$ROOT/build/central/out/central.ino.bin"
die() { echo "ERROR: $*" >&2; exit 1; }

[[ "$VER" =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[A-Za-z0-9.]+)?$ ]] || die "usage: tools/sign_release.sh VERSION [KEY_ID], e.g. 3.5.0"
[[ "$KEY_ID" == 0 || "$KEY_ID" == 1 ]] || die "KEY_ID must be 0 or 1"
[[ -f "$KEY" ]] || die "release key not found: $KEY"
# A test build made with YM_VERSION=<VERSION> ./build.sh central lives in build/central-<VERSION>/out.
[[ -f "$ROOT/build/central-$VER/out/central.ino.bin" ]] && BIN="$ROOT/build/central-$VER/out/central.ino.bin"
[[ -f "$BIN" ]] || die "no build: run ./build.sh central first"
echo "Image: ${BIN#$ROOT/}"
LC_ALL=C grep -a -q -F "\"version\":\"$VER\",\"state\":\"" "$BIN" ||
  die "${BIN#$ROOT/} is not version $VER (app_config.h YM_FW_VERSION, then ./build.sh central)"
OUT_DIR="$ROOT/build/release-$VER"
OUT="$OUT_DIR/yacht-monitor-$VER.ymfw"
[[ ! -e "$OUT" ]] || die "$OUT exists; it is not overwritten (move it away first)"
mkdir -p "$OUT_DIR"

echo "Signing $VER with $KEY, key slot $KEY_ID"
if [[ -n "$SIGN_PASS" ]]; then
  YM_SIGN_PASSPHRASE="$SIGN_PASS" python3 "$ROOT/tools/sign_firmware.py" --key "$KEY" --key-id "$KEY_ID" --version "$VER" "$BIN" -o "$OUT" ||
    { unset SIGN_PASS; die "signing failed"; }
else
  python3 "$ROOT/tools/sign_firmware.py" --key "$KEY" --key-id "$KEY_ID" --version "$VER" "$BIN" -o "$OUT"
fi
unset SIGN_PASS
KEYS=("--keys" "$ROOT/firmware/central/src/app/ota_keys.h")
if [[ "$KEY_ID" == 1 ]]; then  # slot 1 holds the release key only in 3.4.0: check against that key table
  KT="$(mktemp)"
  trap 'rm -f "$KT"' EXIT
  cp "${YM_VERIFY_KEYS:?set YM_VERIFY_KEYS to the ota_keys.h of the firmware that receives the file}" "$KT"
  KEYS=("--keys" "$KT")
fi
if ! python3 "$ROOT/tools/verify_ymfw.py" "$OUT" --version "$VER" "${KEYS[@]}"; then
  mv "$OUT" "$OUT.bad"
  die "the signed file does not verify (moved to $OUT.bad)"
fi
echo "Done: $OUT"
python3 "$ROOT/tools/make_factory.py" "$VER" --build "$(dirname "$BIN")" --ymfw "$OUT" ||
  die "factory image not made (the signed file is fine)"
# ELF and map of this exact image, to decode backtraces and core dumps from boards on this version (a later build
# overwrites build/central). The image keeps the SHA-256 of its ELF in the app descriptor: checked before copying.
ELF="$(dirname "$BIN")/central.ino.elf"
MAP="$(dirname "$BIN")/central.ino.map"
[[ -f "$ELF" && -f "$MAP" ]] || die "no ELF/map next to ${BIN#$ROOT/} (the signed file is fine)"
python3 -I - "$BIN" "$ELF" <<'PY' || die "the ELF is not the one of the signed image (the signed file is fine)"
import hashlib, sys
img, elf = (open(p, 'rb').read() for p in sys.argv[1:3])
desc = img[32:]  # 24-byte image header + 8-byte segment header, then esp_app_desc_t
ok = int.from_bytes(desc[:4], 'little') == 0xABCD5432 and desc[144:176] == hashlib.sha256(elf).digest()
sys.exit(0 if ok else 1)
PY
for ext in elf map; do
  [[ ! -e "$OUT_DIR/yacht-monitor-$VER.$ext" ]] || die "$OUT_DIR/yacht-monitor-$VER.$ext exists; it is not overwritten"
done
cp -p "$ELF" "$OUT_DIR/yacht-monitor-$VER.elf"
cp -p "$MAP" "$OUT_DIR/yacht-monitor-$VER.map"
echo "Kept for decoding: ${OUT_DIR#$ROOT/}/yacht-monitor-$VER.elf and .map (ELF sha256 matches the image)"
