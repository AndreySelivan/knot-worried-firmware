# Knot Worried monitor: step-by-step build guide

This guide takes you from a bare board to a working monitor on your boat, one module at a time. You check each
step on the monitor's own page before going on, so if something is wrong you know exactly where. You need the
parts from `PARTS.md`; `wiring-diagram.svg` shows all connections on one picture.

## 1. Safety first

- **DC only, for 12 V and 24 V boats.** The monitor is for the boat's battery system (48 V is an advanced build, see section 11). **Never connect it to shore power or any
  110/230 V AC wiring.**
- **Always fit the 1 A fuse** in the positive wire, **as close to the battery + terminal as you can**. Its DC
  voltage rating must be at least 32 V DC on 12 V and 24 V systems and **at least 60 V DC on 48 V systems**
  (ordinary glass fuses and 32 V automotive blade fuses are not good enough for 48 V). See section 11.
- **Check polarity** with a multimeter before connecting: + to +, − to −. Reversed polarity can destroy the
  converter, the INA226 and the board (section 11).
- **The current sensor goes around ONE wire of the pump, and you do not cut anything.** It is a split-core sensor:
  open it, put the wire through, click it shut. The pump circuit stays exactly as it was.
- **Disconnect power before changing any wiring**, both the USB cable and the converter.
- The board's pins take **3.3 V at most**. Nothing from the battery and nothing at 5 V goes straight to a pin
  marked with a number.
- **The monitor does not replace** your bilge pump float switch, high-water alarm or any other safety system on
  board. It is an extra pair of eyes, not a safety device. Keep the standard systems working.
- **Do it yourself at your own risk.** If you are not comfortable working on your boat's electrics, ask a marine
  electrician to do the battery side (step 7, section 11).

## 2. How to read the tables

- **Board pins** are named as printed on the board: `3V3`, `5V`, `GND` (sometimes `G`) and numbers such as `8`.
  "Pin 8" means the pin marked **8** (GPIO 8).
- **From → To** means one wire from the first point to the second.
- Use the same colours as in the tables if you can: **red** = +, **black** = −/GND, others = signals. It makes
  checking much easier.

## 3. The board's pins used by the monitor

| Board pin | Used for |
|---|---|
| `3V3` | power for all small modules (clock, voltage, humidity, temperature probes) |
| `5V` | power for the current sensor; power input from the converter on the boat |
| `GND` | common ground for everything |
| `1` | current sensor signal (through the two 10 kΩ resistors) |
| `2` | water sensor: measuring |
| `4` | temperature probes (DS18B20) |
| `6` | water sensor: drive A |
| `7` | water sensor: drive B |
| `8` | SDA of the module bus (clock, voltage, humidity) |
| `9` | SCL of the module bus |
| `BOOT` button | short press: switches the monitor's own Wi-Fi on; hold 10 s: factory reset |

**Do not connect anything else.** In particular leave pins `0`, `3`, `45`, `46` and `26`–`37` free: the board needs
them to start and for its memory.

## 4. Step 0: board on the table, USB only

1. Connect the antenna to the board's antenna socket (press the small round plug straight down until it clicks).
2. Connect the board to a computer with the USB cable.
3. Install the firmware: on <https://boat.selivanoff.com/downloads>, block **Firmware**, press
   **Get the installer** and follow the install page (Chrome or Edge on a computer).
4. After the installation the monitor starts its own open Wi-Fi network **`YachtMonitor-XXXX`**. Join it with your
   phone. The monitor's page opens by itself; if it does not, open <http://192.168.77.1>.
5. On the **Wi-Fi networks** screen add your boat's (or home) Wi-Fi network.
6. Open the **Status** screen. The monitor runs; all sensors are shown as missing. That is correct for now.

From now on: after each step, **unplug the USB cable, do the wiring, plug it back in**, wait about a minute and
check the screens named in the step. Missing modules are looked for again every minute, and a module counts as
present after it has worked for 30 seconds, so give it up to two minutes. One exception: extra temperature probes
added when some are already found appear only after a restart.

## 5. Step 1: clock (DS3231)

Put the CR2032 battery into the module first.

| From (module) | To (board) | Wire colour |
|---|---|---|
| `VCC` | `3V3` | red |
| `GND` | `GND` | black |
| `SDA` | pin `8` | blue |
| `SCL` | pin `9` | yellow |

The module's other pins (`SQW`, `32K`) stay free.

**Check:** **Status** shows the clock (RTC DS3231) as present. **Time** screen shows the correct time.

## 6. Step 2: battery voltage (INA226)

The INA226 is connected to the same four bus wires as the clock: it shares them. Use a terminal block or
twist and solder the wires together.

| From (module) | To | Wire colour |
|---|---|---|
| `VCC` | board `3V3` | red |
| `GND` | board `GND` | black |
| `SDA` | board pin `8` | blue |
| `SCL` | board pin `9` | yellow |
| `VBUS` (on some modules: `IN−`) | **through a 1 kΩ resistor** to the + of the voltage you want to measure (on the bench: a 12 V battery or power supply; on the boat: after the fuse, section 11) | red |
| `GND` | **− of that battery / supply** (it must be the same ground as the board) | black |

The module's shunt and `IN+` are not used. The 1 kΩ resistor sits in the `VBUS` wire, close to the module: it
limits the current if a voltage spike or a wiring mistake reaches the input. The INA226 measures **up to 36 V**:
fine for 12 V and 24 V (on 24 V add the TVS diode from section 11), **not for 48 V**.

**Check:** **Status** shows the INA226 as present. **Sensors** → choose your **System voltage** (12 or 24 V).
The voltage V1 shown is close to what your multimeter reads. Calibrate it now (section 13).

## 7. Step 3: pump current sensor (HSTS016L)

The sensor's output can be higher than the board can take, so it **always** goes through the two 10 kΩ resistors
(they halve the signal). Solder them on the small prototype board:

```
 sensor yellow (Vout) ──[10 kΩ]──┬──────────── board pin 1
                                 ├──[10 kΩ]─── board GND
                                 └──[100 nF]── board GND   (optional)
```

| From (sensor wire) | To | Notes |
|---|---|---|
| **red** (+5V) | board `5V` | sensor power |
| **black** (GND) | board `GND` | |
| **yellow** (Vout, signal) | first 10 kΩ resistor → junction → board pin `1` | **never straight to pin 1** |
| junction | second 10 kΩ resistor → board `GND` | |
| junction | 100 nF capacitor → board `GND` | optional, smooths the reading |
| **white** (Vref) | **nothing** | insulate the end with tape or heat-shrink |

The wire colours are the usual ones for this sensor; check the label or data sheet that came with yours. The
signal wire is the one that reads about 2.5 V to GND with the sensor powered and no current flowing.

Clip the sensor around **one** wire of the pump: the + or the −, not both (with both inside it reads zero). The
direction (arrow on the sensor) does not matter.

**Check:** **Status** shows the pump current sensor as present (it can take 30 s after the start). With the pump
off the current is close to 0 A. Do the **zero calibration** now (section 13).

## 8. Step 4: bilge water sensor

Two stainless electrodes at the height where water must never be. They must not touch each other or any metal of
the hull, engine or ground. Fix them on a plastic holder, about 1–2 cm apart, both tips at the same height.

```
 board pin 6 ──[10 kΩ]──┬──────────── electrode 1
                        └──[1 kΩ]──── board pin 2
 board pin 7 ──[1 kΩ]──────────────── electrode 2
```

| From | Through | To |
|---|---|---|
| board pin `6` | 10 kΩ resistor | junction "N" |
| junction "N" | (wire) | electrode 1 |
| junction "N" | 1 kΩ resistor | board pin `2` |
| board pin `7` | 1 kΩ resistor | electrode 2 |

The monitor sends only short, alternating pulses through the electrodes, so they do not corrode from electricity.

**Check:** **Status** and **Sensors** show the water sensor as dry. If they show a wiring fault, an electrode
touches ground, the two electrodes touch, or a wire is broken.

## 9. Step 5 (optional): temperature probes (DS18B20)

All probes go on the same three wires. The 4.7 kΩ resistor is fitted **once**, between pin 4 and `3V3`.

| From (probe wire) | To |
|---|---|
| **red** (VDD) | board `3V3` |
| **yellow** (DQ, data) | board pin `4`, and 4.7 kΩ resistor from pin `4` to `3V3` |
| **black** (GND) | board `GND` |

Some probes use other colours (for example white or blue for data): check the probe's label. Up to 8 probes; T1
is the probe with the lowest serial number, so connect and check them one by one if you want to know which is
which.

**Check:** **Status** shows the temperatures T1, T2… with sensible values.

## 10. Step 6 (optional): humidity (SHT31 or SHT4x)

Same four bus wires as the clock and the INA226.

| From (module) | To (board) |
|---|---|
| `VIN` / `VCC` | `3V3` |
| `GND` | `GND` |
| `SDA` | pin `8` |
| `SCL` | pin `9` |

**Check:** **Status** shows humidity and the temperature inside the box.

## 11. Step 7: power from the boat

When everything works on the table, move the monitor into its box and power it from the boat. The box is dust-protected, not waterproof: mount it above the bilge water level.

```
 battery + ──[fuse 1 A]──┬──[Schottky, optional]──── converter IN+
   (fuse right at        │
    the battery)         └──[1 kΩ]──┬──────────── INA226 VBUS   (12 / 24 V only)
                                    └──[TVS SMBJ30A]── GND   (24 V systems; band to VBUS)
 battery − ──────────────┬──── converter IN−
                         └──── INA226 GND / board GND (common ground)
 converter OUT+ (5 V) ──────── board 5V
 converter OUT− ─────────────── board GND
```

| From | To |
|---|---|
| battery + | fuse 1 A (as close to the battery + as you can), then converter `IN+` |
| after the fuse | 1 kΩ resistor, then INA226 `VBUS` (**12 V and 24 V systems only**) |
| INA226 `VBUS` (resistor side towards the module) | TVS diode SMBJ30A to `GND`, the diode's band (cathode) towards `VBUS` (**24 V systems**) |
| battery − | converter `IN−` (and INA226 `GND`) |
| converter `OUT+` (5 V) | board `5V` |
| converter `OUT−` | board `GND` |

### The fuse

- Put it **as close to the battery + terminal as you can**: it protects the wire from the battery to the monitor,
  so the unprotected piece of wire should be as short as possible.
- **1 A**, with a DC voltage rating of at least **32 V DC** on 12 V and 24 V systems, and at least **60 V DC** on
  48 V systems. Ordinary glass fuses (usually rated for AC only) and 32 V automotive blade fuses are **not**
  suitable for 48 V. Checked models are in `PARTS.md`.

### Battery voltage: 12 V and 24 V systems

- `VBUS` always goes through the **1 kΩ resistor**. The error it adds is small and is removed
  by the voltage calibration (section 13).
- **24 V systems:** while charging, a 24 V system goes up to about **30 V** (lead-acid absorption and equalisation,
  LiFePO4 chargers set to about 29 V). The INA226 measures up to **36 V**; its absolute maximum is 40 V. That leaves
  little margin for spikes from alternators, starters and pumps, so add the **TVS diode SMBJ30A** from `VBUS` to
  `GND`. It does nothing up to 30 V and starts to conduct at about 33 V; the 1 kΩ resistor limits the current
  through it.
- **48 V systems: do not connect the INA226 `VBUS` to the battery.** The INA226 takes at most 36 V and would be
  destroyed. Leave the INA226 out (or measure voltage with the advanced ADS1115 option).

### Polarity: check before you connect

A reversed battery connection is the most common way to destroy a converter, the INA226 or the board. The board's
`5V` pin has no protection of its own against reversed polarity.

1. Use **red** wire for every + and **black** for every −, from the battery to the box. Label both ends.
2. Before anything is connected to the monitor, put the fuse in and **measure with a multimeter** at the end of
   the cable: red probe on the red wire, black on the black. The meter must show the battery voltage **without a
   minus sign**. If it shows minus, the wires are swapped: fix them before going on.
3. Then measure the converter output the same way (step 1 below): **+5.0 V**, no minus sign.
4. Protection: use a converter with **built-in reverse-polarity protection** (both converters in `PARTS.md` have
   it: Pololu D36V28F5 up to 40 V reversed, Mean Well DDR-15 series by an internal MOSFET), or put a **Schottky
   diode** in the + wire before the converter, band (cathode) towards the converter: **1N5819** (40 V, 1 A) on
   12 V systems, **MBR1100** (100 V, 1 A) on 24 V and 48 V systems. The diode costs about 0.5 V, which does not
   matter for the converter.

### Steps

1. **Before connecting the board**, switch the converter on and measure its output: it must be **5.0 V** (adjust
   it if it has a screw), with + and − the right way round.
2. Disconnect the battery (take the fuse out), connect the board, put the fuse back in.
3. Do **not** connect a USB cable to a computer while the board is powered from the converter (see below).
   Take the fuse out first if you need USB.
4. Lead the cables through the cable entries (and tighten the glands, if your box has them). Keep the antenna (or its cable) clear of metal.

**Why not USB and the converter at the same time.** The board's `5V` pin is a power **input** that sits directly
on the board's 5 V line, the same line the USB sockets feed (the board's 3.3 V regulator runs from it). On the
Lonely Binary ESP32-S3 N16R8 board each USB-C socket feeds that line through its own Schottky diode, so a USB cable
left plugged in is tolerated as long as nothing else is changed. That stops being true in two cases:

- if the solder pad on the back of the board that joins the USB socket's 5 V to the 5 V line is bridged, the
  converter pushes current straight back into the computer's USB port;
- other ESP32-S3 boards may not have these diodes at all.

And in every case the USB cable joins the computer's ground to the boat's battery negative, so a laptop on a
shore-power charger can carry current through the thin USB ground wire. So: one power source at a time.

### The converter

Use a converter for your system voltage (checked models in `PARTS.md`): for 12 V its input range must cover
10–16 V with margin; for 24 V and 48 V take one rated for at least 60 V input, better 80 V. The Mean Well
DDR-15L-5 (for 24 V and 48 V) is rated up to **75 V input**: use it only on systems whose charging voltage stays
**at or below 65 V**, which leaves 10 V for spikes (48 V lead-acid and LiFePO4 systems charge at about 54–58 V).

**Check:** the monitor starts, joins your Wi-Fi and **Status** shows all your sensors as before.

## 12. Link it to your account

**Cloud** screen: enter your e-mail, press **Link this device**, open the letter (check the Spam folder) and press
**Connect this boat**. The monitor appears in your dashboard at <https://boat.selivanoff.com/app>.

## 13. Calibration

Both are on the **Sensors** screen and are kept when the monitor restarts.

**Current zero** (do this with the sensor clipped on and the pump **off**):

1. Make sure the pump is not running.
2. Press **Calibrate zero (pump off)**.
3. The current now reads 0 A. If the monitor refuses ("too far from 2.5 V"), the sensor is not powered or is
   wired wrong.

**Voltage** (with a multimeter):

1. Measure the battery voltage with your multimeter where the INA226's wires are connected: + where its 1 kΩ
   resistor joins the + wire, − at its `GND` wire.
2. Choose channel **V1**, type the multimeter value **in millivolts** (12.62 V = `12620`) into **measured mV**.
3. Press **Calibrate gain**. V1 now matches your multimeter. The monitor accepts corrections of up to ±20 %; more
   than that means a wiring problem, not a calibration problem.

Also on **Sensors**: set **System voltage** (12, 24, 36 or 48 V). The low and high voltage alarms follow it (for
12 V: below 10.8 V and above 15.0 V); you can change them.

## 14. Test the pump and the water sensor

**Pump:**

1. Run the bilge pump (test switch or lift the float).
2. Within a few seconds **Status** shows the pump as running and counts its run time. (Default: running when more
   than 1.0 A for 1 s, stopped when below 0.6 A for 2 s, alarm if it runs longer than 10 minutes.)
3. Switch the pump off: after a few seconds it shows stopped, and the run appears in the **Log**.

**Water:**

1. Dip both electrodes into a cup of tap water or sea water (distilled water does not conduct and will not work).
2. After about 10 s the monitor shows **water**.
3. Take them out and dry them: about 30 s later it shows dry again.

## 15. Common mistakes

| Symptom | Likely cause | Fix |
|---|---|---|
| Clock, INA226 and humidity all missing | **SDA and SCL swapped**, or `3V3` / `GND` missing on the modules | SDA → pin `8`, SCL → pin `9`; check power on each module |
| One bus module missing | loose wire or no power on the module | check the wires, wait two minutes or restart the monitor |
| Current sensor shows "no sensor signal" | no 5 V on the red wire, signal on the wrong wire, or resistors missing | red → `5V`; yellow → resistors → pin `1`; white not connected |
| Current reads nonsense, pin 1 no longer works | **5 V-range signal straight on a pin**: sensor output connected without the resistors, or the white wire connected | always through the two 10 kΩ resistors; **leave the white (Vref) wire unconnected** |
| Current always 0 A with the pump running | sensor around both pump wires, or not closed | one wire only; click the sensor shut |
| Water sensor shows a wiring fault | electrode touches metal/ground, electrodes touch each other, broken wire | insulate the holder, check the wires |
| Water never detected | electrodes too far apart or dirty, distilled water | 1–2 cm apart, clean the tips |
| V1 is 0 V or "No voltage" | `VBUS` not connected, 1 kΩ resistor not soldered, or the battery − and board GND are not common | connect `VBUS` through 1 kΩ to battery +, join the grounds |
| V1 far from the multimeter | measured at different points, or the 48 V system on an INA226 | measure at `VBUS`/`GND`; INA226 is for 12/24 V only |
| Board does not start from the converter | converter output not 5 V, wrong polarity | measure the output before connecting the board |
| Weak Wi-Fi | antenna not connected or inside a metal box | connect the antenna, use a plastic box or put the antenna outside |
