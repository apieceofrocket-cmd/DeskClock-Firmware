// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

#pragma once
// Message notifications (KakaoTalk, SMS, Messenger, Discord, Instagram, ...).
//   iPhone: the clock reads them itself through Apple Notification Center Service (ble.c, ANCS).
//   Android: the phone app reads them (notification access) and writes NOTIFY (ble.c).
// Only the newest one is kept. Which apps are shown is the user's choice (settings.h).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    bool valid;
    uint8_t app;            // settings.h APP_*
    char app_name[32];      // as the phone names it ("" = the clock's own name for app)
    char title[64];         // usually the sender
    char body[160];         // the message ("" when the user hides message texts)
    int64_t at_us;          // esp_timer time it arrived
    uint32_t seq;           // changes with every new notification
    bool dismissed;         // read / removed on the phone
} notif_t;

void notify_init(void);

// A new notification. Dropped if the user does not want this app (settings.h).
// uid: the phone's id for it (ANCS), so it can be dismissed later; 0 = none.
void notify_post(uint8_t app, const char *app_name, const char *title, const char *body, uint32_t uid);
// The phone removed notification uid (read there).
void notify_remove(uint32_t uid);

void notify_get(notif_t *out);

// Clock's own name and colour for an app
const char *notify_app_name(uint8_t app, bool korean);   // the name drawn when the phone gives none
uint16_t notify_app_color(uint8_t app);

// iPhone bundle id ("com.iwilab.KakaoTalk") / ANCS category -> APP_*
uint8_t notify_app_from_bundle(const char *bundle, uint8_t category);
