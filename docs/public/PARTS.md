# Knot Worried monitor: parts list

Everything you need to build one Knot Worried monitor. Only the **required** parts are needed to start; the
optional ones add more readings and can be added later. The step-by-step guide is in `WIRING_GUIDE.md`, the
wiring diagram in `wiring-diagram.svg`.

The search words and part numbers are what to type into a shop's search box. Other brands with the same key
values work too.

## Main parts

| # | Part | Qty | Key values | What it is for | Needed? | Search words / part number |
|---|---|---|---|---|---|---|
| 1 | **ESP32-S3 board, N16R8, with an external antenna connector** | 1 | ESP32-S3 module **N16R8**: 16 MB flash, 8 MB PSRAM; U.FL (IPEX) antenna socket; USB port | The brain of the monitor: reads the sensors, keeps the log, talks to Wi-Fi | **Required** | `Lonely Binary ESP32-S3 N16R8 Gold Edition` (ESP32-S3-WROOM-1U module, two USB-C ports; the board in the prototype photos), `ESP32-S3-DevKitC-1U-N16R8`, `ESP32-S3-WROOM-1U-N16R8 dev board` |
| 2 | **2.4 GHz Wi-Fi antenna with cable** | 1 | 2.4 GHz, U.FL (IPEX) plug on the board side; SMA or RP-SMA antenna with a bulkhead pigtail if the antenna goes outside the box | Wi-Fi range from inside a closed box (the "1U" board has no antenna of its own) | **Required** | `2.4GHz antenna U.FL IPEX pigtail SMA`, `IPEX to RP-SMA bulkhead cable` |
| 3 | **DS3231 clock module** + **CR2032 battery** | 1 + 1 | I2C, works from 3.3 V | Keeps the correct time when there is no internet | Recommended | `DS3231 RTC module`, `ZS-042 DS3231`, `CR2032` |
| 4 | **INA226 voltage module** | 1 | I2C; measures up to **36 V**: for **12 V and 24 V** systems | Battery voltage (V1) | Recommended | `INA226 module`, `MJKDZ INA226`, `CJMCU-226` |
| 5 | **Split-core Hall current sensor YHDC HSTS016L, 50 A, 5 V version** | 1 per pump | Opens and clips around one wire; **5 V supply, output 2.5 V ± 0.625 V** at 0 / 50 A | Sees when the bilge pump runs and for how long | **Required** for pump monitoring | `HSTS016L 50A 2.5V±0.625V`, `YHDC HSTS016L 50A` |
| 6 | Resistor **10 kΩ** | 2 per current sensor | 1/4 W, 1 % or 5 % | Brings the sensor's 5 V-range signal down to a level the board can read | **Required** with part 5 | `10k ohm resistor 1/4W` |
| 7 | Capacitor **100 nF** | 1 per current sensor | ceramic, 50 V | Smooths the current signal | Optional | `100nF ceramic capacitor 104` |

## Bilge water sensor

| # | Part | Qty | Key values | What it is for | Needed? | Search words / part number |
|---|---|---|---|---|---|---|
| 8 | **Stainless steel electrodes** | 2 | Stainless steel (A2/A4), for example two bolts or rods, with nuts and ring terminals; mounted on a plastic holder | Touch the water when the bilge floods | **Required** for water alarm | `M5 stainless steel bolt A4`, `stainless steel water level probe` |
| 9 | Resistor **10 kΩ** | 1 | 1/4 W | Part of the water sensor circuit | **Required** with part 8 | `10k ohm resistor 1/4W` |
| 10 | Resistor **1 kΩ** | 2 | 1/4 W | Part of the water sensor circuit | **Required** with part 8 | `1k ohm resistor 1/4W` |
| 11 | Two-core cable to the electrodes | as needed | marine (tinned) cable, 0.5 mm² is plenty | Connects the electrodes to the box | **Required** with part 8 | `tinned marine cable 2 core 0.5mm` |

## Optional sensors

| # | Part | Qty | Key values | What it is for | Needed? | Search words / part number |
|---|---|---|---|---|---|---|
| 12 | **DS18B20 waterproof temperature probe** | 1 to 8 | Stainless tube, 3 wires, 3.3 V | Temperatures (engine room, fridge, water…) | Optional | `DS18B20 waterproof probe` |
| 13 | Resistor **4.7 kΩ** | 1 (for all probes together) | 1/4 W | Needed once on the temperature probe line | **Required** with part 12 | `4.7k ohm resistor 1/4W` |
| 14 | **SHT31 or SHT4x humidity module** | 1 | I2C, 3.3 V | Humidity and temperature inside the box | Optional | `SHT31 module`, `GY-SHT31-D`, `SHT40 module`, `SHT41 module` |

## Power, protection, box

| # | Part | Qty | Key values | What it is for | Needed? | Search words / part number |
|---|---|---|---|---|---|---|
| 15a | **Step-down converter for 12 V systems → 5 V** | 1 | **Output 5 V, 1 A or more**; input must cover 10–16 V with margin (a 12 V battery reaches about 15 V when charging). Checked models in the table below | Powers the monitor from the boat battery | **Required** (one of 15a / 15b) | `Pololu D36V28F5`, `Mean Well DDR-15G-5` |
| 15b | **Step-down converter for 24 V and 48 V systems → 5 V** | 1 | Output 5 V, 1 A or more; input rated **at least 60 V, better 80 V** (a 48 V battery reaches about 58 V when charging). Checked model in the table below; the DDR-15L-5 is rated up to 75 V: only for systems charging at or below 65 V | Same, for 24 V and 48 V boats | **Required** (one of 15a / 15b) | `Mean Well DDR-15L-5` |
| 16a | **Fuse 1 A, 12 V and 24 V systems**, with an inline holder | 1 | 1 A, DC rating **at least 32 V DC**: ATO blade fuse in an inline ATO holder rated 32 V DC or more; fit it as close to the battery + as you can | Protects the boat wiring if anything shorts | **Required** (one of 16a / 16b) | `Littelfuse 0287001` (ATOF 1 A, 32 V DC), `inline ATO fuse holder waterproof` |
| 16b | **Fuse 1 A, 48 V systems**, with an inline holder | 1 | 1 A, DC rating **at least 60 V DC**. Ordinary glass fuses and 32 V automotive blade fuses are **not** suitable | Same, for 48 V | **Required** (one of 16a / 16b) | `Littelfuse KLKD001` (1 A, 600 V AC/DC, 10×38 mm) in a `Littelfuse LEB` in-line watertight holder (600 V AC/DC, 10×38 mm) |
| 16c | Resistor **1 kΩ** for the INA226 | 1 | 1/4 W | In the INA226 `VBUS` wire: limits the current from spikes and wiring mistakes | **Required** with part 4 | `1k ohm resistor 1/4W` |
| 16d | **TVS diode SMBJ30A** | 1 | unidirectional, 600 W, stand-off 30 V, breakdown 33.3–36.8 V | Protects the INA226 on **24 V** systems (charging up to about 30 V, INA226 limit 36 V) | **Required** on 24 V systems with part 4 | `Littelfuse SMBJ30A` |
| 16e | **Schottky diode** for reverse polarity | 1 | 1N5819: 40 V, 1 A (12 V systems); MBR1100: 100 V, 1 A (24 V and 48 V systems) | Blocks a reversed battery connection, in the + wire before the converter | Optional if the converter has reverse-polarity protection (both checked converters have it) | `onsemi 1N5819`, `onsemi MBR1100` |
| 17 | Terminal blocks | 1–2 strips | screw or lever terminals, 2–4 mm² | Tidy, removable connections inside the box | Recommended | `PCB screw terminal block 5mm`, `Wago 221 lever connector` |
| 18 | Hook-up wire | 1 set | 0.25–0.5 mm² (24–20 AWG), several colours; Dupont jumper wires for the bench | Wiring inside the box | **Required** | `silicone hook-up wire 22AWG kit`, `Dupont jumper wire female female` |
| 19 | Small prototype board | 1 | perforated board (stripboard or "perfboard") | Holds the resistors and the capacitor | Recommended | `perfboard 5x7 cm`, `stripboard` |
| 20 | **Dust-protected closed box** | 1 | Plastic (not metal: Wi-Fi must get out): our 3D-printed case or any closed plastic box about 150x100 mm. It is dust-protected, **not waterproof**: mount it **above the water level of the bilge**, where it cannot be splashed or submerged | Keeps dust and dirt off the electronics | **Required** | `ABS enclosure 150x100`, `printed case (our files)` |
| 21 | USB cable | 1 | USB-C or micro-USB, whatever your board has; must carry data, not only charge | Installing the firmware and testing on the bench | **Required** | `USB-C data cable` |

## Checked converter models

Values from the manufacturers' own data sheets (checked 2026-11-17). Reverse-polarity protection of the converters: Pololu product page; Mean Well DDR-15 specification. Use only the system voltages in the last column.

| Model | Input voltage | Output | Max output current | For systems | Source |
|---|---|---|---|---|---|
| Pololu **D36V28F5** | 5.3–50 V | 5 V ±4 % | 3.2 A typical at 36 V input (2.5–4 A depending on input voltage); reverse-voltage protection up to 40 V | **12 V systems** (charging up to about 15 V). **24 V systems** (charging up to about 30 V): within its 50 V maximum, but that leaves only about 20 V for spikes and is below this list's 60 V minimum for 24 V, so it is **not recommended** for 24 V: use the DDR-15L-5. Never on 48 V | <https://www.pololu.com/product/3782>, <https://www.pololu.com/product/3782/specs> |
| Mean Well **DDR-15G-5** (DIN rail) | 9–36 V DC | 5 V | 3 A (2.7 A at 9–12 V input); input reverse polarity protected (internal MOSFET) | **12 V only** (input below 60 V) | <https://www.meanwell.com/Upload/PDF/DDR-15/DDR-15-SPEC.PDF>, <https://www.meanwell.com/Upload/PDF/DDR%20DIN%20rail%20power%20supply.pdf> |
| Mean Well **DDR-15L-5** (DIN rail) | 18–75 V DC (**75 V is the limit**) | 5 V | 3 A (2.7 A at 18–24 V input); input reverse polarity protected (internal MOSFET) | **24 V and 48 V**, only where the charging voltage stays **at or below 65 V** (10 V margin for spikes). Above the 60 V minimum, below the preferred 80 V | <https://www.meanwell.com/Upload/PDF/DDR-15/DDR-15-SPEC.PDF>, <https://www.meanwell.com/Upload/PDF/DDR%20DIN%20rail%20power%20supply.pdf> |

Other checked values in this list:

| Part | Checked value | Source |
|---|---|---|
| INA226 (part 4) | bus voltage input 0–36 V, do not apply more than 36 V; absolute maximum on `VBUS` −0.3…40 V | <https://www.ti.com/lit/ds/symlink/ina226.pdf> |
| Littelfuse ATOF **0287001** (part 16a) | 1 A, 32 V DC, interrupting rating 1000 A at 32 V DC; replaces the obsolete ATO 257 series | <https://www.littelfuse.com/assetdocs/littelfuse-datasheet-287-atof?assetguid=43dcdce8-8ca2-426f-8998-7e566f048d40> |
| Littelfuse **KLKD001** (part 16b) | 1 A, fast-acting, 600 V AC/DC, 10×38 mm midget | <https://www.littelfuse.com/assetdocs/klkd-datasheet?assetguid=7b52eebb-c7cc-43df-a8da-9682a338e0f6> |
| Littelfuse **LEB** holder (part 16b) | in-line watertight, 600 V AC/DC, up to 30 A, takes 10×38 midget fuses including KLKD | <https://www.littelfuse.com/assetdocs/inline-watertight-fuse-holder-datasheet?assetguid=fbf2a39e-ff26-40db-a891-dbf8f012ee5d> |
| Littelfuse **SMBJ30A** (part 16d) | 600 W, stand-off 30 V, breakdown 33.3 V min / 36.8 V max at 1 mA, clamping 48.4 V at 12.4 A | <https://www.littelfuse.com/assetdocs/tvs-diodes-smbj-series-datasheet?assetguid=ba555e99-a12d-4f72-a0b6-86b06c67171e> |
| onsemi **1N5819** (part 16e) | Schottky, 40 V, 1 A | <https://www.onsemi.com/download/data-sheet/pdf/1n5817-d.pdf> |
| onsemi **MBR1100** (part 16e) | Schottky, 100 V, 1 A | <https://www.onsemi.com/pdf/datasheet/mbr1100-d.pdf> |
| HSTS016L (part 5) | supply +5 V ±5 %, at most 12 mA; output 2.5 V ± 0.625 V; load ≥ 10 kΩ; wires: red V+, black 0 V, yellow Vout, white Vref; 50 A version listed | YHDC HSTS016L data sheet (2.5V±0.625V, +5V version), copy at <https://wiki.wirenboard.com/wiki/images/9/9c/HSTS016L.pdf> |

## Notes

- **The board must be N16R8.** Boards with other memory (N8R2, N8R8, N4, 4 MB or 8 MB flash) will not run the
  firmware.
- A board with a built-in antenna (`ESP32-S3-DevKitC-1-N16R8`, without "U") works too, but its range inside a closed
  box is weaker. The "1U" version **needs** the antenna connected before it is switched on.
- **48 V systems:** the INA226 (part 4) measures up to 36 V only. The monitor still works, but battery voltage on
  48 V needs an extra ADS1115 board and a voltage divider (advanced; see the technical documentation).
- Tools: soldering iron, multimeter, small screwdrivers, wire stripper, crimping tool for ring terminals.
- Start with parts 1, 2, 21 on a table; everything else is added one step at a time (see `WIRING_GUIDE.md`).
