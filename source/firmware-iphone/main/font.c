// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

// Reads the pre-rendered font pack (tools/make_font.py, format "DCF2") from the "font" partition.
// The pack is mapped into the address space, so reading it is a memcpy from (cached) flash; if the
// mapping fails it is read with esp_partition_read instead. A glyph is found through the font's
// code point ranges (no search). The Korean text fonts store each glyph as row ids into a shared
// row dictionary (most rows repeat between syllables): those are decoded into a small glyph
// cache. The digit fonts are stored raw and returned straight from the mapped flash.

#include <stdlib.h>
#include <string.h>
#include "esp_partition.h"
#include "esp_log.h"
#include "font.h"

static const char *TAG = "font";

typedef struct {
    uint16_t first, count;  // code points first .. first + count - 1
    uint32_t glyph;         // index of the glyph for `first`
} range_t;

typedef struct {
    uint16_t first_id, count;   // row ids of this width
    uint32_t off;               // where they start in the dictionary
} width_t;

typedef struct {
    uint8_t bpp, line_h, enc, max_w;
    uint32_t count;
    uint16_t nranges;
    range_t *ranges;
    width_t *widths;        // enc 1 only, max_w + 1 entries
    uint32_t index_off, data_off, dict_off;
} fontinfo_t;

typedef struct {
    uint32_t ref;
    uint8_t w, h;
    int8_t x, y;
    uint8_t adv;
} rec_t;

#define MAX_FONTS 8
#define MAX_GLYPH_ROWS 64       // tallest dictionary glyph (the text fonts: 36)
#define MAX_ROW_BYTES 32
#define CACHE_N 64
#define CACHE_BITS 164          // an 18 x 36 glyph at 2 bpp: the biggest text glyph

typedef struct {
    uint32_t key;
    rec_t r;
    uint8_t bits[CACHE_BITS];
} cent_t;

static const esp_partition_t *s_part;
static const uint8_t *s_map;    // the whole pack, mapped; NULL: read it piece by piece
static fontinfo_t s_fonts[MAX_FONTS];
static int s_nfonts;
static cent_t *s_cache;
static uint8_t s_scratch[2048];

static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }

static void rd(uint32_t off, void *dst, size_t n)
{
    if (s_map) memcpy(dst, s_map + off, n);
    else esp_partition_read(s_part, off, dst, n);
}

bool font_init(void)
{
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "font");
    if (!s_part) {
        ESP_LOGE(TAG, "no 'font' partition");
        return false;
    }
    uint8_t hdr[12];
    if (esp_partition_read(s_part, 0, hdr, sizeof hdr) != ESP_OK || memcmp(hdr, "DCF2", 4) != 0) {
        ESP_LOGE(TAG, "no DCF2 font pack in the font partition - flash font/font.bin");
        return false;
    }
    s_nfonts = rd16(hdr + 4);
    if (s_nfonts < FONT_COUNT) {
        ESP_LOGE(TAG, "old font pack (%d fonts, need %d) - flash font/font.bin", s_nfonts, FONT_COUNT);
        return false;
    }
    if (s_nfonts > MAX_FONTS) s_nfonts = MAX_FONTS;
    uint32_t total = rd32(hdr + 8);

    esp_partition_mmap_handle_t handle;
    const void *ptr;
    if (total <= s_part->size &&
        esp_partition_mmap(s_part, 0, total, ESP_PARTITION_MMAP_DATA, &ptr, &handle) == ESP_OK) {
        s_map = ptr;   // kept mapped for good
    }

    for (int i = 0; i < s_nfonts; i++) {
        uint8_t fh[40];
        rd(12 + 40 * i, fh, sizeof fh);
        fontinfo_t *f = &s_fonts[i];
        f->bpp = fh[2];
        f->line_h = fh[3];
        f->enc = fh[6];
        f->max_w = fh[7];
        f->count = rd32(fh + 8);
        f->nranges = rd16(fh + 12);
        f->index_off = rd32(fh + 20);
        f->data_off = rd32(fh + 24);
        f->dict_off = rd32(fh + 32);
        uint32_t ranges_off = rd32(fh + 16), widths_off = rd32(fh + 36);

        // the small tables are kept in RAM (a few hundred bytes per font)
        f->ranges = malloc(f->nranges * sizeof(range_t));
        if (!f->ranges) return false;
        for (int k = 0; k < f->nranges; k++) {
            uint8_t e[8];
            rd(ranges_off + 8 * k, e, sizeof e);
            f->ranges[k] = (range_t){rd16(e), rd16(e + 2), rd32(e + 4)};
        }
        if (f->enc == 1) {
            f->widths = malloc((f->max_w + 1) * sizeof(width_t));
            if (!f->widths) return false;
            for (int k = 0; k <= f->max_w; k++) {
                uint8_t e[8];
                rd(widths_off + 8 * k, e, sizeof e);
                f->widths[k] = (width_t){rd16(e), rd16(e + 2), rd32(e + 4)};
            }
        }
        ESP_LOGI(TAG, "font %d: %u glyphs, %ubpp, %s", i, (unsigned)f->count, f->bpp,
                 f->enc ? "row dictionary" : "raw");
    }
    ESP_LOGI(TAG, "font pack %u KB%s", (unsigned)(total / 1024), s_map ? ", mapped" : "");

    s_cache = malloc(CACHE_N * sizeof(cent_t));
    if (!s_cache) return false;
    for (int i = 0; i < CACHE_N; i++) s_cache[i].key = 0xFFFFFFFF;
    return true;
}

int font_line_h(int f) { return f < s_nfonts ? s_fonts[f].line_h : 16; }

static bool find_rec(const fontinfo_t *fi, uint32_t cp, rec_t *out)
{
    for (int k = 0; k < fi->nranges; k++) {
        const range_t *r = &fi->ranges[k];
        if (cp < r->first || cp >= (uint32_t)r->first + r->count) continue;
        uint8_t e[8];
        rd(fi->index_off + 8 * (r->glyph + cp - r->first), e, sizeof e);
        *out = (rec_t){.ref = e[0] | (e[1] << 8) | ((uint32_t)e[2] << 16),
                       .w = e[3], .h = e[4], .x = (int8_t)e[5], .y = (int8_t)e[6], .adv = e[7]};
        return true;
    }
    return false;
}

// Rebuilds a dictionary glyph as one packed bitmap (rows back to back, first pixel in the high
// bits), the same layout the raw fonts have.
static bool decode_rows(const fontinfo_t *fi, const rec_t *r, uint8_t *out, size_t n)
{
    int bpp = fi->bpp, bits = r->w * bpp, rb = (bits + 7) / 8;
    if (r->h > MAX_GLYPH_ROWS || rb > MAX_ROW_BYTES || r->w > fi->max_w) return false;
    const width_t *wt = &fi->widths[r->w];
    uint8_t ids[2 * MAX_GLYPH_ROWS], row[MAX_ROW_BYTES];
    rd(fi->data_off + 2 * r->ref, ids, 2 * r->h);
    memset(out, 0, n);
    uint32_t pos = 0;
    for (int y = 0; y < r->h; y++) {
        uint32_t id = rd16(ids + 2 * y);
        if (id < wt->first_id || id >= (uint32_t)wt->first_id + wt->count) return false;
        rd(fi->dict_off + wt->off + (id - wt->first_id) * rb, row, rb);
        for (int k = 0; k < bits; k++, pos++) {
            if (row[k >> 3] & (0x80 >> (k & 7))) out[pos >> 3] |= 0x80 >> (pos & 7);
        }
    }
    return true;
}

static void fill(glyph_t *g, const rec_t *r, uint8_t bpp, const uint8_t *bits)
{
    g->w = r->w;
    g->h = r->h;
    g->x = r->x;
    g->y = r->y;
    g->adv = r->adv;
    g->bpp = bpp;
    g->bits = bits;
}

bool font_glyph(int f, uint32_t cp, glyph_t *g)
{
    if (f >= s_nfonts || !s_cache) return false;
    const fontinfo_t *fi = &s_fonts[f];

    // raw glyphs in the mapped pack need no copy at all
    rec_t r;
    if (fi->enc == 0 && s_map) {
        if (!find_rec(fi, cp, &r)) return false;
        fill(g, &r, fi->bpp, s_map + fi->data_off + r.ref);
        return true;
    }

    uint32_t key = ((uint32_t)f << 24) | cp;
    cent_t *c = &s_cache[(cp * 7u + f) % CACHE_N];
    if (c->key == key) {
        fill(g, &c->r, fi->bpp, c->bits);
        return true;
    }
    if (!find_rec(fi, cp, &r)) return false;
    size_t n = ((size_t)r.w * r.h * fi->bpp + 7) / 8;
    if (n > sizeof s_scratch) return false;
    bool cached = n <= CACHE_BITS;
    uint8_t *dst = cached ? c->bits : s_scratch;
    if (cached) c->key = 0xFFFFFFFF;   // its bits are overwritten now: never hand them out for the old glyph
    if (fi->enc == 1) {
        if (n && !decode_rows(fi, &r, dst, n)) return false;
    } else if (n) {
        rd(fi->data_off + r.ref, dst, n);
    }
    if (cached) {
        c->r = r;
        c->key = key;
    }
    fill(g, &r, fi->bpp, dst);
    return true;
}
