// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

// Bluetooth LE: up to MEDIA_SOURCES devices at once, each one a media source (media.h).
//
// iPhone (no app needed). The clock advertises as a peripheral that "solicits" Apple's ANCS/AMS
// services, which makes it show up in iPhone Settings > Bluetooth. After the user taps it and
// confirms pairing, the clock acts as a GATT *client* of two services the iPhone hosts:
//   - Apple Media Service (AMS): now-playing app, title, artist, album, duration, play state
//   - Current Time Service (CTS, 0x1805): the phone's local time, read on every connection
//     (and on the phone's change notifications); between connections the clock keeps time itself
//   - Apple Notification Center Service (ANCS): message notifications (notify.h). For each new
//     one the clock asks for its app, title and message (the user picks the apps in the app)
// Bonding keys are kept in NVS, so the phone reconnects by itself afterwards.
//
// PC / Android (Galaxy) with an app. Android has no AMS, so an app reads the phone's media
// session and writes it to the clock's own GATT service ("DeskClock link", see README):
//   HELLO  read [version, features] / write [version, kind (1 phone, 2 PC), name...]
//   TIME   write [u32 UTC seconds, i16 UTC offset in minutes]
//   STATE  write [state, flags, u16 rate x1000, u32 position ms, u32 duration ms,
//                 u16 bpm x10, u16 first beat ms]                   (little endian, 16 bytes)
//   TEXT   write [field (0 app, 1 title, 2 artist, 3 album, 4 genre), UTF-8...]
// App links need no pairing.
//
// The DeskClock phone app (iPhone and Galaxy) also sets the clock up through the same service:
//   CONFIG  read / write  widget layout, faces, clock options (settings.h, kept in flash)
//   WEATHER write         current weather the phone fetched (settings.h)
//   HINT    write         [u32 track seq][u16 bpm x10][genre]: genre / tempo the app looked up
//   BEAT    write         [u16 bpm x10]: a beat the app heard just now (microphone)
//   TRACK   read / notify the track on screen (media.h media_track_info), for the app's lookup
//   LYRICS  write         time-synced lyrics of that track (lyrics.h)            (link version 3+)
//   NOTIFY  write         [u8 app (settings.h APP_*)][u8 0][app name\0][title\0][message\0]:
//                         a notification an Android phone got (notify.h)      (link version 3+)
// On an iPhone the app shares the phone's link to the clock (the one AMS uses), so it says HELLO
// with kind 3 ("settings only") and never becomes a media source itself.
//
// Which is which: right after connecting, the clock looks at the peer's services. Apple ones
// -> pair and subscribe. None -> wait for an app's HELLO; if none comes, pair anyway (a phone may
// hide its services until paired) and look again. Still nothing: the link is kept, idle (an OS
// that is paired with the clock reconnects at once when dropped; its app may say HELLO later).

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

#include "esp_log.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "media.h"
#include "settings.h"
#include "notify.h"
#include "lyrics.h"
#include "ble.h"

void ble_store_config_init(void);

static const char *TAG = "ble";
#define DEVICE_NAME    "DeskClock"
#define LINK_VERSION   5      // 5: CONFIG version 4 (normal + music screens, free widget layout), LYRICS, NOTIFY
#define HELLO_WAIT_MS  6000     // how long a peer without Apple services has to say HELLO

// ---------------------------------------------------------------- UUIDs

static ble_uuid128_t U_ANCS, U_ANCS_NS, U_ANCS_CP, U_ANCS_DS, U_AMS, U_AMS_EU;
static ble_uuid128_t U_LINK, U_HELLO, U_TIME, U_STATE, U_TEXT, U_CONFIG, U_WEATHER, U_HINT, U_BEAT, U_TRACK,
    U_LYRICS, U_NOTIFY;
static const ble_uuid16_t U_CTS = BLE_UUID16_INIT(0x1805);
static const ble_uuid16_t U_CTS_TIME = BLE_UUID16_INIT(0x2A2B);
static const ble_uuid16_t U_CCCD = BLE_UUID16_INIT(0x2902);

// "89D3502B-0F36-..." (as written in docs) -> NimBLE's little-endian byte order
static void uuid_parse(const char *s, ble_uuid128_t *u)
{
    uint8_t be[16] = {0};
    int n = 0;
    for (const char *p = s; *p && n < 32; p++) {
        int v;
        if (*p >= '0' && *p <= '9') v = *p - '0';
        else if (*p >= 'a' && *p <= 'f') v = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'F') v = *p - 'A' + 10;
        else continue;
        be[n / 2] |= (n % 2) ? v : (v << 4);
        n++;
    }
    u->u.type = BLE_UUID_TYPE_128;
    for (int i = 0; i < 16; i++) u->value[i] = be[15 - i];
}

// ---------------------------------------------------------------- connections

enum {
    ST_IDLE, ST_MTU, ST_SVCS, ST_CHECK, ST_WAIT,
    ST_AMS_CHRS, ST_AMS_DSCS, ST_AMS_SUB, ST_AMS_PLAYER, ST_AMS_TRACK,
    ST_CTS_CHRS, ST_CTS_DSCS, ST_CTS_SUB, ST_CTS_READ,
    ST_ANCS_CHRS, ST_ANCS_DS_DSCS, ST_ANCS_DS_SUB, ST_ANCS_NS_DSCS, ST_ANCS_NS_SUB,
    ST_DONE,
};

typedef struct {
    bool used;
    uint16_t conn;
    int step;                   // GATT client setup: one procedure at a time
    bool enc;                   // link encrypted (paired)
    bool apple;                 // has AMS or CTS
    bool app;                   // said HELLO: a PC / Android app (a media source)
    bool companion;             // said HELLO kind 3: the settings app on an iPhone
    bool opened;                // media source opened
    bool looked_again;          // services discovered again after pairing
    struct {
        uint16_t ams_start, ams_end, eu_val, eu_end, eu_cccd;
        uint16_t cts_start, cts_end, ct_val, ct_end, ct_cccd;
        uint16_t anc_start, anc_end;
        struct { uint16_t val, end, cccd; } anc[3];   // ANCS: notification source, control point, data source
        int8_t anc_open;                              // the characteristic whose end is not known yet
    } h;
    // ANCS: one attribute request at a time; the newest waiting one is asked next
    bool anc_busy;
    uint32_t anc_uid, anc_next;      // asked / waiting (0 = none)
    uint8_t anc_cat;
    uint16_t anc_len;
    uint8_t anc_buf[420];            // the reply, put together from several notifications
} peer_t;

enum { ANC_NS, ANC_CP, ANC_DS };

static peer_t s_peer[MEDIA_SOURCES];
static struct ble_npl_callout s_hello_timer[MEDIA_SOURCES];   // one per peer slot
static struct ble_npl_callout s_track_timer;                  // notifies TRACK changes
static uint16_t s_track_handle;
static uint8_t s_own_addr_type;
static volatile bool s_time_synced;

bool ble_time_synced(void) { return s_time_synced; }

static peer_t *peer_by_conn(uint16_t c)
{
    for (int i = 0; i < MEDIA_SOURCES; i++) {
        if (s_peer[i].used && s_peer[i].conn == c) return &s_peer[i];
    }
    return NULL;
}

static int idx(const peer_t *p) { return (int)(p - s_peer); }

static void open_source(peer_t *p, uint8_t dev)
{
    if (p->opened) return;
    p->opened = true;
    media_open(idx(p), dev);
    ESP_LOGI(TAG, "conn %u is %s", p->conn, dev == DEV_IPHONE ? "an iPhone" : dev == DEV_PC ? "a PC" : "a phone app");
}

// The clock runs with TZ=UTC0 and stores local time as-is.
static void set_local_time(time_t local, int usec, const char *from)
{
    struct timeval tv = {.tv_sec = local, .tv_usec = usec};
    settimeofday(&tv, NULL);
    s_time_synced = true;
    struct tm tm;
    gmtime_r(&local, &tm);
    ESP_LOGI(TAG, "time set from %s: %04d-%02d-%02d %02d:%02d:%02d", from,
             tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

// ---------------------------------------------------------------- iPhone: AMS / CTS data

// AMS Entity Update notification: [EntityID, AttributeID, Flags, value...]
static void ams_update(peer_t *p, const uint8_t *d, uint16_t len)
{
    if (len < 3) return;
    uint8_t ent = d[0], attr = d[1];
    const uint8_t *v = d + 3;
    size_t n = len - 3;

    if (ent == 0 && attr == 0) {                       // Player: name of the app
        media_set_text(idx(p), MF_APP, v, n);
    } else if (ent == 0 && attr == 1) {                // Player: "state,rate,elapsed"
        char tmp[48];
        size_t k = n < sizeof tmp - 1 ? n : sizeof tmp - 1;
        memcpy(tmp, v, k);
        tmp[k] = 0;
        char *s = tmp;
        long st = strtol(s, &s, 10);
        if (*s == ',') s++;
        float rate = strtof(s, &s);
        if (*s == ',') s++;
        float el = strtof(s, &s);
        media_set_playback(idx(p), n > 0 && st == 1, rate, el, -1);
    } else if (ent == 2 && attr <= 2) {                // Track: artist, album, title
        static const int FIELD[3] = {MF_ARTIST, MF_ALBUM, MF_TITLE};
        media_set_text(idx(p), FIELD[attr], v, n);
    } else if (ent == 2 && attr == 3) {                // Track: duration in seconds
        char tmp[24];
        size_t k = n < sizeof tmp - 1 ? n : sizeof tmp - 1;
        memcpy(tmp, v, k);
        tmp[k] = 0;
        media_set_duration(idx(p), strtof(tmp, NULL));
    }
}

// CTS Current Time: year(u16) month day hours minutes seconds weekday fractions256 reason
static void cts_update(const uint8_t *d, uint16_t len)
{
    if (len < 7) return;
    struct tm tm = {0};
    tm.tm_year = (d[0] | (d[1] << 8)) - 1900;
    tm.tm_mon = d[2] - 1;
    tm.tm_mday = d[3];
    tm.tm_hour = d[4];
    tm.tm_min = d[5];
    tm.tm_sec = d[6];
    set_local_time(mktime(&tm), len >= 9 ? d[8] * 1000000 / 256 : 0, "iPhone");
}

// ---------------------------------------------------------------- GATT client setup chain
// One GATT procedure at a time per connection; each callback moves that connection on.

static void run_step(peer_t *p);
static void jump(peer_t *p, int step) { p->step = step; run_step(p); }
static void advance_conn(uint16_t c)
{
    peer_t *p = peer_by_conn(c);
    if (p) jump(p, p->step + 1);
}

static int on_mtu(uint16_t c, const struct ble_gatt_error *e, uint16_t mtu, void *arg)
{
    ESP_LOGI(TAG, "conn %u: MTU %u (status %d)", c, mtu, e->status);
    advance_conn(c);
    return 0;
}

static int on_svc(uint16_t c, const struct ble_gatt_error *e, const struct ble_gatt_svc *svc, void *arg)
{
    peer_t *p = peer_by_conn(c);
    if (!p) return 0;
    if (e->status == 0) {
        if (ble_uuid_cmp(&svc->uuid.u, &U_AMS.u) == 0) {
            p->h.ams_start = svc->start_handle;
            p->h.ams_end = svc->end_handle;
        } else if (ble_uuid_cmp(&svc->uuid.u, &U_CTS.u) == 0) {
            p->h.cts_start = svc->start_handle;
            p->h.cts_end = svc->end_handle;
        } else if (ble_uuid_cmp(&svc->uuid.u, &U_ANCS.u) == 0) {
            p->h.anc_start = svc->start_handle;
            p->h.anc_end = svc->end_handle;
        }
        return 0;
    }
    ESP_LOGI(TAG, "conn %u: AMS %s, CTS %s, ANCS %s", c, p->h.ams_start ? "yes" : "no",
             p->h.cts_start ? "yes" : "no", p->h.anc_start ? "yes" : "no");
    jump(p, p->step + 1);
    return 0;
}

// Collects a characteristic's value handle and where its descriptors end.
static void track_chr(const struct ble_gatt_chr *chr, const ble_uuid_t *want,
                      uint16_t *val, uint16_t *end, uint16_t svc_end)
{
    if (*val && *end == svc_end && chr->def_handle > *val) *end = chr->def_handle - 1;
    if (ble_uuid_cmp(&chr->uuid.u, want) == 0) {
        *val = chr->val_handle;
        *end = svc_end;
    }
}

static int on_chr(uint16_t c, const struct ble_gatt_error *e, const struct ble_gatt_chr *chr, void *arg)
{
    peer_t *p = peer_by_conn(c);
    if (!p) return 0;
    if (e->status == 0) {
        if (p->step == ST_AMS_CHRS) {
            track_chr(chr, &U_AMS_EU.u, &p->h.eu_val, &p->h.eu_end, p->h.ams_end);
        } else if (p->step == ST_CTS_CHRS) {
            track_chr(chr, &U_CTS_TIME.u, &p->h.ct_val, &p->h.ct_end, p->h.cts_end);
        } else {   // ANCS: three characteristics
            static const ble_uuid128_t *const WANT[3] = {&U_ANCS_NS, &U_ANCS_CP, &U_ANCS_DS};
            if (p->h.anc_open >= 0) {
                p->h.anc[p->h.anc_open].end = chr->def_handle - 1;
                p->h.anc_open = -1;
            }
            for (int k = 0; k < 3; k++) {
                if (ble_uuid_cmp(&chr->uuid.u, &WANT[k]->u) == 0) {
                    p->h.anc[k].val = chr->val_handle;
                    p->h.anc[k].end = p->h.anc_end;
                    p->h.anc_open = (int8_t)k;
                }
            }
        }
        return 0;
    }
    jump(p, p->step + 1);
    return 0;
}

static int on_dsc(uint16_t c, const struct ble_gatt_error *e, uint16_t chr_val,
                  const struct ble_gatt_dsc *dsc, void *arg)
{
    peer_t *p = peer_by_conn(c);
    if (!p) return 0;
    if (e->status == 0) {
        uint16_t *cccd = p->step == ST_AMS_DSCS ? &p->h.eu_cccd
                       : p->step == ST_CTS_DSCS ? &p->h.ct_cccd
                       : p->step == ST_ANCS_DS_DSCS ? &p->h.anc[ANC_DS].cccd
                                                    : &p->h.anc[ANC_NS].cccd;
        if (!*cccd && ble_uuid_cmp(&dsc->uuid.u, &U_CCCD.u) == 0) *cccd = dsc->handle;
        return 0;
    }
    jump(p, p->step + 1);
    return 0;
}

static int on_write(uint16_t c, const struct ble_gatt_error *e, struct ble_gatt_attr *attr, void *arg)
{
    peer_t *p = peer_by_conn(c);
    if (!p) return 0;
    if (e->status) ESP_LOGW(TAG, "conn %u: write in step %d failed: %d", c, p->step, e->status);
    jump(p, p->step + 1);
    return 0;
}

static int on_cts_read(uint16_t c, const struct ble_gatt_error *e, struct ble_gatt_attr *attr, void *arg)
{
    if (e->status == 0 && attr) {
        uint8_t buf[16];
        uint16_t len = 0;
        ble_hs_mbuf_to_flat(attr->om, buf, sizeof buf, &len);
        cts_update(buf, len);
    }
    advance_conn(c);
    return 0;
}

static void run_step(peer_t *p)
{
    static const uint8_t NOTIFY_ON[2] = {1, 0};
    static const uint8_t AMS_PLAYER[] = {0, 0, 1};        // Player: name, playback info
    static const uint8_t AMS_TRACK[] = {2, 0, 1, 2, 3};   // Track: artist, album, title, duration
    uint16_t c = p->conn;
    int rc = 0;

    switch (p->step) {
    case ST_MTU:
        rc = ble_gattc_exchange_mtu(c, on_mtu, NULL);
        break;
    case ST_SVCS:
        memset(&p->h, 0, sizeof p->h);
        rc = ble_gattc_disc_all_svcs(c, on_svc, NULL);
        break;
    case ST_CHECK:
        p->apple = p->h.ams_start || p->h.cts_start;
        if (p->app || (p->companion && !p->apple)) { jump(p, ST_DONE); return; }
        if (p->apple) {
            if (p->enc) { open_source(p, DEV_IPHONE); jump(p, ST_AMS_CHRS); return; }
            ble_gap_security_initiate(c);   // known phone: encrypts; new phone: pairing popup
        } else if (!p->enc) {
            ble_npl_callout_reset(&s_hello_timer[idx(p)], ble_npl_time_ms_to_ticks32(HELLO_WAIT_MS));
        } else if (!p->looked_again) {
            p->looked_again = true;          // paired, but still nothing: look once more
            jump(p, ST_SVCS);
            return;
        } else {
            // Paired, but no Apple services and no app (yet): leave the link connected and quiet.
            // Disconnecting does not help: a computer or phone paired with the clock (Windows,
            // Android) connects straight back, every second or two, for ever. Its app may still
            // say HELLO on this same link later and then becomes a media source as usual.
            ESP_LOGI(TAG, "conn %u: paired device without the app, keeping the link idle", c);
        }
        p->step = ST_WAIT;                   // for the encryption, or an app's HELLO
        return;
    case ST_WAIT:
        return;
    case ST_AMS_CHRS:
        if (!p->h.ams_start) { jump(p, ST_CTS_CHRS); return; }
        rc = ble_gattc_disc_all_chrs(c, p->h.ams_start, p->h.ams_end, on_chr, NULL);
        break;
    case ST_AMS_DSCS:
        if (!p->h.eu_val) { jump(p, ST_CTS_CHRS); return; }
        if (p->h.eu_end <= p->h.eu_val) { jump(p, ST_AMS_SUB); return; }
        rc = ble_gattc_disc_all_dscs(c, p->h.eu_val, p->h.eu_end, on_dsc, NULL);
        break;
    case ST_AMS_SUB:
        rc = ble_gattc_write_flat(c, p->h.eu_cccd ? p->h.eu_cccd : p->h.eu_val + 1, NOTIFY_ON, 2, on_write, NULL);
        break;
    case ST_AMS_PLAYER:
        rc = ble_gattc_write_flat(c, p->h.eu_val, AMS_PLAYER, sizeof AMS_PLAYER, on_write, NULL);
        break;
    case ST_AMS_TRACK:
        rc = ble_gattc_write_flat(c, p->h.eu_val, AMS_TRACK, sizeof AMS_TRACK, on_write, NULL);
        break;
    case ST_CTS_CHRS:
        if (!p->h.cts_start) { jump(p, ST_ANCS_CHRS); return; }
        rc = ble_gattc_disc_all_chrs(c, p->h.cts_start, p->h.cts_end, on_chr, NULL);
        break;
    case ST_CTS_DSCS:
        if (!p->h.ct_val) { jump(p, ST_ANCS_CHRS); return; }
        if (p->h.ct_end <= p->h.ct_val) { jump(p, ST_CTS_SUB); return; }
        rc = ble_gattc_disc_all_dscs(c, p->h.ct_val, p->h.ct_end, on_dsc, NULL);
        break;
    case ST_CTS_SUB:
        rc = ble_gattc_write_flat(c, p->h.ct_cccd ? p->h.ct_cccd : p->h.ct_val + 1, NOTIFY_ON, 2, on_write, NULL);
        break;
    case ST_CTS_READ:
        rc = ble_gattc_read(c, p->h.ct_val, on_cts_read, NULL);
        break;
    case ST_ANCS_CHRS:
        if (!p->h.anc_start) { jump(p, ST_DONE); return; }
        p->h.anc_open = -1;
        rc = ble_gattc_disc_all_chrs(c, p->h.anc_start, p->h.anc_end, on_chr, NULL);
        break;
    case ST_ANCS_DS_DSCS:   // Apple: subscribe to the data source first, then the notification source
        if (!p->h.anc[ANC_NS].val || !p->h.anc[ANC_CP].val || !p->h.anc[ANC_DS].val) { jump(p, ST_DONE); return; }
        if (p->h.anc[ANC_DS].end <= p->h.anc[ANC_DS].val) { jump(p, ST_ANCS_DS_SUB); return; }
        rc = ble_gattc_disc_all_dscs(c, p->h.anc[ANC_DS].val, p->h.anc[ANC_DS].end, on_dsc, NULL);
        break;
    case ST_ANCS_DS_SUB: {
        uint16_t h = p->h.anc[ANC_DS].cccd ? p->h.anc[ANC_DS].cccd : p->h.anc[ANC_DS].val + 1;
        rc = ble_gattc_write_flat(c, h, NOTIFY_ON, 2, on_write, NULL);
        break;
    }
    case ST_ANCS_NS_DSCS:
        if (p->h.anc[ANC_NS].end <= p->h.anc[ANC_NS].val) { jump(p, ST_ANCS_NS_SUB); return; }
        rc = ble_gattc_disc_all_dscs(c, p->h.anc[ANC_NS].val, p->h.anc[ANC_NS].end, on_dsc, NULL);
        break;
    case ST_ANCS_NS_SUB: {
        uint16_t h = p->h.anc[ANC_NS].cccd ? p->h.anc[ANC_NS].cccd : p->h.anc[ANC_NS].val + 1;
        rc = ble_gattc_write_flat(c, h, NOTIFY_ON, 2, on_write, NULL);
        break;
    }
    case ST_DONE:
        ESP_LOGI(TAG, "conn %u: setup complete", c);
        return;
    default:
        return;
    }
    if (rc) {
        ESP_LOGW(TAG, "conn %u: step %d could not start (%d), skipping", c, p->step, rc);
        jump(p, p->step + 1);
    }
}

// ---------------------------------------------------------------- iPhone: ANCS

static void ancs_ask(peer_t *p);

static int on_cp_write(uint16_t c, const struct ble_gatt_error *e, struct ble_gatt_attr *attr, void *arg)
{
    peer_t *p = peer_by_conn(c);
    if (p && e->status) {   // e.g. the notification is already gone: ask for the next one
        ESP_LOGW(TAG, "conn %u: ANCS request failed: %d", c, e->status);
        p->anc_busy = false;
        ancs_ask(p);
    }
    return 0;
}

// Asks the phone for the app, title and message of the waiting notification.
static void ancs_ask(peer_t *p)
{
    if (p->anc_busy || !p->anc_next || p->step != ST_DONE) return;
    uint32_t uid = p->anc_next;
    p->anc_next = 0;
    const uint8_t cmd[] = {
        0,                                                              // Get Notification Attributes
        (uint8_t)uid, (uint8_t)(uid >> 8), (uint8_t)(uid >> 16), (uint8_t)(uid >> 24),
        0,                                                              // App Identifier
        1, 63, 0,                                                       // Title, up to 63 bytes
        3, 158, 0,                                                      // Message, up to 158 bytes
    };
    p->anc_uid = uid;
    p->anc_len = 0;
    p->anc_busy = ble_gattc_write_flat(p->conn, p->h.anc[ANC_CP].val, cmd, sizeof cmd, on_cp_write, NULL) == 0;
}

// Notification Source: [event, flags, category, count, u32 uid]
static void ancs_source(peer_t *p, const uint8_t *d, uint16_t len)
{
    if (len < 8) return;
    uint8_t event = d[0], flags = d[1];
    uint32_t uid = d[4] | d[5] << 8 | d[6] << 16 | (uint32_t)d[7] << 24;
    if (event == 2) {                 // removed (read on the phone)
        notify_remove(uid);
        if (p->anc_next == uid) p->anc_next = 0;
        return;
    }
    if (event != 0 || (flags & 4)) return;   // only new ones, not those already there on connecting
    p->anc_next = uid;
    p->anc_cat = d[2];
    ancs_ask(p);
}

// Data Source: [0][u32 uid] then (attribute id, u16 length, value) x 3, maybe in several pieces.
static void ancs_data(peer_t *p, const uint8_t *d, uint16_t len)
{
    if (!p->anc_busy) return;
    if (p->anc_len + len > sizeof p->anc_buf) {   // cannot happen with the lengths asked for
        p->anc_busy = false;
        ancs_ask(p);
        return;
    }
    memcpy(p->anc_buf + p->anc_len, d, len);
    p->anc_len += len;

    const uint8_t *b = p->anc_buf;
    if (p->anc_len < 5) return;
    char app[64] = "", title[64] = "", msg[160] = "";
    size_t pos = 5;
    for (int k = 0; k < 3; k++) {
        if (pos + 3 > p->anc_len) return;           // not all there yet
        uint8_t id = b[pos];
        uint16_t n = b[pos + 1] | b[pos + 2] << 8;
        if (pos + 3 + n > p->anc_len) return;
        char *dst = id == 0 ? app : id == 1 ? title : msg;
        size_t cap = id == 0 ? sizeof app : id == 1 ? sizeof title : sizeof msg;
        size_t m = n < cap - 1 ? n : cap - 1;
        while (m > 0 && m < n && (b[pos + 3 + m] & 0xC0) == 0x80) m--;
        memcpy(dst, b + pos + 3, m);
        dst[m] = 0;
        pos += 3 + n;
    }
    uint32_t uid = p->anc_uid;
    p->anc_busy = false;
    if (b[0] == 0 && (b[1] | b[2] << 8 | b[3] << 16 | (uint32_t)b[4] << 24) == uid) {
        notify_post(notify_app_from_bundle(app, p->anc_cat), "", title, msg, uid);
    }
    ancs_ask(p);
}

// No HELLO in time and no Apple services: pair anyway (a phone may hide them until paired).
static void hello_timeout(struct ble_npl_event *ev)
{
    peer_t *p = ble_npl_event_get_arg(ev);
    if (p->used && p->step == ST_WAIT && !p->app && !p->companion && !p->enc) ble_gap_security_initiate(p->conn);
}

// Tells subscribed apps when the track on screen changes (they look up its genre).
static void track_poll(struct ble_npl_event *ev)
{
    static uint32_t last;
    uint32_t v = media_track_version();
    if (v != last) {
        last = v;
        if (s_track_handle) ble_gatts_chr_updated(s_track_handle);
    }
    ble_npl_callout_reset(&s_track_timer, ble_npl_time_ms_to_ticks32(700));
}

// ---------------------------------------------------------------- the clock's own service (apps)

enum { CH_HELLO, CH_TIME, CH_STATE, CH_TEXT, CH_CONFIG, CH_WEATHER, CH_HINT, CH_BEAT, CH_TRACK, CH_LYRICS, CH_NOTIFY };

static uint16_t rd16(const uint8_t *b) { return (uint16_t)(b[0] | b[1] << 8); }
static uint32_t rd32(const uint8_t *b) { return (uint32_t)b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }

static void app_hello(peer_t *p, uint8_t kind)
{
    if (p->app) return;
    p->app = true;
    ble_npl_callout_stop(&s_hello_timer[idx(p)]);
    open_source(p, kind == 2 ? DEV_PC : DEV_PHONE);
    if (p->step == ST_WAIT) p->step = ST_DONE;
}

static int append(struct ble_gatt_access_ctxt *ctxt, const void *d, size_t n)
{
    return os_mbuf_append(ctxt->om, d, n) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}

static int link_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    int ch = (int)(intptr_t)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        uint8_t b[SETTINGS_BLOB_MAX > 200 ? SETTINGS_BLOB_MAX : 200];
        switch (ch) {
        case CH_HELLO: {
            // features: bit0 settings + weather, bit1 notifications, bit2 lyrics, bit4 free layout
            static const uint8_t INFO[2] = {LINK_VERSION, 0x17};
            return append(ctxt, INFO, sizeof INFO);
        }
        case CH_CONFIG: {
            return append(ctxt, b, settings_to_blob(b));
        }
        case CH_TRACK:
            return append(ctxt, b, media_track_info(b, sizeof b));
        }
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;

    peer_t *p = peer_by_conn(conn);
    if (!p) return BLE_ATT_ERR_UNLIKELY;
    uint8_t b[256];
    uint16_t len = 0;
    ble_hs_mbuf_to_flat(ctxt->om, b, sizeof b, &len);   // longer values are cut (texts only)

    switch (ch) {   // settings: from any app, never makes the peer a media source
    case CH_HELLO:
        if (len < 2) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        if (b[1] == 3 || p->apple) {
            p->companion = true;
            ESP_LOGI(TAG, "conn %u: settings app", p->conn);
            if (!p->apple && p->step == ST_WAIT) {   // not an iPhone: nothing more to set up
                ble_npl_callout_stop(&s_hello_timer[idx(p)]);
                p->step = ST_DONE;
            }
        } else {
            app_hello(p, b[1]);
        }
        return 0;
    case CH_CONFIG:
        return settings_set_blob(b, len) ? 0 : BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    case CH_WEATHER:
        return weather_set_blob(b, len) ? 0 : BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    case CH_HINT:   // [u32 track seq][u16 bpm x10][genre UTF-8...]
        if (len < 6 || len >= sizeof b) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        b[len] = 0;
        media_hint(rd32(b), (const char *)b + 6, rd16(b + 4) / 10.0f);
        return 0;
    case CH_BEAT:
        if (len < 2) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        media_beat(rd16(b) / 10.0f);
        return 0;
    case CH_TIME:
        if (len < 6) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        set_local_time((time_t)rd32(b) + (int16_t)rd16(b + 4) * 60, 0, "app");
        return 0;
    case CH_LYRICS:
        return lyrics_write(b, len) ? 0 : BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    case CH_NOTIFY: {   // [app][0][app name\0][title\0][message\0]
        if (len < 3 || len >= sizeof b) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        b[len] = 0;
        const char *name = (const char *)b + 2;
        const char *title = name + strlen(name) + 1;
        const char *msg = title < (const char *)b + len ? title + strlen(title) + 1 : "";
        if (title >= (const char *)b + len) title = "";
        if (msg >= (const char *)b + len) msg = "";
        notify_post(b[0], name, title, msg, 0);
        return 0;
    }
    }

    // Now playing: only from a PC / Android app (an iPhone's comes through AMS)
    if (p->companion || p->apple) return 0;
    app_hello(p, 1);   // writing without HELLO first: treat it as a phone app
    switch (ch) {
    case CH_STATE:
        if (len < 16) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        media_set_playback(idx(p), b[0] == 1, rd16(b + 2) / 1000.0f, rd32(b + 4) / 1000.0f, rd32(b + 8) / 1000.0f);
        media_set_extras(idx(p), (b[1] & 1) != 0, rd16(b + 12) / 10.0f, rd16(b + 14) / 1000.0f);
        return 0;
    case CH_TEXT:
        if (len < 1) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        media_set_text(idx(p), b[0], b + 1, len - 1);
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

#define WR (BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP)
static const struct ble_gatt_svc_def LINK_SVC[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &U_LINK.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {.uuid = &U_HELLO.u, .access_cb = link_access, .arg = (void *)CH_HELLO, .flags = WR | BLE_GATT_CHR_F_READ},
            {.uuid = &U_TIME.u, .access_cb = link_access, .arg = (void *)CH_TIME, .flags = WR},
            {.uuid = &U_STATE.u, .access_cb = link_access, .arg = (void *)CH_STATE, .flags = WR},
            {.uuid = &U_TEXT.u, .access_cb = link_access, .arg = (void *)CH_TEXT, .flags = WR},
            {.uuid = &U_CONFIG.u, .access_cb = link_access, .arg = (void *)CH_CONFIG, .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_READ},
            {.uuid = &U_WEATHER.u, .access_cb = link_access, .arg = (void *)CH_WEATHER, .flags = WR},
            {.uuid = &U_HINT.u, .access_cb = link_access, .arg = (void *)CH_HINT, .flags = WR},
            {.uuid = &U_BEAT.u, .access_cb = link_access, .arg = (void *)CH_BEAT, .flags = WR},
            {.uuid = &U_TRACK.u, .access_cb = link_access, .arg = (void *)CH_TRACK,
             .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_track_handle},
            {.uuid = &U_LYRICS.u, .access_cb = link_access, .arg = (void *)CH_LYRICS, .flags = WR},
            {.uuid = &U_NOTIFY.u, .access_cb = link_access, .arg = (void *)CH_NOTIFY, .flags = WR},
            {0},
        },
    },
    {0},
};

// ---------------------------------------------------------------- GAP / advertising

static int gap_event(struct ble_gap_event *ev, void *arg);

static void start_adv(void)
{
    if (ble_gap_adv_active()) return;
    int used = 0;
    for (int i = 0; i < MEDIA_SOURCES; i++) used += s_peer[i].used;
    if (used >= MEDIA_SOURCES) return;   // all slots taken: advertise again on a disconnect

    // Advertising data: flags + "solicits ANCS"; scan response: name + "solicits AMS".
    // Soliciting Apple's services makes iOS list the clock in Settings > Bluetooth.
    // Apps find the clock by its name.
    uint8_t adv[31], rsp[31];
    int n = 0, m = 0;
    adv[n++] = 2;  adv[n++] = 0x01; adv[n++] = 0x06;
    adv[n++] = 17; adv[n++] = 0x15; memcpy(adv + n, U_ANCS.value, 16); n += 16;

    size_t nl = strlen(DEVICE_NAME);
    rsp[m++] = nl + 1; rsp[m++] = 0x09; memcpy(rsp + m, DEVICE_NAME, nl); m += nl;
    rsp[m++] = 17;     rsp[m++] = 0x15; memcpy(rsp + m, U_AMS.value, 16); m += 16;

    ble_gap_adv_set_data(adv, n);
    ble_gap_adv_rsp_set_data(rsp, m);

    struct ble_gap_adv_params prm = {0};
    prm.conn_mode = BLE_GAP_CONN_MODE_UND;
    prm.disc_mode = BLE_GAP_DISC_MODE_GEN;
    prm.itvl_min = 160;   // 100 ms (units of 0.625 ms)
    prm.itvl_max = 320;   // 200 ms
    int rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &prm, gap_event, NULL);
    if (rc) ESP_LOGW(TAG, "advertising failed: %d", rc);
    else ESP_LOGI(TAG, "advertising as %s", DEVICE_NAME);
}

static int gap_event(struct ble_gap_event *ev, void *arg)
{
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status == 0) {
            peer_t *p = NULL;
            for (int i = 0; i < MEDIA_SOURCES && !p; i++) if (!s_peer[i].used) p = &s_peer[i];
            if (!p) {   // cannot happen with MAX_CONNECTIONS == MEDIA_SOURCES
                ble_gap_terminate(ev->connect.conn_handle, BLE_ERR_CONN_LIMIT);
                return 0;
            }
            memset(p, 0, sizeof *p);
            p->used = true;
            p->conn = ev->connect.conn_handle;
            ESP_LOGI(TAG, "conn %u: connected", p->conn);
            jump(p, ST_MTU);
        }
        start_adv();
        return 0;

    case BLE_GAP_EVENT_DISCONNECT: {
        peer_t *p = peer_by_conn(ev->disconnect.conn.conn_handle);
        ESP_LOGI(TAG, "conn %u: disconnected (reason %d)", ev->disconnect.conn.conn_handle, ev->disconnect.reason);
        if (p) {
            ble_npl_callout_stop(&s_hello_timer[idx(p)]);
            if (p->opened) media_close(idx(p));
            p->used = false;
        }
        start_adv();
        return 0;
    }

    case BLE_GAP_EVENT_ENC_CHANGE: {
        peer_t *p = peer_by_conn(ev->enc_change.conn_handle);
        if (!p) return 0;
        if (ev->enc_change.status != 0) {
            ESP_LOGW(TAG, "conn %u: pairing failed: %d", p->conn, ev->enc_change.status);
            if (!p->app) ble_gap_terminate(p->conn, BLE_ERR_REM_USER_CONN_TERM);
            return 0;
        }
        p->enc = true;
        if (p->step == ST_WAIT) jump(p, ST_CHECK);   // otherwise the chain sees p->enc when it gets there
        return 0;
    }

    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        // The phone forgot us (e.g. "Forget This Device") and pairs again: drop the old keys.
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &desc) == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }

    case BLE_GAP_EVENT_NOTIFY_RX: {
        peer_t *p = peer_by_conn(ev->notify_rx.conn_handle);
        if (!p) return 0;
        uint8_t buf[256];
        uint16_t len = 0;
        ble_hs_mbuf_to_flat(ev->notify_rx.om, buf, sizeof buf, &len);
        uint16_t ah = ev->notify_rx.attr_handle;
        if (ah == p->h.eu_val) ams_update(p, buf, len);
        else if (ah == p->h.ct_val) cts_update(buf, len);
        else if (ah && ah == p->h.anc[ANC_NS].val) ancs_source(p, buf, len);
        else if (ah && ah == p->h.anc[ANC_DS].val) ancs_data(p, buf, len);
        return 0;
    }

    case BLE_GAP_EVENT_ADV_COMPLETE:
        start_adv();
        return 0;

    default:
        return 0;
    }
}

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    start_adv();
}

static void on_reset(int reason) { ESP_LOGW(TAG, "BLE host reset: %d", reason); }

static void host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void ble_start(void)
{
    setenv("TZ", "UTC0", 1);   // phones send local time; it is stored as-is
    tzset();

    uuid_parse("7905F431-B5CE-4E99-A40F-4B1E122D00D0", &U_ANCS);
    uuid_parse("9FBF120D-6301-42D9-8C58-25E699A21DBD", &U_ANCS_NS);
    uuid_parse("69D1D8F3-45E1-49A8-9821-9BBDFDAAD9D9", &U_ANCS_CP);
    uuid_parse("22EAC6E9-24D6-4BB5-BE44-B36ACE7C7BFB", &U_ANCS_DS);
    uuid_parse("89D3502B-0F36-433A-8EF4-C502AD55F8DC", &U_AMS);
    uuid_parse("2F7CABCE-808D-411F-9A0C-BB92BA96C102", &U_AMS_EU);
    uuid_parse("8F3A0001-5C2E-4D7B-9A61-0C10C0DE5C10", &U_LINK);
    uuid_parse("8F3A0002-5C2E-4D7B-9A61-0C10C0DE5C10", &U_HELLO);
    uuid_parse("8F3A0003-5C2E-4D7B-9A61-0C10C0DE5C10", &U_TIME);
    uuid_parse("8F3A0004-5C2E-4D7B-9A61-0C10C0DE5C10", &U_STATE);
    uuid_parse("8F3A0005-5C2E-4D7B-9A61-0C10C0DE5C10", &U_TEXT);
    uuid_parse("8F3A0006-5C2E-4D7B-9A61-0C10C0DE5C10", &U_CONFIG);
    uuid_parse("8F3A0007-5C2E-4D7B-9A61-0C10C0DE5C10", &U_WEATHER);
    uuid_parse("8F3A0008-5C2E-4D7B-9A61-0C10C0DE5C10", &U_HINT);
    uuid_parse("8F3A0009-5C2E-4D7B-9A61-0C10C0DE5C10", &U_BEAT);
    uuid_parse("8F3A000A-5C2E-4D7B-9A61-0C10C0DE5C10", &U_TRACK);
    uuid_parse("8F3A000B-5C2E-4D7B-9A61-0C10C0DE5C10", &U_LYRICS);
    uuid_parse("8F3A000C-5C2E-4D7B-9A61-0C10C0DE5C10", &U_NOTIFY);

    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;

    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;   // "Just Works" pairing: tap Pair on the phone
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

    for (int i = 0; i < MEDIA_SOURCES; i++) {
        ble_npl_callout_init(&s_hello_timer[i], nimble_port_get_dflt_eventq(), hello_timeout, &s_peer[i]);
    }
    ble_npl_callout_init(&s_track_timer, nimble_port_get_dflt_eventq(), track_poll, NULL);
    ble_npl_callout_reset(&s_track_timer, ble_npl_time_ms_to_ticks32(1000));

    ble_svc_gap_init();
    ble_svc_gatt_init();
    ESP_ERROR_CHECK(ble_gatts_count_cfg(LINK_SVC));
    ESP_ERROR_CHECK(ble_gatts_add_svcs(LINK_SVC));
    ble_svc_gap_device_name_set(DEVICE_NAME);
    ble_store_config_init();

    nimble_port_freertos_init(host_task);
}
