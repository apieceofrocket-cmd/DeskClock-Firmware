# SPDX-License-Identifier: GPL-3.0-only
# DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
# Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
# this attribution must be kept unchanged in every copy and modified version.

"""Control the ESP32-C3 bridge (bridge-c3 firmware) from the PC.

  python bridge.py COM7 download          clock restarts into download mode, bridge at 74880 baud (for esptool)
  python bridge.py COM7 run               clock restarts normally, bridge at 74880 baud (its log)
  python bridge.py COM7 run monitor       ... and print the clock's log until Ctrl+C
  python bridge.py COM7 status            which pin is the clock's TX, current mode
  python bridge.py COM7 baud=74880        set the bridge's UART speed by hand

The port is opened with DTR/RTS low: on the C3's built-in USB those lines reset the C3 itself.
"""
import sys
import time

import serial

# The clock has a 26 MHz crystal: its ROM (download mode) runs at 74880 instead of 115200,
# and ESP-IDF sets the firmware's log to 74880 too (CONFIG_ESP_CONSOLE_UART_BAUDRATE).
DOWNLOAD_BAUD = 74880
RUN_BAUD = 74880


def send(port, cmd, wait=2.5):
    port.write(("@@bridge:%s@@" % cmd).encode())
    port.flush()
    end = time.time() + wait
    out = b""
    while time.time() < end:
        out += port.read(512)
    return out.decode("ascii", "backslashreplace")


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    sys.stdout.reconfigure(errors="replace")   # Korean Windows console (cp949) can't print every byte
    port = serial.Serial()
    port.port = sys.argv[1]
    port.baudrate = 115200
    port.timeout = 0.3
    port.dtr = False
    port.rts = False
    port.open()
    time.sleep(0.2)
    port.reset_input_buffer()

    for cmd in sys.argv[2:]:
        if cmd == "download":
            print(send(port, "baud=%d" % DOWNLOAD_BAUD, 0.5).strip())
            print(send(port, "download").strip())
        elif cmd == "run":
            print(send(port, "baud=%d" % RUN_BAUD, 0.5).strip())
            print(send(port, "run", 0.5).strip())
        elif cmd == "monitor":
            print("--- clock log (Ctrl+C to stop) ---")
            try:
                while True:
                    data = port.read(512)
                    if data:
                        sys.stdout.write(data.decode("utf-8", "replace"))
                        sys.stdout.flush()
            except KeyboardInterrupt:
                pass
        else:
            print(send(port, cmd).strip())
    port.close()


if __name__ == "__main__":
    main()
