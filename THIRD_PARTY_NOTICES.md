# Third-party notices

The source code in this repository is MIT-licensed (`LICENSE`). The **built firmware image** (the `.bin` / `.ymfw`
files and the factory image offered at <https://boat.selivanoff.com/downloads>) also contains third-party code that is
compiled in or linked from the Arduino-ESP32 core. This file lists it with versions, licenses and sources, and what
those licenses ask for when the built image is distributed.

The list was made for firmware 3.5.10 from the linker map of a clean build (`build/central/*.map`) with the
Arduino-ESP32 core 3.3.12. Licenses were taken from the license files and `SPDX-License-Identifier` / license headers
in the installed core, its precompiled ESP-IDF headers and toolchain (`share/licenses`), and from the license files of
the upstream repositories linked below. This is a summary, not legal advice.

## Compiled into the firmware image

| Component | Version | License | Source |
|---|---|---|---|
| Arduino-ESP32 core (`cores/esp32`) and the core libraries used: WiFi, Network, WebServer, DNSServer, Update, FS, LittleFS, Wire, Hash, AsyncUDP | 3.3.12 | LGPL-2.1 (repository license; files with an LGPL header say "version 2.1 of the License, or (at your option) any later version"); some files are Apache-2.0 or MIT by their own headers | <https://github.com/espressif/arduino-esp32/tree/3.3.12> |
| ESP-IDF (FreeRTOS port, drivers, Wi-Fi and network glue, `esp_http_client`, `esp-tls`, `esp_crt_bundle`, NVS, OTA, partitions, bootloader, core dump, …) | v5.5.5 (b774170ff46) | Apache-2.0 | <https://github.com/espressif/esp-idf/tree/v5.5.5> |
| Mbed TLS (TLS, SHA-256, ECDSA P-256) | 3.6.6 | Apache-2.0 OR GPL-2.0-or-later (used under Apache-2.0) | <https://github.com/Mbed-TLS/mbedtls/tree/v3.6.6>, Espressif fork <https://github.com/espressif/mbedtls> |
| FreeRTOS kernel (ESP-IDF port) | V10.5.1 | MIT (port files Apache-2.0) | <https://github.com/espressif/esp-idf/tree/v5.5.5/components/freertos> |
| lwIP TCP/IP stack (ESP-IDF fork) | 2.2.0 | BSD-3-Clause (ESP-IDF port files Apache-2.0) | <https://github.com/espressif/esp-lwip> |
| wpa_supplicant (ESP-IDF port) | as in ESP-IDF v5.5.5 | BSD (upstream uses only the BSD license option; ESP-IDF glue Apache-2.0) | <https://github.com/espressif/esp-idf/tree/v5.5.5/components/wpa_supplicant> |
| Wi-Fi binary libraries (`libnet80211`, `libpp`, `libcoexist`, `libsmartconfig`, `libespnow`, `libmesh`) | as shipped with core 3.3.12 | Apache-2.0 ("the same license as the parent esp-idf project") | <https://github.com/espressif/esp32-wifi-lib> |
| PHY binary libraries (`libphy`, `libbtbb`) | as shipped with core 3.3.12 | Apache-2.0 ("the same license as the parent esp-idf project") | <https://github.com/espressif/esp-phy-lib> |
| esp_littlefs with littlefs | 1.22.3 | MIT (esp_littlefs), BSD-3-Clause (littlefs) | <https://github.com/joltwallet/esp_littlefs>, <https://github.com/littlefs-project/littlefs> |
| cJSON | 1.7.19 | MIT | <https://github.com/DaveGamble/cJSON> |
| network_provisioning, protocomm (pulled in by the WiFi library) | 1.0.2 (network_provisioning) | Apache-2.0 | <https://github.com/espressif/idf-extra-components>, ESP-IDF `components/protocomm` |
| protobuf-c (used by protocomm) | as in ESP-IDF v5.5.5 | BSD-2-Clause | <https://github.com/protobuf-c/protobuf-c> |
| esp_diagnostics (linked by the core) | 1.3.4 | Apache-2.0 | <https://github.com/espressif/esp-insights> |
| http_parser (used by `esp_http_client`) | as in ESP-IDF v5.5.5 | MIT | <https://github.com/nodejs/http-parser> |
| Root CA certificate list used to check the server's TLS certificate (`esp_crt_bundle`) | as shipped with core 3.3.12 | ESP-IDF code Apache-2.0; the certificate list comes from Mozilla's NSS root store (curl CA extract) | ESP-IDF `components/mbedtls/esp_crt_bundle`, <https://curl.se/docs/caextract.html> |
| newlib C library (`CONFIG_LIBC_NEWLIB`, Espressif toolchain) | 4.3.0 | a collection of BSD-style and similar permissive licenses, listed in the toolchain's `COPYING.NEWLIB` | <https://github.com/espressif/newlib-esp32> |
| GCC runtime: libgcc, libstdc++ | GCC 14.2.0 (esp-14.2.0_20260121) | GPL-3.0 with the GCC Runtime Library Exception 3.1 (no conditions on the compiled firmware) | <https://github.com/espressif/crosstool-NG>, <https://gcc.gnu.org> |
| Factory image only: second-stage bootloader and partition table (ESP-IDF), `boot_app0.bin` (arduino-esp32 `tools/partitions`) | ESP-IDF v5.5.5, core 3.3.12 | bootloader and partition table: Apache-2.0 | ESP-IDF `components/bootloader`, <https://github.com/espressif/arduino-esp32/tree/3.3.12/tools/partitions> |

The sensor drivers (DS3231, INA226, ADS1115, SHT, DS18B20/1-Wire), CRC-8/CRC-16 and the test-only SHA-256 are part of
this repository (MIT). No Arduino libraries outside the core are used.

## Used to build, sign and test (not inside the image)

| Tool | Version used | License | Source |
|---|---|---|---|
| arduino-cli | 1.5.1 | GPL-3.0 | <https://github.com/arduino/arduino-cli> |
| Xtensa GCC toolchain (crosstool-NG) | esp-14.2.0_20260121 | GPL-3.0 (runtime libraries above under the runtime exception) | <https://github.com/espressif/crosstool-NG> |
| esptool | 5.3.1 | GPL-2.0-or-later | <https://github.com/espressif/esptool> |
| Python 3 (build scripts and tools, standard library only) | 3.x | PSF-2.0 | <https://www.python.org> |
| OpenSSL (`openssl` command line, keys and signatures) | 3.x | Apache-2.0 | <https://www.openssl.org> |
| C++ compiler for the host tests | system clang or gcc | Apache-2.0 with LLVM exception / GPL-3.0 | — |
| macOS JavaScriptCore via `osascript` (page tests) | system | Apple | — |

The tools are not part of the firmware, so their licenses put no conditions on the built image.

## What distributing the built image asks for (for example from the /flash page)

1. **Keep the notices with the image.** Apache-2.0, MIT and the BSD licenses above require the copyright and license
   notices to accompany binary copies. Practical way: link this file and the upstream license texts from the download
   page.
2. **Apache-2.0** (ESP-IDF, Mbed TLS, Wi-Fi and PHY libraries, network_provisioning, esp_diagnostics): give a copy of
   the license and keep attribution notices. Neither the ESP-IDF v5.5.5 nor the Mbed TLS v3.6.6 repository has a
   `NOTICE` file at its root. Modified files would have to be marked; this project does not modify these components.
3. **LGPL-2.1** (Arduino-ESP32 core and libraries, linked into the image). Section 6 of the license: say that the image
   uses the library and that it is covered by the LGPL, include the license text, and let users obtain the library
   source and relink the application with a modified library. This repository provides the full application source
   and build instructions with the core version pinned (`build.sh` requires 3.3.12); keep it public and matching each
   distributed release (tag `v<version>`), and point to the core source of that version.
4. **GPL tools** (arduino-cli, esptool, GCC) are not distributed with the image.
5. **Trademarks:** "Arduino", "Espressif" and "ESP32" are trademarks of their owners; the Knot Worried name and logo
   are not licensed under MIT (see `README.md`).
