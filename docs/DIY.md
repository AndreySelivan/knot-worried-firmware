# Knot Worried: build your own

How to build a Knot Worried monitor from off-the-shelf modules and install the official firmware from a web
browser. It applies to firmware 3.5.7 and newer. Pin numbers come from `firmware/central/src/board_pins.h`; the
wiring is the same as in `docs/WIRING.md` (Russian).

## 1. Supported hardware

| Part | Required | Notes |
|---|---|---|
| **ESP32-S3 DevKit with an N16R8 module** (16 MB flash, 8 MB octal PSRAM), e.g. ESP32-S3-DevKitC-1-N16R8 | yes | Only this memory variant is supported: the image expects 16 MB flash and OPI PSRAM. N8R2, N8R8 and boards with 4/8 MB flash will not boot this image. |
| Bilge pump current sensor YHDC **HSTS016L 50 A** (Hall effect, 5 V supply, 2.5 V at 0 A) | for pump monitoring | Read by the built-in ADC (GPIO 1) or by ADS1115 #2. |
| Two stainless-steel electrodes | for bilge water | Driven with short alternating pulses, no electrolysis. |
| **INA226** module (MJKDZ, address 0x40) | recommended | Voltmeter for V1 (pump supply), 0–36 V. |
| **DS3231** RTC module + CR2032 | recommended | Keeps the time without internet. |
| **ADS1115** #1 (0x48) | optional | Voltages V1–V4 through 200 kΩ / 10 kΩ dividers (up to 69 V); needed for 48 V systems. |
| **ADS1115** #2 (0x49) | optional | Pump currents 1–2. |
| **SHT31 / SHT4x** (0x44 or 0x45) | optional | Humidity and temperature inside the enclosure. |
| **DS18B20** (up to 8) | optional | Temperatures T1–T8 on one 1-Wire line. |
| Resistors 1 kΩ ×2, 4.7 kΩ ×2, 10 kΩ ×3; 100 nF ×1 | yes | Dividers and pull-ups below. |
| 5 V supply, USB cable | yes | The board runs from 5 V on USB. |

Everything except the ESP32-S3 board is optional: missing sensors are reported once and the unit keeps working.

## 2. Wiring

**ESP32 pins take 3.3 V at most.** Never connect a 5 V or battery signal straight to a GPIO.

### Pins

| Pin | Connected to | How |
|---|---|---|
| GPIO 0 | BOOT button (on the board) | short press: access point on; hold 10 s: factory reset |
| GPIO 1 | pump current 1 (built-in ADC) | HSTS016L output through a 10 kΩ / 10 kΩ divider, 100 nF to GND |
| GPIO 2 | water sensor: sense | node N → 1 kΩ → GPIO 2 |
| GPIO 4 | 1-Wire, DS18B20 | 4.7 kΩ pull-up to 3.3 V |
| GPIO 6 | water sensor: drive A | GPIO 6 → 10 kΩ → node N → electrode 1 |
| GPIO 7 | water sensor: drive B | GPIO 7 → 1 kΩ → electrode 2 |
| GPIO 8 | I2C SDA | DS3231, INA226, ADS1115 ×2, SHT; 4.7 kΩ pull-up to 3.3 V |
| GPIO 9 | I2C SCL | same |
| GPIO 19 / 20 | built-in USB | firmware install, serial, 5 V power |

Do not use GPIO 26–37 (flash and PSRAM), GPIO 3, 45, 46 (boot straps). GPIO 0 is the button only.

### I2C bus (GPIO 8 / 9, 100 kHz)

All modules: VCC → 3.3 V, GND → GND, SDA → GPIO 8, SCL → GPIO 9. Most modules already carry 4.7 kΩ pull-ups;
one set on the bus is enough.

| Device | Address | Purpose |
|---|---|---|
| DS3231 | 0x68 | clock (its EEPROM at 0x57 is not used) |
| INA226 | 0x40 (A0, A1 → GND) | voltmeter V1, 0–36 V |
| ADS1115 #1 | 0x48 (ADDR → GND) | voltages V1–V4 through 21:1 dividers |
| ADS1115 #2 | 0x49 (ADDR → VDD) | pump currents 1–2 |
| SHT31 / SHT4x | 0x44 or 0x45 | humidity and enclosure temperature |

### INA226: voltage V1

```
 Battery + (at the pump) ─────── VBUS (or IN− if the module joins them)
 Battery − ───────────────────── module GND = board GND (common ground)
 Board 3.3 V ─────────────────── VCC
 GPIO 8 / GPIO 9 ─────────────── SDA / SCL
```

The shunt is not used: the INA226 works as a bus voltmeter only (up to 36 V). The battery ground and the board
ground must be common. For 48 V systems use ADS1115 #1 with a divider instead.

### Pump current: HSTS016L 50 A

Pass one power wire of the pump (plus or minus) through the sensor window. The sensor output (2.5 V ± 0.625 V)
is above 3.3 V at full scale, so it always goes through a 1:2 divider:

```
 5 V ────────── sensor +5V
 GND ────────── sensor GND
 sensor Vout ──[10 kΩ]──┬── GPIO 1 (or input A0 of ADS1115 #2)
                        ├──[10 kΩ]── GND
                        └──[100 nF]── GND
```

The divider node sits at 1.25 V at 0 A (normal range 0.94–1.56 V); outside 0.5–2.0 V the unit reports "no sensor
signal". With ADS1115 #2 present, current 1 is read from its A0 and current 2 from A1. After installation run the
zero calibration on the Sensors screen with the pump off.

### Bilge water sensor

Two stainless electrodes at the height where water must not be. They must not touch each other or the hull ground.

```
 GPIO 6 ──[10 kΩ]──┬── electrode 1
                   └──[1 kΩ]── GPIO 2
 GPIO 7 ──[1 kΩ]────── electrode 2
```

Wet below 50 kΩ, dry above 80 kΩ. A wiring fault (leak to ground, short, broken wire) is reported separately.

### Voltages V2–V4 (ADS1115 #1)

```
 + measuring point ──[200 kΩ]──┬── input A1…A3 of ADS1115 #1 (V1 without INA226: A0)
                               └──[10 kΩ]── GND
```

Channels are switched on and named on the Sensors screen.

### DS18B20 temperatures

```
 3.3 V ──┬────────── VDD (red)
         └[4.7 kΩ]┐
 GPIO 4 ──────────┴─ DQ (yellow)
 GND ─────────────── GND (black)
```

Up to 8 sensors on one line; T1 is the one with the lowest ROM code.

## 3. Install the firmware from a browser

### Main way: the install page

1. Use **Chrome or Edge on a computer** (they have Web Serial; phones, Safari and Firefox do not).
2. Connect the board by USB. Either USB port of the DevKit works.
3. Open <https://boat.selivanoff.com/downloads>, find the **Firmware** block and press **Get the installer**.
   An e-mail address is optional: you can press **Continue without email**. The install page opens; press
   **Install** there, then pick the board's port.
   The install page has a personal link (`/flash/<token>`): you get it at once on the screen and, if you left your
   e-mail, also by letter. The plain address `/flash` leads to `/downloads`.
4. The page installs the current release by itself: the right image, written from address 0x0. **Erase device**
   is on: the board is cleared first, so nothing is left from other firmware. Wait until the page reports
   success (about a minute).
5. If the board is not found, hold **BOOT**, press and release **RESET**, then release BOOT (download mode) and
   press **Install** again. After installing, press **RESET** (or unplug and plug the board back in).

### Fallback: Espressif's web flasher or esptool

For other browsers or an older version. You need the factory image of that version: download it from
`https://boat.selivanoff.com/flash/firmware/<version>.bin` (it is the file the release script names
`yacht-monitor-<version>.factory.bin`). It holds the bootloader, the partition table, the boot selector and the
application in one file that is written from address **0x0**. Its application is byte for byte the signed release.

1. Open Espressif's web flasher: <https://espressif.github.io/esptool-js/> (it also needs Web Serial: desktop
   Chrome or Edge; in any other browser use esptool below).
2. Connect the board by USB (download mode as above if it is not found).
3. Baud rate 921600 (or 115200 if it fails) → **Connect** → pick the port.
4. **Erase Flash** (recommended for a new board; it removes anything left from other firmware).
5. Flash Address **0x0**, choose the downloaded `<version>.bin` → **Program**. It takes about a minute.
6. Press **RESET** (or unplug and plug the board back in).

The same from a terminal with esptool (any computer with Python, no browser needed):

```
esptool --chip esp32s3 --port <PORT> erase-flash
esptool --chip esp32s3 --port <PORT> --baud 921600 write-flash 0x0 <version>.bin
```

## 4. First start

1. After the installation the unit starts an open Wi-Fi access point **`YachtMonitor-XXXX`** (the last four
   characters of its device id).
2. Join it with your phone (or a laptop). The unit's page opens by itself (captive portal); if not, open
   <http://192.168.77.1> (if that subnet is taken: 192.168.78.1 or 10.177.77.1; the serial port prints the address).
3. **Wi-Fi networks** screen: add your network: scan, choose the boat's network, enter the password. Up to 20
   networks; the unit picks by priority, then by signal. Only 2.4 GHz networks; marina login pages (captive portals)
   are not supported.
4. When the unit is connected and nobody uses the access point for 15 minutes, the access point switches off.
   A short press of **BOOT** switches it on again. The page is also available on the boat network at the unit's IP.
5. Optional: set an access point password (WPA2) on the Wi-Fi screen; **Time** screen (time comes from the
   internet or the DS3231); **Sensors** screen: system voltage (12/24/36/48 V), channels and names, alarm limits,
   pump thresholds, current zero calibration (pump off), voltage calibration against a multimeter.
6. **Status** shows every sensor as present or missing and the self-test result.

## 5. Link to your account by e-mail

The unit talks to the server `https://boat.selivanoff.com` (TLS with certificate check) as soon as it has internet.
It registers itself with a random device key created on the first start; the key never leaves the unit except to
the server.

1. Open the **Cloud** screen, enter your e-mail, press **Link this device**.
2. The server sends a letter (if it is not in the inbox, check the **Spam** folder). Open it and press
   **Connect this yacht**.
3. The screen shows "✔ Linked to <masked e-mail>". From now on the log, the daily summaries and the readings go to
   your account; firmware updates are offered there.
4. The unit appears in your dashboard at <https://boat.selivanoff.com/app>; its firmware version is shown there too.

If the screen says the device is linked to another account (HTTP 409), the yacht has to be deleted on the site by its
current owner first. **Unlink** (type `UNLINK`) forgets the link on the unit.

## 6. Updates

- New versions arrive over the network: the dashboard (<https://boat.selivanoff.com/app>) shows the offer and you
  press **Update now** when you want (or allow automatic updates for the unit). The unit downloads only at a safe moment (stable Wi-Fi, signal −75 dBm or better, pumps
  stopped for 2 minutes, no water, the log idle), checks the signature, installs, runs a self-test and rolls back by
  itself if the new version does not work.
- A signed `.ymfw` file can also be uploaded on the **Update** screen.
- Only files signed with a key built into the firmware the unit runs (`firmware/central/src/app/ota_keys.h`) are
  accepted; the official firmware carries only the project's release key.
- Firmware you build yourself can always be installed by USB: with `arduino-cli upload`, esptool, or Espressif's
  web flasher in the browser (section 3, fallback). Through the unit's page (**Update** screen) it installs only
  if it is signed with your own key and that key is in `ota_keys.h` of the firmware on the unit
  (`docs/KEYS.md`). A build with your own key does not take updates from the official server.

## 7. Reset and clearing

- **Factory reset** (hold BOOT 10 s, Reset screen with `RESET`, or serial `factoryreset`): removes Wi-Fi networks,
  the access point password and the link state. The log, the device id and key, sensor settings and calibration stay.
- **Clear journal (new installation)** on the Log screen (type `CLEAR`): deletes every log record and starts a new
  epoch on the server; sensor values are written again as first ones. Settings, networks and the link stay.
- **Erase Flash** in the web flasher removes everything, including the device key: the unit becomes a new device for
  the server and has to be linked again (the old yacht deleted on the site first).

## 8. Limitations

- ESP32-S3 N16R8 only (16 MB flash, 8 MB OPI PSRAM). The partition table is fixed: two 3 MB application slots,
  about 10 MB for the log.
- Wi-Fi 2.4 GHz, WPA2/open networks; no marina captive portals, no Ethernet, no cellular.
- Settings can be changed only from the unit's own page opened by its IP address (since 3.5.9): requests from other
  web sites, or through a host name, are refused.
- The page is English only and has no login: anyone on the boat network or the access point can open it. Set an
  access point password and keep the boat network private.
- One server: `https://boat.selivanoff.com`. Without internet the unit keeps working and keeps its log (about
  190 000 records at the default 60 % log size; the oldest are overwritten when it is full); it is uploaded when the
  internet is back.
- No secure boot or flash encryption: a person with physical access can read the flash, including the device key.
- Power use is not measured yet; the estimate is 0.2–0.35 W with the access point off (5 V USB).
- Sensor inputs are 3.3 V; the HSTS016L needs its 1:2 divider; voltages above 36 V need ADS1115 #1 with a divider.
- There are no charts on the page; history is a CSV download (UTC) and the server site.
