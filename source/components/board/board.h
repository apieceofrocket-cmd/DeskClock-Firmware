// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

#pragma once

// LCD wiring of the "Smart weather clock" cube (ESP32-C2 / ESP8684, ST7789V 240x240).
// Read out of the stock firmware (TFT_eSPI): SCLK 1, MOSI 2, DC 0, RST 3, BL 5 (PWM), CS tied to GND.
// GPIO18 is a push button (INPUT_PULLUP) in the stock firmware. The community ESPHome pin map did not fit this unit.
#define LCD_PIN_SCLK        1
#define LCD_PIN_MOSI        2
#define LCD_PIN_DC          0
#define LCD_PIN_RST         3
#define LCD_PIN_CS          (-1)
#define LCD_PIN_BL          5
#define LCD_BL_ACTIVE_LOW   0       // PWM, higher duty = brighter

#define LCD_SPI_MODE        3       // needed because CS is not used
#define LCD_PCLK_HZ         (40 * 1000 * 1000)   // lower to 26 MHz if the picture is garbled
#define LCD_W               240
#define LCD_H               240
#define LCD_INVERT_COLOR    1       // if black looks white, set to 0
#define LCD_BGR             1       // if red and blue are swapped, flip this
#define LCD_GAP_X           0
#define LCD_GAP_Y           0

#define LCD_DEFAULT_BRIGHTNESS 80   // percent
