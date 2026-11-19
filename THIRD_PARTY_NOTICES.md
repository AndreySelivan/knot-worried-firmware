# Third-party notices

The source code in this repository is MIT-licensed (`LICENSE`). The **built firmware image** (the `.bin` / `.ymfw`
files and the factory image offered at <https://boat.selivanoff.com/downloads>) also contains third-party code that is
compiled in or linked from the Arduino-ESP32 core. This file lists it, with versions, licenses and sources, and what
their licenses ask for when the built image is distributed.

The list was made for firmware 3.5.8 from the linker map of a clean build (`build/central/*.map`) with
Arduino-ESP32 core 3.3.12. Items marked **[check]** were not verified against the upstream license files and should be
confirmed before relying on this list. This is not legal advice.

## Compiled into the firmware image

| Component | Version | License | Source |
|---|---|---|---|
| Arduino-ESP32 core (`cores/esp32`: Arduino API, `HWCDC`, `HardwareSerial`, `Esp`, …) | 3.3.12 | LGPL-2.1-or-later **[check: per-file headers]** | <https://github.com/espressif/arduino-esp32/tree/3.3.12> |
| Arduino-ESP32 libraries used: WiFi, Network, WebServer, DNSServer, Update, FS, LittleFS, Wire, Hash, AsyncUDP (compiled; linked only where referenced) | 3.3.12 | LGPL-2.1-or-later (some files carry their own permissive headers) **[check]** | same repository, `libraries/` |
| ESP-IDF (FreeRTOS port, drivers, Wi-Fi and network glue, `esp_http_client`, `esp-tls`, `esp_crt_bundle`, NVS, OTA, partitions, bootloader support, `esp_https_ota`, core dump, …) | v5.5.5 (b774170ff46) | Apache-2.0 | <https://github.com/espressif/esp-idf/tree/v5.5.5> |
| Mbed TLS (`libmbedcrypto`, `libmbedtls`, `libmbedx509`; TLS, SHA-256, ECDSA P-256) | 3.6.6 (ESP-IDF fork) | Apache-2.0 (upstream is dual Apache-2.0 / GPL-2.0-or-later; used under Apache-2.0) | <https://github.com/espressif/mbedtls>, <https://github.com/Mbed-TLS/mbedtls> |
| FreeRTOS kernel (ESP-IDF port) | V10.5.1 | MIT | <https://github.com/espressif/esp-idf/tree/v5.5.5/components/freertos> |
| lwIP TCP/IP stack (ESP-IDF fork) | 2.2.0 | BSD-3-Clause | <https://github.com/espressif/esp-lwip> |
| wpa_supplicant (ESP-IDF port, Wi-Fi security) | as in ESP-IDF v5.5.5 | BSD-3-Clause **[check]** | <https://github.com/espressif/esp-idf/tree/v5.5.5/components/wpa_supplicant> |
| Wi-Fi, PHY, coexistence and related binary libraries (`libnet80211`, `libpp`, `libphy`, `libcoexist`, `libsmartconfig`, `libespnow`, `libmesh`, `libbtbb`) | as shipped with ESP-IDF v5.5.5 / core 3.3.12 | Espressif binary libraries, distributed with ESP-IDF; license **[check: esp32-wifi-lib and esp-phy-lib repositories]** | <https://github.com/espressif/esp32-wifi-lib>, <https://github.com/espressif/esp-phy-lib> |
| esp_littlefs (joltwallet) with littlefs | 1.22.3 | MIT (esp_littlefs), BSD-3-Clause (littlefs) | <https://github.com/joltwallet/esp_littlefs>, <https://github.com/littlefs-project/littlefs> |
| cJSON (via ESP-IDF components) | 1.7.19 | MIT | <https://github.com/DaveGamble/cJSON> |
| network_provisioning, protocomm, ESP SRP (pulled in by the WiFi library) | 1.0.2 (network_provisioning) | Apache-2.0 | <https://github.com/espressif/idf-extra-components>, ESP-IDF `components/protocomm` |
| protobuf-c (used by protocomm) | as in ESP-IDF v5.5.5 | BSD-2-Clause **[check]** | <https://github.com/protobuf-c/protobuf-c> |
| esp_diagnostics (Insights helpers linked by the core) | 1.3.4 | Apache-2.0 | <https://github.com/espressif/esp-insights> |
| http_parser (used by `esp_http_client`) | as in ESP-IDF v5.5.5 | MIT | <https://github.com/nodejs/http-parser> |
| Mozilla CA certificate bundle (`esp_crt_bundle`, the root certificates used to check the server's TLS certificate) | as shipped with core 3.3.12 | MPL-2.0 (certificate data from Mozilla NSS) **[check]** | <https://wiki.mozilla.org/CA/Included_Certificates>, ESP-IDF `components/mbedtls/esp_crt_bundle` |
| newlib C library (Espressif build) | 4.3.0 | BSD-style and similar permissive licenses (see `COPYING.NEWLIB`) **[check]** | <https://github.com/espressif/newlib-esp32> |
| GCC runtime: libgcc, libstdc++ | GCC 14.2.0 (esp-14.2.0_20260121) | GPL-3.0 with the GCC Runtime Library Exception (no conditions on the compiled firmware) | <https://github.com/espressif/crosstool-NG>, <https://gcc.gnu.org> |
| Second-stage bootloader, partition table, `boot_app0.bin` (in the factory image) | from ESP-IDF v5.5.5 / core 3.3.12 | Apache-2.0 **[check: boot_app0.bin]** | ESP-IDF `components/bootloader`, arduino-esp32 `tools/partitions` |

No code from other projects was copied into the source files of this repository: the sensor drivers (DS3231,
INA226, ADS1115, SHT, DS18B20/1-Wire), CRC-8/CRC-16 and the test-only SHA-256 are written from the chip data sheets and
the public algorithm specifications **[check: kept as a statement of the author; no snippet search was done]**.
No Arduino libraries outside the core are used.

## Used to build, sign and test (not inside the image)

| Tool | Version used | License | Source |
|---|---|---|---|
| arduino-cli | 1.5.1 | GPL-3.0 | <https://github.com/arduino/arduino-cli> |
| Xtensa GCC toolchain (crosstool-NG) | esp-14.2.0_20260121 | GPL-3.0 (with runtime exception for the libraries above) | <https://github.com/espressif/crosstool-NG> |
| esptool (writes the image, builds the merged image) | 5.3.1 | GPL-2.0-or-later | <https://github.com/espressif/esptool> |
| Python 3 (build scripts, signing and checking tools, standard library only) | 3.x | PSF-2.0 | <https://www.python.org> |
| OpenSSL (signing key creation and signatures, through `openssl` command line) | 3.x | Apache-2.0 | <https://www.openssl.org> |
| C++ compiler for the host tests (clang or gcc) | system | Apache-2.0 with LLVM exception / GPL-3.0 | — |
| macOS JavaScriptCore via `osascript` (page tests) | system | Apple | — |

The tools are not part of the firmware, so their licenses put no conditions on the built image.

## What to do when distributing the built image (for example from the /flash page)

**[check: all of this is a non-lawyer summary]**

1. **Keep this notice and the license texts with the image.** Apache-2.0 (ESP-IDF, Mbed TLS, network_provisioning,
   esp_diagnostics), MIT (FreeRTOS, cJSON, esp_littlefs, http_parser), BSD (lwIP, littlefs, wpa_supplicant,
   protobuf-c, newlib) all require that the copyright and license notices travel with binary copies. Practical way:
   link this file and the upstream license texts from the download page and from the unit's documentation.
2. **Apache-2.0:** include a copy of the license, keep any `NOTICE` file contents of the components (ESP-IDF and Mbed
   TLS: check whether their releases carry a `NOTICE` file), and mark modified files if you modify those components
   (this project does not modify them).
3. **LGPL-2.1 (Arduino-ESP32 core and libraries), statically linked into the image.** Whoever distributes the image
   must (a) say that the image contains the LGPL library and include the LGPL-2.1 text, (b) give access to the
   library's source code (the exact version, 3.3.12; a link to the upstream tag is common practice, a written offer or
   own copy is the safer form), and (c) let users relink the application with a modified library. Publishing this
   repository's full source and build instructions with pinned versions (`build.sh` pins core 3.3.12) is the usual way
   to meet (c). Keep this repository public and matching each distributed release (tag `v<version>`).
4. **MPL-2.0 (CA certificate bundle), if it applies:** say where the source form of the covered files (the certificate
   list) can be obtained, and keep its license notice.
5. **Espressif binary libraries:** check the license in the esp32-wifi-lib and esp-phy-lib repositories for any
   redistribution terms (they are redistributed with ESP-IDF itself).
6. **GPL tools (arduino-cli, esptool, GCC):** they are not distributed with the image. If the /flash page serves a
   browser installer (for example esptool-js or ESP Web Tools, both Apache-2.0 **[check which one is used]**), its
   own license notice should appear on that page.
7. **Trademarks:** "Arduino", "Espressif" and "ESP32" are trademarks of their owners; the Knot Worried name and logo
   are not licensed under MIT (see `README.md`).
