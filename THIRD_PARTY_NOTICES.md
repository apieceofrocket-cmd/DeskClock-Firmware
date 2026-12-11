# Third-party software

DeskClock's own code is by apieceofrocket (see [NOTICE.md](NOTICE.md) and [LICENSE](LICENSE)).
The firmware binaries also contain, or the installer uses, the following third-party software, each under its
own licence. All of them allow this use.

| Software | Where | Licence |
|---|---|---|
| [ESP-IDF](https://github.com/espressif/esp-idf) v5.5 by Espressif Systems | linked into both firmware binaries | Apache-2.0 |
| NimBLE (Apache Mynewt), part of ESP-IDF | Bluetooth stack in the clock firmware | Apache-2.0 |
| FreeRTOS kernel, part of ESP-IDF | both firmware binaries | MIT |
| newlib and other ESP-IDF components | both firmware binaries | BSD-style / see ESP-IDF's [copyrights page](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c2/COPYRIGHT.html) |
| [Noto Sans KR](https://fonts.google.com/noto/specimen/Noto+Sans+KR) by Google | glyphs converted into the clock's font pack | SIL Open Font License 1.1, [docs/LICENSE-OFL.txt](docs/LICENSE-OFL.txt) |
| [esptool](https://github.com/espressif/esptool) by Espressif Systems | used by the installer; downloaded by pip, not included here | GPL-2.0-or-later |
| [pyserial](https://github.com/pyserial/pyserial) | used by the installer; downloaded by pip, not included here | BSD-3-Clause |

The full text of the Apache License 2.0 is at <https://www.apache.org/licenses/LICENSE-2.0>.

## Not included

This repository does **not** contain any part of the clock's original (stock) firmware. The installer saves your
own clock's original firmware to `backups/` on your computer only; that file belongs to the clock's manufacturer,
so please don't upload or share it.
