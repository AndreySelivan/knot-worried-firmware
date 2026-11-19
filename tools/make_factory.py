#!/usr/bin/env python3
"""Factory image for a first install from address 0x0 (browser installer, esptool) - stdlib only.

Usage: tools/make_factory.py VERSION [--out-dir DIR] [--build DIR] [--ymfw FILE] [--app-from-ymfw | --no-ymfw]

Takes the Arduino build that the signed .ymfw was made from (build/central-VERSION/out if it exists, else
build/central/out; the same choice as tools/sign_release.sh) and writes yacht-monitor-VERSION.factory.bin:

    0x0000   bootloader   (central.ino.bootloader.bin)
    0x8000   partitions   (central.ino.partitions.bin)
    0xe000   boot_app0    (otadata: boot from app0)
    0x10000  application  (central.ino.bin)

It is central.ino.merged.bin (arduino-cli --output-dir) cut after the application: the 16 MB merged file only
adds 0xFF up to the end of the flash. Checks, any failure = no output file:
  - each part sits in the merged file byte for byte, boot_app0 equals the core's boot_app0.bin;
  - the application is version VERSION;
  - the application equals the image inside build/release-VERSION/yacht-monitor-VERSION.ymfw (bytes 160..end)
    and the manifest's sha256 and size match it (--no-ymfw skips this: unsigned test images only).
--app-from-ymfw: for versions signed before this script existed (their build is gone; a rebuild differs in the
ELF hash inside the image): the application is the image from the signed file itself; bootloader, partitions and
boot_app0 come from the given build - they depend only on the core version, the board options and the partition
table, which have not changed (build.sh pins core 3.3.12).
Output defaults to build/release-VERSION/. Prints the size and sha256 of the factory file.
"""
import argparse
import hashlib
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CORE_BOOT_APP0 = os.path.expanduser(
    "~/Library/Arduino15/packages/esp32/hardware/esp32/3.3.12/tools/partitions/boot_app0.bin")
APP_OFFSET, BOOTLOADER_OFFSET, PARTITIONS_OFFSET, OTADATA_OFFSET = 0x10000, 0x0, 0x8000, 0xE000
APP_SLOT = 0x300000
MANIFEST = 160


def die(msg):
    print("ERROR: " + msg, file=sys.stderr)
    sys.exit(1)


def read(path):
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError as e:
        die("cannot read %s: %s" % (path, e.strerror))


def main():
    ap = argparse.ArgumentParser(description="Factory image (write from 0x0) for a release build.")
    ap.add_argument("version")
    ap.add_argument("--build", help="Arduino output dir (default: as tools/sign_release.sh)")
    ap.add_argument("--ymfw", help="signed file (default: build/release-VERSION/yacht-monitor-VERSION.ymfw)")
    ap.add_argument("--no-ymfw", action="store_true", help="no signed file to compare with (test images only)")
    ap.add_argument("--app-from-ymfw", action="store_true", help="application = image inside the signed file")
    ap.add_argument("--out-dir", help="default: build/release-VERSION")
    a = ap.parse_args()
    ver = a.version
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(-[A-Za-z0-9.]+)?", ver):
        die("bad version: " + ver)

    build = a.build
    if not build:
        build = os.path.join(ROOT, "build", "central-" + ver, "out")
        if not os.path.isfile(os.path.join(build, "central.ino.bin")):
            build = os.path.join(ROOT, "build", "central", "out")
    app = read(os.path.join(build, "central.ino.bin"))
    boot = read(os.path.join(build, "central.ino.bootloader.bin"))
    parts = read(os.path.join(build, "central.ino.partitions.bin"))
    merged = read(os.path.join(build, "central.ino.merged.bin"))
    boot_app0 = read(CORE_BOOT_APP0)

    if a.app_from_ymfw and a.no_ymfw:
        die("--app-from-ymfw needs the signed file")
    if not a.app_from_ymfw and ('"version":"%s","state":"' % ver).encode() not in app:
        die("%s is not version %s" % (os.path.relpath(build, ROOT), ver))
    if not app or app[0] != 0xE9 or len(app) > APP_SLOT:  # (the build's application)
        die("application image is not an ESP32 image or does not fit the 3 MB slot")
    if not boot or boot[0] != 0xE9:
        die("bootloader is not an ESP32 image")
    for name, off, data in (("bootloader", BOOTLOADER_OFFSET, boot), ("partitions", PARTITIONS_OFFSET, parts),
                            ("boot_app0", OTADATA_OFFSET, boot_app0), ("application", APP_OFFSET, app)):
        if merged[off:off + len(data)] != data:
            die("merged.bin: %s at 0x%x differs from the separate file (stale build?)" % (name, off))
    if OTADATA_OFFSET + len(boot_app0) > APP_OFFSET or PARTITIONS_OFFSET + len(parts) > OTADATA_OFFSET:
        die("unexpected layout")

    if not a.no_ymfw:
        ymfw_path = a.ymfw or os.path.join(ROOT, "build", "release-" + ver, "yacht-monitor-%s.ymfw" % ver)
        ymfw = read(ymfw_path)
        if len(ymfw) < MANIFEST or ymfw[:4] != b"YMFW":
            die(ymfw_path + " is not a .ymfw file")
        m_ver = ymfw[24:40].split(b"\0")[0].decode("ascii", "replace")
        (m_size,) = struct.unpack_from("<I", ymfw, 40)
        image = ymfw[MANIFEST:]
        if a.app_from_ymfw:
            if not image or image[0] != 0xE9 or len(image) > APP_SLOT:
                die("the image inside %s is not an ESP32 image" % ymfw_path)
            app = image
        if m_ver != ver:
            die("%s is version %s, not %s" % (ymfw_path, m_ver, ver))
        if image != app:
            die("the application of this build differs from the image inside %s: not the same build" % ymfw_path)
        if m_size != len(app) or ymfw[48:80] != hashlib.sha256(app).digest():
            die("manifest size / sha256 do not match the application")
        print("Application = image in %s (%d bytes, sha256 %s)" % (os.path.relpath(ymfw_path, ROOT), len(app),
                                                                    hashlib.sha256(app).hexdigest()))
    else:
        print("WARNING: --no-ymfw: not compared with a signed file (test image)")

    factory = merged[:APP_OFFSET] + app
    if not a.app_from_ymfw and factory != merged[:APP_OFFSET + len(app)]:
        die("internal: factory image differs from merged.bin")
    out_dir = a.out_dir or os.path.join(ROOT, "build", "release-" + ver)
    os.makedirs(out_dir, exist_ok=True)
    out = os.path.join(out_dir, "yacht-monitor-%s.factory.bin" % ver)
    with open(out, "wb") as f:
        f.write(factory)
    print("Factory image: %s (%d bytes, sha256 %s); write from 0x0" %
          (out, len(factory), hashlib.sha256(factory).hexdigest()))


if __name__ == "__main__":
    main()
