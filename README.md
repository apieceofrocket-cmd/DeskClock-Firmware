# DeskClock firmware for the "Smart Weather Clock" cube (ESP32-C2)

**by [apieceofrocket](https://github.com/apieceofrocket-cmd)** · open source under GPL-3.0 · if you share or modify it, keep the credit `DeskClock by apieceofrocket` ([NOTICE](NOTICE.md))

**English** | [한국어](README.ko.md)

Custom firmware for the small 1.54" cube clock sold online as **"Smart Weather Clock"** or "desktop weather station"
(ESP32-C2 / ESP8684 chip, 240×240 screen). Once installed, the clock shows an animated robot face, the time, and
what your phone is playing (it dances to the music), all over **Bluetooth**. No Wi-Fi, no cloud.

![Screen layouts](docs/preview_layouts_en.png)

You install it **once**, with either:

- a **USB-TTL adapter** (3.3 V, about $2: CH340, CP2102, FT232 ...), or
- an **ESP32-C3 SuperMini** board (about $3), which this package turns into a flashing adapter that also restarts
  the clock for you, so there's no jumper to move.

You don't need ESP-IDF, Arduino or any programming. The installer is a small Python script that backs up your clock,
checks it's the right hardware, and writes the firmware.

---

## ⚠️ Read this first

- **Make a backup.** The installer saves the clock's original firmware before writing anything (about 10 minutes).
  Keep that file: it's the only way back to the original firmware. It's the manufacturer's software, so keep
  it to yourself (don't upload or share it).
- **Check your hardware.** This firmware is for the board with the **ESP32-C2 (ESP8684)** chip and a 6-pad header
  labelled **`G 9 E 3V3 TX RX`**. The installer stops if it finds a different chip or flash size. Sellers sometimes
  change the board inside, though. If the screen stays black after installing, your board is wired differently:
  restore your backup (see [Going back](#going-back-to-the-original-firmware)).
- **3.3 V only.** Never connect 5 V to the clock. Never power the clock from the adapter's 3V3 **and** its own USB-C
  at the same time.
- You do this at your own risk. Opening the case may void the warranty. This project has no connection to the
  clock's manufacturer or seller.

---

## 1. What you need

| | |
|---|---|
| The clock | ESP32-C2 version, header `G 9 E 3V3 TX RX` |
| A computer | Windows 10/11, macOS or Linux |
| **Either** a USB-TTL adapter | must support **3.3 V** logic (many have a 3.3 V / 5 V switch or jumper: set it to 3.3 V) |
| **or** an ESP32-C3 SuperMini | plus a USB-C **data** cable (some cables only charge) |
| 4–6 jumper wires | Dupont wires. Solder them to the pads, or press header pins against the pads |
| Python 3.9 or newer | free from [python.org](https://www.python.org/downloads/). The launcher sets up everything else |

## 2. Download and set up

1. Download **`DeskClock-Firmware-v1.0.0.zip`** from the link in the video description (GitHub *Releases*).
2. **Extract** the ZIP (right-click → *Extract All* on Windows). Don't run the files from inside the ZIP.
3. Install Python if you don't have it:
   - **Windows**: install from [python.org](https://www.python.org/downloads/) with the default options, or in
     PowerShell run `winget install Python.Python.3.13`.
   - **macOS**: install from [python.org](https://www.python.org/downloads/).
   - **Linux**: `sudo apt install python3 python3-venv` (Debian/Ubuntu). Add yourself to the serial-port group
     once: `sudo usermod -aG dialout $USER`, then log out and back in.
4. Start the installer:
   - **Windows**: double-click **`Start-Windows.bat`**. If Windows shows a security warning
     ("Windows protected your PC": *More info* → *Run anyway*, or "Open File": *Run*), allow it. The file is a
     plain text script; you can open it in Notepad to check.
   - **macOS / Linux**: open a terminal in the extracted folder and run `sh start-mac-linux.sh`.

   The first start downloads [esptool](https://github.com/espressif/esptool) (Espressif's official flashing tool)
   into a private `.venv` folder. This takes about a minute and needs internet. Later starts are instant.

The installer shows its messages in Korean on Korean systems and in English otherwise. Add `--lang en` or
`--lang ko` to choose (Windows: run `Start-Windows.bat --lang en` from a terminal).

## 3. Open the clock and find the header

Open the case (see the video). On the back of the board there's a row of 6 pads labelled
**`G 9 E 3V3 TX RX`**:

| Pad | Meaning |
|---|---|
| `G` | GND (ground) |
| `9` | boot-mode pin. Connected to `G` while the clock starts = **download mode** (screen stays dark) |
| `E` | reset (EN). Touching it to `G` for a moment restarts the clock |
| `3V3` | 3.3 V power |
| `TX` / `RX` | the chip's serial port |

> The clock's own USB-C port is **power only**. You can't flash the firmware through it.

---

## 4A. Install with a USB-TTL adapter

![USB-TTL wiring](docs/wiring-usb-ttl-en.svg)

| Adapter | Clock |
|---|---|
| GND | `G` |
| RXD | `TX` |
| TXD | `RX` |
| 3V3 | `3V3`: **only for power option A** |
| (a jumper wire) | `9` → `G` |

**Power: pick one of these, never both.**

- **Option A**: the adapter powers the clock: connect adapter 3V3 → `3V3`, and leave the clock's USB-C **unplugged**.
- **Option B** (safer with cheap CH340 boards, whose 3.3 V pin can be weak): do **not** connect 3V3. Power the
  clock from its own USB-C.

Steps:

1. Wire everything as above, including the `9` → `G` jumper. Plug the adapter into the computer.
2. Run the installer → choose **USB-TTL adapter** → choose your port (the likely one is marked `<==`).
3. Choose **Install DeskClock firmware**. The installer tells you when to power up the clock (with `9` on `G`):
   plug in the power (option B) or touch `E` to `G` for a moment.
4. Say **yes** to the backup. It takes about 10 minutes.
5. When it asks, restart the clock into download mode once more: keep `9` on `G` and touch `E` to `G` for a
   moment, or unplug and replug the power. Then press Enter.
6. Installing takes about 3–5 minutes.
7. Done. Remove the `9` → `G` jumper, disconnect the adapter, and power the clock from its own USB-C.
   You should see a face and a clock. Close the case.

> **Using another board as the adapter (ESP32-S3 etc.)**: a dev board with its own USB-serial chip (CH340, CP2102)
> next to the USB port (e.g. ESP32 DevKit, the *UART/COM* port of an ESP32-S3 DevKitC) can act as a USB-TTL adapter.
> Tie the board's `EN` to `GND` to hold its own chip in reset, then wire the board's `TX`/`RX` where the table says
> adapter TXD/RXD (in this case TX→TX, RX→RX). Not tested. Boards without a USB-serial chip (C3 SuperMini,
> S3 SuperMini, ...) can't do this; get an ESP32-C3 SuperMini and use **4B** below (its bridge firmware is C3-only).

## 4B. Install with an ESP32-C3 SuperMini (bridge)

The C3 acts as the USB adapter and drives `9` and `E` itself, so the installer can restart the clock whenever it
needs to.

**Step 1: turn the C3 into a bridge (one time).**
Plug **only the C3** into the computer. Run the installer → **Prepare an ESP32-C3 SuperMini as the bridge** →
pick its port (`USB JTAG/serial debug unit`, marked `<==`). If writing fails: hold **BOOT**, press and release
**RST**, release **BOOT**, and try again. If you used the buttons, unplug and replug the C3 once afterwards.

**Step 2: wire the C3 to the clock** (with the C3 unplugged):

![ESP32-C3 wiring](docs/wiring-c3-bridge-en.svg)

| ESP32-C3 SuperMini | Clock |
|---|---|
| GND | `G` |
| 3.3V | `3V3` (the C3 powers the clock, so leave the clock's USB-C **unplugged**) |
| GPIO20, GPIO21 | `TX`, `RX`, either way round (the bridge works out which is which) |
| GPIO6 | `9` |
| GPIO7 | `E` |

**Step 3: install.** Plug the C3 in → run the installer → **ESP32-C3 SuperMini (bridge)** → pick its port →
**Install DeskClock firmware** → **yes** to the backup. Then wait about 15 minutes in total. You don't need to
touch anything: the bridge restarts the clock between steps and starts the new firmware at the end.
Unplug the C3, close the case, and power the clock from its USB-C.

> Tip: on the C3, a short press of **BOOT** restarts the clock into download mode, and a 1-second press restarts it
> normally.

---

## 5. Using the clock

The clock appears as **`DeskClock`** over Bluetooth. It gets the time from your phone each time the phone
connects. Until then it shows `--:--`.

- **Language:** the clock's screen and the app are in English. To switch both to Korean, tap **한국어** at the top of
  the app's first screen; the clock changes as soon as the app is connected to it. Without the app (iPhone basic
  mode) the clock's screen stays in English.
- **iPhone** works without the app: once paired, the clock shows the time and whatever any music or video app is
  playing. To pair, tap **DeskClock** in *Settings → Bluetooth* and confirm. Recent iOS versions often don't list
  it there. In that case, connect to **DeskClock** once from a free Bluetooth app such as *nRF Connect*, wait a few
  seconds, and accept the pairing request that pops up.
  iPhone users run the clock in **basic mode**: the default screens (face on top, the clock below, replaced by the playing track while music plays), the face
  dances to music, and iPhone notifications (calls, messages, ...) pop up. If notifications don't show, open
  *Settings → Bluetooth → DeskClock (i)* and turn on **Share System Notifications**.
- **Android (Galaxy etc.)** needs the **DeskClock app** to send the time and what's playing. It is not on the Play
  Store: download **`DeskClock-1.0.0.apk`** on the phone from the link in the video description (GitHub *Releases*).
  1. Download the APK in the phone's browser and tap *Open*.
  2. If Android warns about unknown apps, tap *Settings* → **Allow from this source** (Chrome or My Files), go back,
     tap *Install*.
  3. If it says the install is not recommended, tap **Install anyway**.
  - **If it then says "App not installed"**, Google Play Protect blocked it: DeskClock uses notification access to read
    what's playing, and Play Protect blocks such apps when they don't come from the store. Turn it off just for the
    install: *Play Store* → profile picture → **Play Protect** → gear → turn off **Scan apps with Play Protect** →
    install the APK again → turn it **back on** in the same place. The app stays installed.
  4. Open the app, allow the permissions (nearby devices, notifications), and tap DeskClock on the **Connect** tab.
     To show what is playing, turn on DeskClock under **Notification access** as the same tab explains.
  5. On the **Connect** tab, tap *Allow* under "Stay connected when the app is closed".
  To update, install the new APK the same way; your settings are kept.
- In the app you can pick faces, music reactions, notifications and lyrics, weather, and the **screen layout**. You
  design two screens: the **normal screen** and the **music screen** the clock switches to while music plays. On the
  screen tab, **long-press a widget in the widget list and drag it onto the screen**, like home screen widgets on a
  phone (face, clock, music, weather, lyrics, notifications, analog clock, D-day, memo, calendar, rhythm bars). Drop
  it on an empty spot to put it there, near the edge of another widget to put it beside it, or on the middle of one
  to replace it; the screen shows where it will land before you let go. Drag widgets to move them, drag a corner to
  resize, up to 6 per screen, and tap *Apply* to update the clock right away.

![Faces](docs/preview_faces.png)

## Going back to the original firmware

Wire the clock as for installing. Run the installer → your connection type → **Restore a backup** → pick the
`backup_….bin` file in the `backups` folder. This takes about 5–6 minutes. Then restart the clock normally
(USB-TTL: remove `9` → `G` and power-cycle).

## Troubleshooting

| Problem | What to do |
|---|---|
| No port in the list | Use a data USB cable. Install the adapter driver: [CH340](https://www.wch-ic.com/downloads/CH341SER_EXE.html) · [CP210x](https://www.silabs.com/developer-tools/usb-to-uart-bridge-vcp-drivers). The C3 needs no driver |
| Port disappears right after plugging in (Ubuntu) | The `brltty` package grabs CH340 adapters: `sudo apt remove brltty` |
| "Could not talk to the clock" (USB-TTL) | TX/RX must cross (adapter TXD → clock RX). Check GND. The adapter must be on 3.3 V. Restart the clock with `9` on `G`. The clock talks at 74880 baud: old CP2102 chips can't hit that speed exactly. CH340, FT232 and CP2102N can |
| "No answer from the DeskClock bridge" | Wrong port, or the C3 hasn't had step 1 yet. Close the Arduino IDE and any serial monitors |
| "The bridge does not hear the clock" | Check the `G`, `3V3`, `9` → GPIO6 and `E` → GPIO7 wires |
| "The port is busy" | Another program has the port open. Close it, or unplug and replug the adapter |
| "This is not the clock this firmware is for" | Different chip or flash size: don't use this firmware. Nothing was written |
| Writing stopped halfway | Nothing is broken: the chip's built-in loader can't be overwritten. Fix the wiring and run **Install** again |
| Screen black after installing | Different board version. **Restore your backup** |
| Wrong colours or a noisy screen | Different panel. Restore your backup and report your board version (photo of the board) |

## For advanced users: manual esptool commands

The firmware is one merged image written at address `0x0`. Because of the clock's 26 MHz crystal, its download
mode runs at **74880 baud**, and writing must use the ROM loader (`--no-stub`): the esptool stub times out.

```sh
# USB-TTL adapter (clock in download mode)
python -m esptool --chip esp32c2 -p PORT -b 74880 --before no_reset --after no_reset read_flash 0 ALL backup.bin
python -m esptool --chip esp32c2 -p PORT -b 74880 --before no_reset --after no_reset --no-stub write_flash -z 0x0 firmware/deskclock_c2_v1.0.0.bin

# ESP32-C3 bridge: always -b 115200 and no_reset (the bridge sets the real speed; DTR/RTS would reset the C3).
# First short-press BOOT on the C3: that restarts the clock into download mode.
python -m esptool --chip esp32c2 -p PORT -b 115200 --before no_reset --after no_reset --no-stub write_flash -z 0x0 firmware/deskclock_c2_v1.0.0.bin

# The bridge firmware itself (C3 on its own USB)
python -m esptool --chip esp32c3 -p PORT write_flash 0x0 firmware/bridge_c3_supermini_v1.0.0.bin
```

The installer also has a command line: `python tool/flash.py --help`
(for example `python tool/flash.py install --mode bridge --port COM7`).

Checksums are in `firmware/SHA256SUMS.txt`. The installer checks them before writing.

## What's in this package

```
Start-Windows.bat           Windows launcher (double-click)
start-mac-linux.sh          macOS / Linux launcher
firmware/
  deskclock_c2_v1.0.0.bin          the clock firmware (ESP32-C2, write at 0x0)
  bridge_c3_supermini_v1.0.0.bin   bridge firmware for an ESP32-C3 SuperMini (write at 0x0)
  SHA256SUMS.txt
tool/flash.py               the installer (plain Python, you can read it)
tool/requirements.txt       esptool 4.14.0, pyserial
docs/                       pictures, font licence
source/                     full source code of both firmwares (see source/README.md)
LICENSE                     GPL-3.0
NOTICE.md                   author credit and the additional terms (keep it in every copy)
THIRD_PARTY_NOTICES.md      ESP-IDF, NimBLE, FreeRTOS, Noto Sans KR, esptool
backups/                    created by the installer: your clock's original firmware
```

## Licence and credit

**DeskClock by apieceofrocket.** Copyright (C) 2026 apieceofrocket.

DeskClock is open source under the [GNU GPL 3.0](LICENSE) (GPL-3.0-only), with additional terms in
[NOTICE.md](NOTICE.md). In short:

- You may use, study, change and share it, also in modified form, as long as your version stays under the same
  licence and comes with its source code.
- **Keep the credit.** Every copy and modified version must keep `DeskClock by apieceofrocket` and the link to
  this repository: in `NOTICE.md`, in the source file headers and in the README that comes with it. You can add
  your own name for your changes, but you can't remove the original credit or present the work as yours.
- When you share it on a page or show it in a video, please put the credit and the link in the description too.

It is provided free of charge, as is, without any warranty. Third-party parts (ESP-IDF, NimBLE, FreeRTOS,
Noto Sans KR, esptool) keep their own licences: see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
This repository contains none of the clock's original firmware.

"Smart Weather Clock" and similar names only identify the hardware this works on. This project is not affiliated
with, made or endorsed by the clock's manufacturer or seller.
