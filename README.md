# Knot Worried firmware

Firmware for the **Knot Worried monitor**: a small do-it-yourself box for a boat that watches the bilge pump, bilge
water, battery voltage, temperature and humidity, keeps a log of what happened, and sends it to your account on
<https://boat.selivanoff.com> when it has internet. It keeps working and logging without internet.

This repository holds the source code of firmware version **3.6.5**, its tests, and the tools to build and sign it.
It is released under the MIT license (see `LICENSE`). The Knot Worried name and logo are not licensed under the MIT
license.

> **Read this first.** You use this firmware and any hardware built for it at your own risk. It does not replace the
> boat's own bilge pumps, float switches, alarms, fire and gas detectors or any other standard safety equipment, and
> it is no substitute for checking the boat in person. Do not use it anywhere a failure could put lives or safety at
> risk. Messages can be late or missing (no power, no Wi-Fi, no internet, server down, a fault in the unit). There is
> no warranty of any kind (see `LICENSE`).

## Just want a working unit?

You do not need to build anything to use the official firmware:

| Page | What is there |
|---|---|
| <https://boat.selivanoff.com/downloads> | the official firmware, installed from the browser (Chrome or Edge on a computer) |
| <https://boat.selivanoff.com/diy> | how to build your own unit |
| <https://boat.selivanoff.com/parts> | the parts list |
| <https://boat.selivanoff.com/wiring> | how to wire it |

The same guides are in this repository: `docs/DIY.md`, `docs/public/PARTS.md`, `docs/public/WIRING_GUIDE.md`.

## Supported hardware

- **Board:** ESP32-S3 with an **N16R8** module (16 MB flash, 8 MB octal PSRAM), for example ESP32-S3-DevKitC-1-N16R8.
  Other memory variants (N8R2, N8R8, 4 or 8 MB flash) will not run this firmware.
- **Sensors** (every one is optional; a missing sensor is reported once and the unit keeps working):

| Sensor | What it measures |
|---|---|
| YHDC HSTS016L 50 A (Hall current sensor, clips around a wire) | bilge pump current: when the pump runs and for how long (up to 2 pumps) |
| two stainless-steel electrodes | water in the bilge |
| INA226 module (up to 4) | battery voltages, 0–36 V; optionally a current through the module's own shunt |
| ADS1115 (up to two) | more voltages V1–V4 through dividers (also 48 V systems), a second pump current |
| DS18B20 (up to 8) | temperatures |
| SHT31 / SHT4x | humidity and temperature inside the box |
| DS3231 with a CR2032 battery | keeps the time without internet |

Pins and wiring: `docs/DIY.md` (English) and `docs/WIRING.md` (Russian).

## What the firmware does

- Writes a log of changes only: pump on/off (with run time and peak current), water appeared/gone, voltage and
  temperature changes by a step, a channel going out of its normal range and back, sensor faults. The log lives in the board's flash (about 190 000 records)
  and is uploaded to the server in batches.
- Shows its own web page (English): status, history and CSV export, Wi-Fi networks, time, sensors (a card for every
  channel: name, Priority, normal range, words instead of numbers), log, cloud link, updates, reset. It works through the unit's own Wi-Fi access point and on the boat's network.
- Links to your account by e-mail (Cloud screen) and sends a heartbeat with current readings every 5 minutes.
- Installs firmware updates that are signed (see "Updates" below), checks itself after an update and goes back to the
  previous version by itself if the new one does not work.

How the code is organised: `docs/FIRMWARE_ARCHITECTURE.md` (Russian; an HTML copy is next to it). Design notes and
decisions: `docs/DESIGN_NOTES.md` (Russian). Server protocol: `docs/SERVER_API.md`, log record types:
`docs/EVENT_TYPES.json`, update file format: `docs/YMFW_FORMAT.md`.

## What is new (3.6.1 to 3.6.5)

- **Linking by e-mail tries again by itself** (3.6.5). When the server cannot send the link e-mail right now (too many
  e-mails, the e-mail did not go out, e-mail is not set up on the server) or does not answer at all, the unit sends
  the request again by itself after 1, 2, 4, 8, 16 and then every 30 minutes. The Cloud screen says so and shows
  when the next try is; when e-mail is not set up on the server, it says that the problem is on the server side.
  Pressing **Link this device** again sends at once; **Unlink** or a restart stops the repeats. The log and the
  heartbeat go on meanwhile. Nothing stored changes its format.
- **Knot Worried on the unit's page** (3.6.4). The unit's own page now says Knot Worried and uses the word boat
  instead of yacht. No other changes.
- **No false crash report** (3.6.3). An empty crash-dump area is no longer reported as an unreadable crash dump;
  3.6.2 could report one after a start without any crash.
- **A broken settings storage no longer costs the Wi-Fi passwords and the device key** (3.6.3). When the storage with
  the ordinary settings cannot be used as it is (no free page, or a newer storage format), the unit now erases only
  that storage and notes it in the log. Before, the Arduino core erased the secrets storage instead in that case, and
  the yacht then had to be linked again. The list of Wi-Fi networks and the other settings are kept in the ordinary
  storage and are still lost: the unit opens its own access point until a network is added again.
- **Secrets are never erased silently** (3.6.2). If the storage that holds the device key and the Wi-Fi passwords
  cannot be read, the unit keeps it as it is, stops sending to the server, fails its self-test (a new version is
  then rolled back) and notes it in the log. Only a factory reset that you ask for erases it; the yacht then has to
  be linked again. The device key is made only on the first start, never to replace a key that cannot be read.
- **Crash report** (3.6.2). After a crash the Update screen shows where it happened ("Crash before this start") and
  the log keeps a record of it.
- **The server link cannot hang for good** (3.6.2). If the part that talks to the server makes no progress for
  15 minutes, the unit restarts and notes why. No Wi-Fi, no internet or sending switched off is not a hang.
- **Less flash reading** (3.6.2): the count of records not yet sent is kept in memory.
- **Clearer Priority hint** (3.6.1): the page does not promise an e-mail; the server tells you after 10 minutes out
  of range.
- **Going back to 3.6.2, 3.6.1, 3.6.0 or 3.5.14 is safe:** the log, the settings and the secrets keep their format.

Details: `docs/DESIGN_NOTES.md` (D114).

## Earlier (3.5.11 to 3.6.0)

- **Priority instead of "Pump"** (3.6.0). Every channel (voltage, current, temperature, humidity, water) has a
  **Priority** tick box. On: the channel has a normal range, and the unit notes in its log when the value leaves it
  and comes back; a current channel also counts pump runs and run time. Off: the value is only shown.
- **The server decides about alarms** (3.6.0). The unit only says "out of range" and "back to normal". The server
  tells you when a channel with Priority has been out of range for 10 minutes. Without internet the unit keeps
  logging as before, and the server works through the log when it arrives.
- **Names, "Show on dashboard" and words instead of numbers are set only on the unit's page** (3.6.0). A name can be
  up to 32 bytes. Words are, for example, "Low / Check / OK" by voltage. The website shows what is set on the unit.
  Names and words set on the website earlier are not copied to the unit: set them again on the unit after updating.
- **Up to 25 channels and up to 4 INA226 modules** (3.6.0).
- **Pump current through the INA226 shunt** (3.5.11), as an alternative to the clip-on sensor.
- **A card for every channel** on the Sensors screen (3.5.13) and a tile for every channel on Status (3.5.14).
- **Fixed channel ids for the server** (3.5.12): `ina1.v`, `clamp1.i`, `t1` and so on.
- **The Update screen says why a new version was rolled back** (power lost, crash, watchdog, failed self-test).
- **Going back to 3.5.x is safe:** 3.6.0 still writes the old settings, so pumps, limits and names (first 20 bytes)
  stay. What 3.5.x does not know (words, long names, current ranges, INA226 #3 and #4) comes back when you return to
  3.6.0.

Details: `docs/DESIGN_NOTES.md` (D106–D111).

## Folders

```
firmware/central/    the firmware (central.ino + src/: core/ logic, platform/ hardware, app/ tasks and web page)
firmware/i2c_scan/   a small sketch that lists I2C devices, to check the wiring
partitions/          the partition table (a copy sits in each sketch folder)
tests/host/          unit tests of the logic, run on a computer
tests/page/          tests of the web page logic (macOS)
tools/               signing, checking and factory-image tools, serial logger, docs helpers
docs/                documentation
```

## Building it yourself

You need:

| Tool | Version | Notes |
|---|---|---|
| `arduino-cli` | 1.x (tested with 1.5.1) | <https://arduino.github.io/arduino-cli/> |
| Arduino-ESP32 core | **exactly 3.3.12** | `arduino-cli core install esp32:esp32@3.3.12` (brings ESP-IDF 5.5.5, the compiler and esptool) |
| bash, Python 3 | tested with Python 3.14 | build script and tools (standard library only) |
| OpenSSL 3 | only for signing | `openssl` command line |
| a C++17 compiler | clang or gcc | only for the unit tests |

No extra Arduino libraries are needed: everything used comes with the core.

```sh
./build.sh            # the firmware -> build/central/out/central.ino.bin
./build.sh i2c_scan   # the I2C scanner
```

`build.sh` only builds (it never uploads). It fails on any compiler warning in the project code and if the image does
not fit its 3 MB slot. A prototype build with debug serial commands and a sensor simulation:
`YM_PROTOTYPE=1 ./build.sh central` (output in `build/central-proto/out`).

Board settings, if you use the Arduino IDE instead (Tools menu): board **ESP32S3 Dev Module**, Flash Size **16MB**,
Flash Mode **QIO**, PSRAM **OPI PSRAM**, USB CDC On Boot **Enabled**, Partition Scheme **Custom** (it takes
`partitions.csv` from the sketch folder). The full board string is
`esp32:esp32:esp32s3:FlashSize=16M,FlashMode=qio,PSRAM=opi,PartitionScheme=custom,CDCOnBoot=cdc`.

### Running the tests

```sh
tests/host/run.sh        # all unit tests (log, settings, time, Wi-Fi, sensors, updates, server sync)
tests/host/run.sh net_   # only tests with "net_" in the name
tests/page/run.sh        # web page tests (macOS only: they run in JavaScriptCore through osascript)
```

The unit tests build with `-Wall -Wextra -Wpedantic -Wshadow -Werror` and the address and undefined-behaviour
sanitizers.

### Installing your own build

Connect the board to the ESP32-S3's built-in USB port and upload (replace the port with yours; on Linux it looks like
`/dev/ttyACM0`, on Windows `COM3`):

```sh
FQBN="esp32:esp32:esp32s3:FlashSize=16M,FlashMode=qio,PSRAM=opi,PartitionScheme=custom,CDCOnBoot=cdc"
arduino-cli upload -p /dev/cu.usbmodem1101 --fqbn "$FQBN" --input-dir build/central/out firmware/central
```

Uploading over USB keeps the settings, Wi-Fi networks, the device key and the log. If the board is not found, hold
**BOOT**, press **RESET**, release BOOT and try again. To start from a clean board, erase it first
(`esptool --chip esp32s3 --port <PORT> erase-flash`; this also removes the device key, so the unit becomes a new device
for the server).

First start: the unit opens a Wi-Fi access point `YachtMonitor-XXXX`; join it and open <http://192.168.77.1> (the page
usually opens by itself). Step-by-step: `docs/DIY.md`, sections 4–5. Settings can be changed only from the unit's own
page opened by its IP address; scripts calling its API must send the header `X-YM-Page: 1` (`SECURITY.md`).

## Updates and signing

- The unit installs an update (from the server or uploaded on its Update screen) **only if the file is signed** with a
  key whose public half is built into the firmware (`firmware/central/src/app/ota_keys.h`, two slots). The official
  firmware carries only my release key, so **official boards accept only updates signed by me.** The private key is
  not in this repository.
- `ota_keys.h` in this repository holds my public release key. If you build the firmware unchanged, your board will
  accept my signed updates, which replace your build, and it cannot accept files signed by anyone else.
- **To install your own builds over the air, use your own signing key:** create one with
  `bash tools/make_release_key.sh`, print its public key with
  `python3 tools/sign_firmware.py --key <your public key .pem> --public-key`, put it into slot 0 of `ota_keys.h`, build,
  and install that build once over USB. From then on you sign your updates with
  `tools/sign_firmware.py` (details: `docs/KEYS.md`, file format: `docs/YMFW_FORMAT.md`).
- A build with your own key **will not take updates from my server**: my files do not match your key and are
  rejected (the Update screen shows the failure). To go back to the official firmware, install it from
  <https://boat.selivanoff.com/downloads> over USB.
- An update must have a higher version than the one installed, unless the signed file explicitly allows a downgrade.

## Server address

The firmware talks to `https://boat.selivanoff.com` by default (TLS with certificate check; plain `http://` is refused).
It also asks `pool.ntp.org` for the time.

- The address is set in the code: `kDefaultUrl` in `firmware/central/src/core/sync_client.h`. To use another server,
  change it there and rebuild. The other server must speak the protocol in `docs/SERVER_API.md` and have a certificate
  from a public certificate authority.
- The requests the unit sends to the server, in English, with examples: `docs/public/DEVICE_API.md`.
- There is no setting for it on the page or in the release serial console. (The firmware also reads an optional
  stored value `srv_url` in the `ym-net` settings namespace that overrides the default when it starts, but the firmware
  itself provides no way to set it.)
- Update files are downloaded only from the same server.
- Sending to the server can be switched off on the Cloud screen; the unit then keeps everything in its own log.

## Contact

Questions, bug reports and ideas: <https://boat.selivanoff.com/contact> or GitHub Issues of this repository.
Security problems: see `SECURITY.md`. Contributing: `CONTRIBUTING.md`.

## Licenses

The firmware source code in this repository: MIT (`LICENSE`). The built firmware also contains third-party
components (the Arduino-ESP32 core, ESP-IDF, mbedTLS, lwIP, FreeRTOS and others) under their own licenses:
`THIRD_PARTY_NOTICES.md`.
