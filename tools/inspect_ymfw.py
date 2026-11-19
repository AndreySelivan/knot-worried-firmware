#!/usr/bin/env python3
"""Print the manifest of a Yacht Monitor update file (.ymfw) and check its structure and SHA-256.

Usage: tools/inspect_ymfw.py FILE [--json]
For the server: no key is needed and the signature is NOT checked (only the central can do that). Checks the same
structure the central checks before and while writing (docs/YMFW_FORMAT.md): magic, format, project, key slot,
image size limits, file length = 160 + size, SHA-256 of the image, ESP32 image byte and app descriptor.
Exit code 0 if every check passes, 1 otherwise. Stdlib only.
"""
import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path

MANIFEST = 160
SIGNED = 96
FORMAT = 1
PROJECT = "ym-central"
MIN_IMAGE = 1024
MAX_IMAGE = 0x300000           # OTA slot app0/app1 (partitions/yacht_16MB_ota_littlefs.csv)
APP_DESC_MAGIC = 0xABCD5432    # ESP_APP_DESC_MAGIC_WORD
APP_PROJECT = "arduino-lib-builder"  # esp_app_desc_t.project_name of current builds (Arduino-ESP32 3.3.12)


def cstr(b):
    return b.split(b"\0")[0].decode("ascii", errors="replace")


def inspect(data):
    r = {"file_size": len(data), "file_sha256": hashlib.sha256(data).hexdigest(), "errors": [], "notes": []}
    err, note = r["errors"].append, r["notes"].append
    if len(data) < MANIFEST:
        err(f"shorter than the {MANIFEST}-byte manifest")
        return r
    h = data[:MANIFEST]
    img = data[MANIFEST:]
    r.update({
        "magic": h[0:4].decode("ascii", errors="replace"),
        "format": h[4],
        "key_id": h[5],
        "flags": h[6],
        "allow_downgrade": bool(h[6] & 1),
        "project": cstr(h[8:24]),
        "version": cstr(h[24:40]),
        "size": struct.unpack_from("<I", h, 40)[0],
        "min_hw": struct.unpack_from("<H", h, 44)[0],
        "sha256": h[48:80].hex(),
        "signature": h[96:160].hex(),
        "image_bytes": len(img),
        "image_sha256": hashlib.sha256(img).hexdigest(),
    })
    if h[0:4] != b"YMFW":
        err("magic is not 'YMFW'")
    if h[4] != FORMAT:
        err(f"format {h[4]}, expected {FORMAT}")
    if r["project"] != PROJECT:
        err(f"project '{r['project']}', expected '{PROJECT}'")
    if h[5] > 1:
        err(f"key_id {h[5]}, must be 0 or 1")
    if not r["version"]:
        err("version is empty")
    if not MIN_IMAGE <= r["size"] <= MAX_IMAGE:
        err(f"size {r['size']} outside {MIN_IMAGE}..{MAX_IMAGE}")
    if len(img) != r["size"]:
        err(f"image is {len(img)} bytes, manifest size says {r['size']} (file must be {MANIFEST} + size)")
    if r["image_sha256"] != r["sha256"]:
        err("SHA-256 of the image differs from the manifest")
    if h[6] & ~1:
        note(f"unknown flag bits 0x{h[6] & ~1:02x} (ignored by the central)")
    if h[7] or h[46:48] != b"\0\0" or any(h[80:96]):
        note("reserved bytes 7, 46-47 or 80-95 are not zero (ignored by the central, covered by the signature)")
    if r["min_hw"]:
        note("min_hw is not 0 (the central does not check it)")
    if all(b == 0 for b in h[96:160]):
        err("signature field is all zeros (not signed)")
    # ESP32 application image: what the central checks in the first 112 bytes of the image.
    if len(img) >= 112:
        r["image_magic"] = f"0x{img[0]:02X}"
        r["app_desc_magic"] = f"0x{struct.unpack_from('<I', img, 32)[0]:08X}"
        r["app_desc_version"] = cstr(img[48:80])
        r["app_desc_project"] = cstr(img[80:112])
        if img[0] != 0xE9:
            err("image does not start with 0xE9 (not an ESP32 application image)")
        if struct.unpack_from("<I", img, 32)[0] != APP_DESC_MAGIC:
            err("no ESP-IDF app descriptor at image offset 32")
        if r["app_desc_project"] != APP_PROJECT:
            note(f"app descriptor project '{r['app_desc_project']}' differs from current builds ('{APP_PROJECT}');"
                 " the central compares it with its own")
    else:
        err("image shorter than 112 bytes (no app descriptor)")
    return r


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file", type=Path)
    ap.add_argument("--json", action="store_true", help="print the result as JSON")
    a = ap.parse_args()
    r = inspect(a.file.read_bytes())
    if a.json:
        print(json.dumps(r, indent=2))
    else:
        keys = ["file_size", "file_sha256", "magic", "format", "key_id", "flags", "allow_downgrade", "project",
                "version", "size", "min_hw", "sha256", "image_bytes", "image_sha256", "image_magic",
                "app_desc_magic", "app_desc_version", "app_desc_project"]
        for k in keys:
            if k in r:
                print(f"{k:18} {r[k]}")
        print(f"{'signature':18} {r.get('signature', '')[:32]}... (not checked: needs the public key)")
        for n in r["notes"]:
            print("note: " + n)
        for e in r["errors"]:
            print("ERROR: " + e)
        print("structure and SHA-256: " + ("OK" if not r["errors"] else "FAILED"))
    sys.exit(1 if r["errors"] else 0)


if __name__ == "__main__":
    main()
