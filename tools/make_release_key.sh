#!/bin/bash
# Creates the OTA release signing key (EC P-256) and its encrypted backup. Run it yourself in a terminal:
#   bash tools/make_release_key.sh
# - The private key is written already encrypted (PKCS#8, AES-256-CBC, PBKDF2) to
#   ~/.ota-keys/release/ota_release_key.pem (folder 700, file 600). It never exists unencrypted on disk.
# - Passphrases are read with `read -s` (twice), passed to openssl through a pipe (-pass stdin) and never
#   printed, exported, written to files or put on a command line.
# - The backup ~/ota-key-backup/release-key.enc is the (already encrypted) key file, encrypted again with
#   openssl enc -aes-256-cbc -pbkdf2 and a backup passphrase; the script decrypts a copy and compares it.
# See docs/KEYS.md.
set -euo pipefail
set +x
umask 077

DIR="$HOME/.ota-keys/release"
KEY="$DIR/ota_release_key.pem"
PUB="$DIR/ota_release_pub.pem"
BACKUP="$HOME/ota-key-backup/release-key.enc"
ITER=600000
OPENSSL="$(command -v openssl)"
"$OPENSSL" version | grep -q '^OpenSSL [3-9]' || { echo "Need OpenSSL 3 or newer (found: $("$OPENSSL" version))" >&2; exit 1; }
[[ -t 0 ]] || { echo "Run this in a terminal: it asks for passphrases." >&2; exit 1; }
if [[ -e "$KEY" ]]; then echo "$KEY already exists; not overwriting." >&2; exit 1; fi
if [[ -e "$BACKUP" ]]; then echo "$BACKUP already exists; move it away first." >&2; exit 1; fi

ask() {  # ask <prompt> <variable name>: twice, at least 12 characters
  local a b
  while true; do
    read -r -s -p "$1: " a; echo
    read -r -s -p "Repeat: " b; echo
    if [[ "$a" != "$b" ]]; then echo "Different, try again."; continue; fi
    if (( ${#a} < 12 )); then echo "At least 12 characters, try again."; continue; fi
    printf -v "$2" '%s' "$a"
    a=; b=
    return
  done
}

TMPS=()
cleanup() {
  KEYPASS=; BACKPASS=
  for f in "${TMPS[@]:-}"; do [[ -n "$f" && -e "$f" ]] && rm -P -f "$f"; done
}
trap cleanup EXIT INT TERM

mkdir -p "$DIR" "$HOME/ota-key-backup"
chmod 700 "$HOME/.ota-keys" "$DIR"

echo "== Release key passphrase (needed for every release signature)"
KEYPASS=
ask "Key passphrase" KEYPASS
printf '%s\n' "$KEYPASS" | "$OPENSSL" genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 \
  -pkeyopt ec_param_enc:named_curve -aes-256-cbc -pass stdin -out "$KEY"
chmod 600 "$KEY"
head -1 "$KEY" | grep -q 'BEGIN ENCRYPTED PRIVATE KEY' || { echo "Key is not encrypted: removing" >&2; rm -P -f "$KEY"; exit 1; }
printf '%s\n' "$KEYPASS" | "$OPENSSL" pkey -in "$KEY" -passin stdin -pubout -out "$PUB"
chmod 644 "$PUB"
KEYPASS=
echo "Key: $KEY (encrypted, 600)"
echo "Public key: $PUB"

echo
echo "== Backup passphrase (for $BACKUP; may differ from the key passphrase)"
BACKPASS=
ask "Backup passphrase" BACKPASS
printf '%s\n' "$BACKPASS" | "$OPENSSL" enc -aes-256-cbc -pbkdf2 -iter "$ITER" -salt -in "$KEY" -out "$BACKUP" -pass stdin
chmod 600 "$BACKUP"
# Check: decrypt a copy of the backup into a temporary file next to the key, compare, delete both.
COPY="$(mktemp "$DIR/check.enc.XXXXXX")"; TMPS+=("$COPY")
OUT="$(mktemp "$DIR/check.pem.XXXXXX")"; TMPS+=("$OUT")
cp "$BACKUP" "$COPY"
printf '%s\n' "$BACKPASS" | "$OPENSSL" enc -d -aes-256-cbc -pbkdf2 -iter "$ITER" -in "$COPY" -out "$OUT" -pass stdin
BACKPASS=
if cmp -s "$OUT" "$KEY"; then echo "Backup check: decrypted copy equals the key file. OK"; else echo "Backup check FAILED" >&2; exit 1; fi
rm -P -f "$OUT" "$COPY"
echo "Backup: $BACKUP (600). Temporary files removed."
echo
echo "Done. For ota_keys.h: python3 tools/sign_firmware.py --key $PUB --public-key"
