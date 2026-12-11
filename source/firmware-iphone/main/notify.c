// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

// The newest message notification (see notify.h).

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "lcd.h"
#include "settings.h"
#include "notify.h"

static SemaphoreHandle_t s_lock;
static notif_t s_n;
static uint32_t s_uid;
static uint32_t s_seq;

void notify_init(void) { s_lock = xSemaphoreCreateMutex(); }

static const struct { const char *name, *en; uint8_t r, g, b; } APPS[APP_COUNT] = {
    [APP_SMS] = {"메시지", "Messages", 60, 210, 100},
    [APP_KAKAO] = {"카카오톡", "KakaoTalk", 255, 226, 0},
    [APP_MESSENGER] = {"메신저", "Messenger", 40, 140, 255},
    [APP_INSTAGRAM] = {"인스타그램", "Instagram", 240, 70, 140},
    [APP_DISCORD] = {"디스코드", "Discord", 110, 125, 255},
    [APP_TELEGRAM] = {"텔레그램", "Telegram", 50, 175, 240},
    [APP_LINE] = {"라인", "LINE", 20, 205, 95},
    [APP_WHATSAPP] = {"왓츠앱", "WhatsApp", 40, 215, 105},
    [APP_FACEBOOK] = {"페이스북", "Facebook", 40, 125, 245},
    [APP_X] = {"X", "X", 230, 235, 240},
    [APP_SLACK] = {"슬랙", "Slack", 230, 60, 120},
    [APP_PHONE] = {"전화", "Phone", 60, 210, 100},
    [APP_MAIL] = {"메일", "Mail", 40, 145, 255},
    [APP_OTHER] = {"알림", "Alert", 0, 230, 200},
};

const char *notify_app_name(uint8_t app, bool korean)
{
    app = app < APP_COUNT ? app : APP_OTHER;
    return korean ? APPS[app].name : APPS[app].en;
}

uint16_t notify_app_color(uint8_t app)
{
    const typeof(APPS[0]) *a = &APPS[app < APP_COUNT ? app : APP_OTHER];
    return RGB565(a->r, a->g, a->b);
}

uint8_t notify_app_from_bundle(const char *bundle, uint8_t category)
{
    static const struct { const char *id; uint8_t app; } BUNDLES[] = {
        {"com.apple.MobileSMS", APP_SMS},
        {"com.iwilab.KakaoTalk", APP_KAKAO},
        {"com.facebook.Messenger", APP_MESSENGER},
        {"com.burbn.instagram", APP_INSTAGRAM},
        {"com.hammerandchisel.discord", APP_DISCORD},
        {"ph.telegra.Telegraph", APP_TELEGRAM},
        {"jp.naver.line", APP_LINE},
        {"net.whatsapp.WhatsApp", APP_WHATSAPP},
        {"com.facebook.Facebook", APP_FACEBOOK},
        {"com.atebits.Tweetie2", APP_X},
        {"com.tinyspeck.chatlyio", APP_SLACK},
        {"com.apple.mobilephone", APP_PHONE},
        {"com.apple.facetime", APP_PHONE},
        {"com.apple.mobilemail", APP_MAIL},
        {"com.google.Gmail", APP_MAIL},
        {"com.naver.mail", APP_MAIL},
    };
    for (size_t i = 0; i < sizeof BUNDLES / sizeof BUNDLES[0]; i++) {
        if (strcmp(bundle, BUNDLES[i].id) == 0) return BUNDLES[i].app;
    }
    if (category == 1 || category == 2) return APP_PHONE;   // incoming / missed call
    if (category == 6) return APP_MAIL;
    return APP_OTHER;
}

void notify_post(uint8_t app, const char *app_name, const char *title, const char *body, uint32_t uid)
{
    bool want_body = true;
    if (!settings_notify_wanted(app, &want_body)) return;
    if (!title[0] && !body[0]) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(&s_n, 0, sizeof s_n);
    s_n.valid = true;
    s_n.app = app < APP_COUNT ? app : APP_OTHER;
    strlcpy(s_n.app_name, app_name, sizeof s_n.app_name);
    strlcpy(s_n.title, title, sizeof s_n.title);
    if (want_body) strlcpy(s_n.body, body, sizeof s_n.body);
    s_n.at_us = esp_timer_get_time();
    s_n.seq = ++s_seq;
    s_uid = uid;
    xSemaphoreGive(s_lock);
    ESP_LOGI("notify", "%s notification", notify_app_name(app, false));
}

void notify_remove(uint32_t uid)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (uid && uid == s_uid && s_n.valid) s_n.dismissed = true;
    xSemaphoreGive(s_lock);
}

void notify_get(notif_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_n;
    xSemaphoreGive(s_lock);
}
