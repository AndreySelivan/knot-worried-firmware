# Contributing

Thank you for your interest. This is a small project with one maintainer; please read this before you spend time
on a change.

- **Ideas, bugs and questions:** open a GitHub Issue (or use <https://boat.selivanoff.com/contact>). For larger changes,
  open an Issue first and describe the problem before writing code. Security problems go through `SECURITY.md`,
  not Issues.
- **Building:** `./build.sh central` (Arduino-ESP32 core exactly 3.3.12, see `README.md`). The build fails on any
  warning in the project code; keep it at zero warnings.
- **Tests:** `tests/host/run.sh` must pass (it builds with `-Werror` and the sanitizers); on macOS also
  `tests/page/run.sh` when you change the web page (`firmware/central/src/app/index_html.h`). New logic in
  `src/core/` comes with host tests.
- **Style:** follow the code around your change: C++17, two-space indent, lines up to about 120 characters, no new
  Arduino libraries outside the core. Logic that does not need hardware goes in
  `src/core/` (no Arduino or ESP-IDF includes, so it can be tested on a computer); hardware adapters in
  `src/platform/`; tasks and the web page in `src/app/`. Never print secrets (passwords, keys) to the serial port or
  the log.
- **Formats are fixed:** log record types in `docs/EVENT_TYPES.json` are never renumbered or removed; the server
  protocol follows `docs/SERVER_API.md`; settings keep their NVS keys.
- **Licensing:** contributions are accepted under the MIT license of this repository. Do not submit code you may not
  license that way.
- The maintainer decides what is merged and when; a well-made change may still be declined if it does not fit the
  project. Official firmware is built and signed only by the maintainer.
