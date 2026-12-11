// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

#include "lcd.h"
#include "board.h"

#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "lcd";

#define FILL_BUF_PIXELS (LCD_W * 8)
#define MAX_BLIT_PIXELS (LCD_W * 16)   // callers send up to 240x16 strips

static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_done;    // given when a color transfer finishes
static SemaphoreHandle_t s_mutex;   // one drawer at a time
static uint16_t *s_fillbuf;

// Panel tuning sent by the stock firmware after the ST7789 init (porch, gate, VCOM, power,
// gamma). Without it the panel runs on its reset defaults and colours look washed out.
static const struct { uint8_t cmd, len, data[14]; } PANEL_TUNE[] = {
    {0xB2, 5, {0x0C, 0x0C, 0x00, 0x33, 0x33}},   // porch control
    {0xB7, 1, {0x35}},                           // gate voltages
    {0xBB, 1, {0x1F}},                           // VCOM
    {0xC0, 1, {0x2C}},                           // LCM control
    {0xC2, 1, {0x01}},                           // VDV/VRH from registers
    {0xC3, 1, {0x12}},                           // VRH
    {0xC4, 1, {0x20}},                           // VDV
    {0xC6, 1, {0x0F}},                           // 60 Hz
    {0xD0, 2, {0xA4, 0xA1}},                     // power control
    {0xE0, 14, {0xD0, 0x08, 0x11, 0x08, 0x0C, 0x15, 0x39, 0x33, 0x50, 0x36, 0x13, 0x14, 0x29, 0x2D}},
    {0xE1, 14, {0xD0, 0x08, 0x10, 0x08, 0x06, 0x06, 0x39, 0x44, 0x51, 0x0B, 0x16, 0x14, 0x2F, 0x31}},
    {0xE4, 3, {0x1D, 0x00, 0x00}},               // gate control: 240 lines
};

static bool on_color_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *e, void *ctx)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_done, &woken);
    return woken == pdTRUE;
}

static void backlight_init(void)
{
    ledc_timer_config_t t = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    ledc_channel_config_t c = {
        .gpio_num = LCD_PIN_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,   // off until the screen is cleared
        .hpoint = 0,
        .flags.output_invert = LCD_BL_ACTIVE_LOW,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&c));
}

void lcd_set_brightness(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    uint32_t duty = (uint32_t)percent * 1023 / 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void lcd_init(void)
{
    s_done = xSemaphoreCreateBinary();
    s_mutex = xSemaphoreCreateMutex();
    s_fillbuf = heap_caps_malloc(FILL_BUF_PIXELS * sizeof(uint16_t), MALLOC_CAP_DMA);
    assert(s_done && s_mutex && s_fillbuf);

    backlight_init();

    spi_bus_config_t bus = {
        .sclk_io_num = LCD_PIN_SCLK,
        .mosi_io_num = LCD_PIN_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = MAX_BLIT_PIXELS * sizeof(uint16_t) + 16,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = LCD_PIN_CS,
        .dc_gpio_num = LCD_PIN_DC,
        .spi_mode = LCD_SPI_MODE,
        .pclk_hz = LCD_PCLK_HZ,
        .trans_queue_depth = 4,
        .on_color_trans_done = on_color_done,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io));

    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = LCD_PIN_RST,
        .rgb_ele_order = LCD_BGR ? LCD_RGB_ELEMENT_ORDER_BGR : LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &panel_cfg, &s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
    for (size_t i = 0; i < sizeof PANEL_TUNE / sizeof PANEL_TUNE[0]; i++) {
        ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, PANEL_TUNE[i].cmd, PANEL_TUNE[i].data, PANEL_TUNE[i].len));
    }
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel, LCD_INVERT_COLOR));
    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(s_panel, LCD_GAP_X, LCD_GAP_Y));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));

    lcd_lock();
    lcd_fill(0, 0, LCD_W, LCD_H, 0);
    lcd_unlock();
    lcd_set_brightness(LCD_DEFAULT_BRIGHTNESS);
    ESP_LOGI(TAG, "LCD ready");
}

void lcd_lock(void)   { xSemaphoreTake(s_mutex, portMAX_DELAY); }
void lcd_unlock(void) { xSemaphoreGive(s_mutex); }

void lcd_blit(int x, int y, int w, int h, const uint16_t *px)
{
    if (w <= 0 || h <= 0) return;
    if (esp_lcd_panel_draw_bitmap(s_panel, x, y, x + w, y + h, px) == ESP_OK) {
        xSemaphoreTake(s_done, portMAX_DELAY);   // buffer may be reused after this
    }
}

void lcd_fill(int x, int y, int w, int h, uint16_t color)
{
    if (w <= 0 || h <= 0) return;
    uint16_t be = (uint16_t)((color >> 8) | (color << 8));   // panel wants big-endian
    int rows = FILL_BUF_PIXELS / w;
    if (rows > h) rows = h;
    int n = rows * w;
    for (int i = 0; i < n; i++) s_fillbuf[i] = be;
    for (int yy = y; yy < y + h; yy += rows) {
        int r = (y + h - yy < rows) ? (y + h - yy) : rows;
        lcd_blit(x, yy, w, r, s_fillbuf);
    }
}
