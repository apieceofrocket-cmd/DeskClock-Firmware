#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
# Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
# this attribution must be kept unchanged in every copy and modified version.

"""Writes a still of every idle expression (and every dance) for the phone app's pickers:
../../app/assets/faces/idle_NN.png, dance_<style>.png (240 x 132, the face panel only)."""
import os

from PIL import Image

import face_sim
import preview_ui

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "..", "app", "assets", "faces")
W, FH = 240, face_sim.FACE_PANEL_H


def face_only(face, t, music=None):
    face.place(0, 0, face_sim.LCD_W, FH)
    face.step(t, 12, music)
    buf = {(x, y): face_sim.rgb565(*preview_ui.BG) for y in range(FH) for x in range(W)}
    face.render(buf)
    img = Image.new("RGB", (W, FH))
    px = img.load()
    for (x, y), c in buf.items():
        px[x, y] = face_sim.from565(c)
    return img


def main():
    os.makedirs(OUT, exist_ok=True)
    for i, name in enumerate(face_sim.IDLE_NAMES):
        face = face_sim.Face(0.0, seed=5, script=[(name, 30.0)])
        face.t_end = 0.2
        t, img = 0.0, None
        while t < 6.0:
            img = face_only(face, t)
            if face_sim.NAMES[face.cur] == name and t > 2.0 and not face.blinking:
                break
            t += 1 / 15
        img.save(os.path.join(OUT, f"idle_{i:02d}.png"))
    face = face_sim.Face(0.0, seed=7)
    for k, style in enumerate(face_sim.STYLE_NAMES):
        start = 10.0 * (k + 1)
        t = start
        while t < start + 3.2:
            img = face_only(face, t, dict(playing=True, style=k, beat=(t - start) * 2, seq=1))
            t += 1 / 15
        img.save(os.path.join(OUT, f"dance_{style}.png"))
    print("wrote", OUT)


if __name__ == "__main__":
    main()
