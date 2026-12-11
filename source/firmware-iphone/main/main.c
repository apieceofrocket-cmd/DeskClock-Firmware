// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

// Desk clock, Bluetooth edition: an animated face on top; below it the clock, or what is playing
// on a connected iPhone / PC / Android phone (Bluetooth LE, see ble.c).
// Products are flashed once at the factory (README "공장 출고"); customers only change settings from the app over
// Bluetooth (settings.c, kept in flash). Development updates go over USB through the ESP32-C3 bridge. No Wi-Fi mode.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "lcd.h"
#include "font.h"
#include "media.h"
#include "ble.h"
#include "settings.h"
#include "notify.h"
#include "lyrics.h"
#include "ui.h"

void app_main(void)
{
    esp_log_level_set("*", ESP_LOG_INFO);   // only the clock's own info lines are built in
    esp_err_t err = nvs_flash_init();   // also holds the Bluetooth pairing keys
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    lcd_init();
    bool font_ok = font_init();
    media_init();
    notify_init();
    lyrics_init();
    settings_init();
    ble_start();
    ESP_LOGI("main", "free heap with Bluetooth: %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_DEFAULT));
    ui_run(font_ok);
}
