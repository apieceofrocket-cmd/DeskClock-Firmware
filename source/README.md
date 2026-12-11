# DeskClock source code

**DeskClock by apieceofrocket** - GPL-3.0-only with additional terms: see [../NOTICE.md](../NOTICE.md).
Keep the header at the top of each file and the NOTICE file in every copy or modified version.

This is the source of the two binaries in `../firmware/` (v1.0.0).

| Folder | What |
|---|---|
| `firmware-iphone/` | the clock firmware (ESP32-C2): robot face, widgets, Bluetooth LE link to the phone → `deskclock_c2_v1.0.0.bin` |
| `components/board/` | LCD driver and pin settings (`board.h`) used by the clock firmware |
| `firmware-iphone/font/font.bin` | the font pack written to the `font` partition (made by `tools/make_font.py` from Noto Sans KR, OFL-1.1) |
| `firmware-iphone/tools/` | Python tools: font pack, face and screen previews |
| `bridge-c3/` | ESP32-C3 SuperMini bridge firmware → `bridge_c3_supermini_v1.0.0.bin`, and `bridge.py` to control it |

## Build

Needs [ESP-IDF v5.5](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c2/get-started/).

```sh
cd firmware-iphone
idf.py set-target esp32c2
idf.py build
idf.py -p PORT flash        # also writes font/font.bin into the font partition
```

```sh
cd bridge-c3
idf.py set-target esp32c3
idf.py build
```

The clock has a 26 MHz crystal (set in `sdkconfig.defaults`). To rebuild the font pack, put
`NotoSansKR-Regular.otf` and `NotoSansKR-Bold.otf` from [Google Fonts](https://fonts.google.com/noto/specimen/Noto+Sans+KR)
in `firmware-iphone/tools/fonts/` and run `python tools/make_font.py`.
