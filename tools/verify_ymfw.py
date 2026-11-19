#!/usr/bin/env python3
"""Check a signed update file (.ymfw) the way the central does, with the public keys from ota_keys.h.

Usage: tools/verify_ymfw.py file.ymfw [--keys firmware/central/src/app/ota_keys.h] [--version 3.5.0]
Checks the manifest layout (docs/FIRMWARE_ARCHITECTURE.md section 13), project, image length, image SHA-256,
the ESP32 image byte and the ECDSA P-256 signature (openssl) with the key slot named in the file. Prints size and
SHA-256 of the whole file (what the server announces). Exit code 0 only if everything matches. No private key.
"""
import argparse
import base64
import hashlib
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

SPKI = bytes.fromhex("3059301306072a8648ce3d020106082a8648ce3d030107034200") + b"\x04"


def der_int(b):
    b = b.lstrip(b"\0") or b"\0"
    if b[0] & 0x80:
        b = b"\0" + b
    return b"\x02" + bytes([len(b)]) + b


def keys_from(path):
    src = Path(path).read_text()
    body = src[src.index("kOtaKeys"):]
    return [bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", s)) for s in re.findall(r"\{([^{}]*)\}", body)]


def main():
    repo = Path(__file__).resolve().parent.parent
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file", type=Path)
    ap.add_argument("--keys", type=Path, default=repo / "firmware/central/src/app/ota_keys.h")
    ap.add_argument("--version", help="expected version in the manifest")
    a = ap.parse_args()

    d = a.file.read_bytes()
    hdr, sig, img = d[:96], d[96:160], d[160:]
    problems = []
    if len(d) < 160 + 1024 or hdr[:4] != b"YMFW" or hdr[4] != 1:
        sys.exit("not a Yacht Monitor update file (format 1)")
    slot, flags = hdr[5], hdr[6]
    project = hdr[8:24].rstrip(b"\0").decode(errors="replace")
    version = hdr[24:40].rstrip(b"\0").decode(errors="replace")
    size = struct.unpack_from("<I", hdr, 40)[0]
    if project != "ym-central":
        problems.append(f"project '{project}'")
    if a.version and version != a.version:
        problems.append(f"version {version}, expected {a.version}")
    if size != len(img):
        problems.append(f"image length {len(img)}, manifest says {size}")
    if hdr[48:80] != hashlib.sha256(img).digest():
        problems.append("image SHA-256 differs from the manifest")
    if img[:1] != b"\xe9":
        problems.append("not an ESP32 application image")
    keys = keys_from(a.keys)
    key = keys[slot] if slot < len(keys) else b""
    if len(key) != 64:
        problems.append(f"key slot {slot} is empty in {a.keys.name}")
    else:
        seq = der_int(sig[:32]) + der_int(sig[32:])
        pem = "-----BEGIN PUBLIC KEY-----\n" + base64.encodebytes(SPKI + key).decode() + "-----END PUBLIC KEY-----\n"
        with tempfile.TemporaryDirectory() as t:
            Path(t, "k.pem").write_text(pem)
            Path(t, "s.der").write_bytes(b"\x30" + bytes([len(seq)]) + seq)
            Path(t, "h").write_bytes(hdr)
            r = subprocess.run(["openssl", "dgst", "-sha256", "-verify", f"{t}/k.pem", "-signature", f"{t}/s.der",
                                f"{t}/h"], capture_output=True, text=True)
        if r.returncode != 0:
            problems.append(f"signature does not match key slot {slot}")
    print(f"{a.file.name}: version {version}, key slot {slot}, downgrade {'yes' if flags & 1 else 'no'}, "
          f"image {len(img)} bytes")
    print(f"file size {len(d)} bytes, file sha256 {hashlib.sha256(d).hexdigest()}")
    if problems:
        sys.exit("FAILED: " + "; ".join(problems))
    print("OK: signature, project, length and SHA-256 match")


if __name__ == "__main__":
    main()
