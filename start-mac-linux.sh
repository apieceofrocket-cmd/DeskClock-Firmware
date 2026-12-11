#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
# Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
# this attribution must be kept unchanged in every copy and modified version.

# DeskClock firmware installer - macOS / Linux launcher.
# Run in a terminal:  sh start-mac-linux.sh
cd "$(dirname "$0")" || exit 1
if ! command -v python3 >/dev/null 2>&1; then
    echo "Python 3 is not installed. macOS: https://www.python.org/downloads/  Linux: sudo apt install python3 python3-venv"
    exit 1
fi
if [ ! -x .venv/bin/python ]; then
    echo "First run: setting up (needs internet, about 1 minute)..."
    python3 -m venv .venv || { echo "Could not create a Python venv. On Debian/Ubuntu: sudo apt install python3-venv"; exit 1; }
fi
if ! .venv/bin/python -c "import esptool, serial" >/dev/null 2>&1; then
    .venv/bin/python -m pip install --disable-pip-version-check -q -r tool/requirements.txt || { echo "Installing esptool failed. Check the internet connection and run again."; exit 1; }
fi
exec .venv/bin/python tool/flash.py "$@"
