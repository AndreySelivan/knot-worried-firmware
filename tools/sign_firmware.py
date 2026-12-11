#!/usr/bin/env python3
"""Sign a central firmware image for upload on the page (FIRMWARE_ARCHITECTURE.md section 13).

Usage:
  tools/sign_firmware.py --key PATH --key-id SLOT --version 3.4.1 firmware.bin -o firmware.ymfw [--allow-downgrade]
  tools/sign_firmware.py --key PATH --public-key      # prints the public key as a C array for ota_keys.h
                                                      # (PATH may also be a public key PEM)

--key-id is the slot of ota_keys.h that holds the matching public key IN THE FIRMWARE THAT RECEIVES THE FILE
(docs/KEYS.md). The private key (EC P-256, PEM) is read only from the path given; it is never printed or copied.
A passphrase-protected key asks for the passphrase on the terminal (getpass), unless tools/release.sh handed it in
the environment variable YM_SIGN_PASSPHRASE of this process (from the macOS Keychain or a hidden prompt): it is
removed from the environment at start, so openssl and other children never see it. It goes to openssl through a pipe
(-passin fd:N), never through arguments or files. Keep keys outside the repository.
Signing uses the `openssl` command line tool (stdlib only otherwise).
Output file: 160-byte manifest (96 signed bytes + ECDSA r||s) followed by the image.
"""
import argparse
import getpass
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

MAGIC = b"YMFW"
FORMAT = 1
PROJECT = b"ym-central"
FLAG_DOWNGRADE = 0x01


def der_int(b, i):
    if b[i] != 0x02:
        raise ValueError("bad DER integer")
    n = b[i + 1]
    v = int.from_bytes(b[i + 2:i + 2 + n], "big")
    return v, i + 2 + n


def der_sig_to_raw(der):
    """ECDSA-Sig-Value ::= SEQUENCE { r INTEGER, s INTEGER } -> r||s, 32 bytes each."""
    if der[0] != 0x30:
        raise ValueError("bad DER signature")
    i = 2 if der[1] < 0x80 else 3
    r, i = der_int(der, i)
    s, _ = der_int(der, i)
    return r.to_bytes(32, "big") + s.to_bytes(32, "big")


_passphrase = None  # bytearray, asked once per run for an encrypted key


def key_kind(key):
    head = key.read_bytes()[:4096]
    if b"BEGIN PUBLIC KEY" in head:
        return "public"
    if b"ENCRYPTED" in head:
        return "encrypted"
    return "plain"


def openssl(args, data=None, key=None):
    """Runs openssl; for an encrypted key the passphrase goes through a pipe (-passin fd:N)."""
    global _passphrase
    fds = ()
    r = w = None
    if key is not None and key_kind(key) == "encrypted":
        if _passphrase is None:
            _passphrase = bytearray(getpass.getpass(f"Passphrase for {key.name}: ").encode())
        r, w = os.pipe()
        os.write(w, bytes(_passphrase) + b"\n")
        os.close(w)
        args = args[:1] + ["-passin", f"fd:{r}"] + args[1:]  # before file operands (dgst)
        fds = (r,)
    try:
        p = subprocess.run(["openssl"] + args, input=data, capture_output=True, pass_fds=fds)
    finally:
        if r is not None:
            os.close(r)
    if p.returncode != 0:
        sys.exit("openssl failed: " + p.stderr.decode(errors="replace").strip())
    return p.stdout


def public_key_xy(key):
    if key_kind(key) == "public":
        der = openssl(["pkey", "-pubin", "-in", str(key), "-outform", "DER"])
    else:
        der = openssl(["pkey", "-in", str(key), "-pubout", "-outform", "DER"], key=key)
    point = der[-65:]
    if point[0] != 0x04:
        sys.exit("unexpected public key format (need P-256)")
    return point[1:]


def take_env_passphrase():
    """YM_SIGN_PASSPHRASE from tools/release.sh: taken once and removed from the environment (os.environ.pop
    also unsets it for the processes started later)."""
    global _passphrase
    v = os.environ.pop("YM_SIGN_PASSPHRASE", None)
    if v:
        _passphrase = bytearray(v.encode())


def main():
    take_env_passphrase()
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--key", required=True, type=Path, help="EC P-256 private key (PEM), outside the repository")
    ap.add_argument("--public-key", action="store_true", help="print the public key for ota_keys.h and exit")
    ap.add_argument("--version", help="firmware version, e.g. 3.1.1 (max 16 characters)")
    ap.add_argument("--key-id", type=int, required=False, choices=[0, 1],
                    help="slot of the public key in the receiving firmware (required for signing)")
    ap.add_argument("--allow-downgrade", action="store_true", help="allow installing over a newer version")
    ap.add_argument("image", nargs="?", type=Path, help="firmware .bin from build/central/out")
    ap.add_argument("-o", "--output", type=Path, help="output .ymfw file")
    a = ap.parse_args()

    if not a.key.is_file():
        sys.exit(f"key not found: {a.key}")
    repo = Path(__file__).resolve().parent.parent
    if repo in a.key.resolve().parents:
        sys.exit("refusing to use a private key stored inside the repository")

    if a.public_key:
        xy = public_key_xy(a.key)
        print("// " + hashlib.sha256(xy).hexdigest()[:16] + " (first 8 bytes of SHA-256 of X||Y)")
        print("{" + ", ".join(f"0x{b:02X}" for b in xy) + "}")
        return

    if not a.version or not a.image or not a.output or a.key_id is None:
        sys.exit("--key-id, --version, image and -o are required for signing")
    if key_kind(a.key) == "public":
        sys.exit("signing needs the private key, not the public one")
    if len(a.version.encode()) > 16:
        sys.exit("version longer than 16 characters")
    img = a.image.read_bytes()
    if not img or img[0] != 0xE9:
        sys.exit("not an ESP32 application image (first byte must be 0xE9)")

    signed = bytearray(96)
    signed[0:4] = MAGIC
    signed[4] = FORMAT
    signed[5] = a.key_id
    signed[6] = FLAG_DOWNGRADE if a.allow_downgrade else 0
    signed[8:8 + len(PROJECT)] = PROJECT
    v = a.version.encode()
    signed[24:24 + len(v)] = v
    struct.pack_into("<IH", signed, 40, len(img), 0)
    signed[48:80] = hashlib.sha256(img).digest()

    with tempfile.NamedTemporaryFile() as f:
        f.write(signed)
        f.flush()
        der = openssl(["dgst", "-sha256", "-sign", str(a.key), f.name], key=a.key)
    if _passphrase is not None:
        for i in range(len(_passphrase)):
            _passphrase[i] = 0
    sig = der_sig_to_raw(der)
    a.output.write_bytes(bytes(signed) + sig + img)
    print(f"{a.output}: version {a.version}, key slot {a.key_id}, image {len(img)} bytes, "
          f"sha256 {hashlib.sha256(img).hexdigest()[:16]}...")


if __name__ == "__main__":
    main()
