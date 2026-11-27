# Firmware signing keys

How firmware updates are signed and checked. Firmware 3.5.10. File format: `docs/YMFW_FORMAT.md`; how the unit
checks a file: `docs/FIRMWARE_ARCHITECTURE.md`, section 13; decisions D54, D64, D88, D94 in `docs/DESIGN_NOTES.md`.

## The scheme

- An update file (`.ymfw`) is a 160-byte manifest followed by the firmware image. The manifest holds the project
  name, version, image size, image SHA-256, flags, the key slot number (`key_id`) and an **ECDSA P-256** signature.
- The firmware carries **two public key slots** (`firmware/central/src/app/ota_keys.h`, 64 bytes X‖Y each, all zero =
  empty). `key_id` in the file says which slot of the **receiving** firmware checks the signature.
- The unit checks the signature from the first 160 bytes **before anything is written to flash**, computes SHA-256
  while writing, checks the image, and only then switches to it. The new firmware must pass a self-test (and, for an
  update from the server, reach the server) or the unit goes back to the previous version.
- The version must be higher than the installed one unless the signed manifest has the "allow downgrade" flag.
- The official firmware has the project's release key in slot 0 and an empty slot 1 (kept for the next key change).
  Key fingerprint (first 8 bytes of SHA-256 of X‖Y): `6dba6689ecd4de3a`. An older development key
  (`52093498ecd77ffb`) is no longer trusted since 3.4.1.
- The release private key is kept offline, encrypted with a passphrase (PKCS#8, AES-256-CBC, PBKDF2), with an
  encrypted backup. It is never stored in this repository; the server does not sign files and does not have the key.

## Your own key

```sh
bash tools/make_release_key.sh
```

creates an encrypted EC P-256 key (default folder `~/.ota-keys/release/`, mode 700/600) and an encrypted backup
(default `~/ota-key-backup/release-key.enc`). Passphrases are read from the terminal and passed to `openssl` through
a pipe; they are never printed, stored or put on a command line. Edit the two paths at the top of the script if you
want other places. Keep the key **outside** the repository: `.gitignore` excludes `*.pem`, `*.key`, `*.der`, `*.enc`,
and `tools/sign_firmware.py` refuses a key inside the repository.

Put its public key into the firmware:

```sh
python3 tools/sign_firmware.py --key ~/.ota-keys/release/ota_release_pub.pem --public-key
```

prints a C array: paste it into slot 0 of `ota_keys.h` (and clear slot 1 unless you want to keep a second key),
build, and install that build once over USB (`README.md`). A board only trusts keys built into the firmware it runs.

## Signing

```sh
./build.sh central
python3 tools/sign_firmware.py --key ~/.ota-keys/release/ota_release_key.pem --key-id 0 --version 3.5.8 \
  build/central/out/central.ino.bin -o knot-worried-3.5.8.ymfw
python3 tools/verify_ymfw.py knot-worried-3.5.8.ymfw --version 3.5.8
```

- `--key-id` is required: the slot of your public key in the firmware that receives the file.
- `--allow-downgrade` sets the downgrade flag; use it only on purpose.
- `tools/sign_release.sh VERSION [KEY_ID]` does the same for the current build and writes
  `build/release-VERSION/yacht-monitor-VERSION.ymfw` plus a factory image for a first install from address 0x0
  (`tools/make_factory.py`; it expects the core in the default macOS Arduino folder). The key path is taken from
  `YM_RELEASE_KEY` (default `~/.ota-keys/release/ota_release_key.pem`). For `KEY_ID` 1 also set `YM_VERIFY_KEYS` to
  the `ota_keys.h` of the firmware that will receive the file.
- Do not rebuild between building and signing: every build differs (the ELF hash inside the image).
- Upload the file on the unit's **Update** screen or with
  `curl -H 'X-YM-Page: 1' -F file=@knot-worried-3.5.8.ymfw http://<unit IP>/api/ota`
  (the unit accepts changes only with this header and only when addressed by its IP).
- `tools/inspect_ymfw.py FILE` prints and checks the manifest and the image without checking the signature.

## Changing a key

Two releases, so boards never lose the ability to update:

1. Create the new key.
2. **Release N:** old key in its slot, new key in the free slot; sign with the **old** key. Update every board.
3. **Release N+1:** new key in slot 0, the other slot empty; sign with the **new** key, `--key-id` = its slot in
   release N. Update every board.
4. Check that a file signed with the old key is now rejected.
5. Destroy the old private key only when every board runs N+1.

A board that skipped release N does not know the new key: update it to N first.

## Losing a key

| Case | What to do |
|---|---|
| Key file lost, backup and passphrases known | Restore the key from the backup. Nothing to reflash. |
| Passphrase forgotten, or key and backups lost | No more signed updates with it. Make a new key, build with it in slot 0 and install **over USB** on every board (USB keeps settings, networks, the device key and the log). |
| Key may have leaked | Treat it as compromised: release a key change at once while you still control it; if you cannot sign any more, reflash over USB as above. |
