// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

// ESP32-C3 SuperMini as a USB-to-UART adapter for the clock (ESP32-C2).
//
//   PC --USB-C--> C3 (USB Serial/JTAG)  <==>  UART1 on GPIO20 / GPIO21  <==>  clock header TX / RX
//
// Which of GPIO20/GPIO21 goes to the clock's TX does not matter: after restarting the clock the
// C3 watches both pins, finds the one carrying the clock's boot message, and makes that its RX.
//
// The C3's built-in USB port does not tell the firmware which baud rate the PC picked,
// so the UART side is fixed at BRIDGE_BAUD. Always run esptool with -b 115200.
// Do not let esptool toggle DTR/RTS (--before no_reset --after no_reset): on this port
// those lines reset the C3 itself, not the clock.
//
// Boot-mode control of the clock:
//   C3 GPIO6 -> clock "9"   held LOW = the clock starts in download mode
//   C3 GPIO7 -> clock "E"   pulsed LOW = the clock restarts
// At power-up the C3 restarts the clock into download mode.
// C3 BOOT button: short press = restart the clock into download mode,
//                 hold 1 s     = restart the clock normally (runs its firmware).
//
// Commands from the PC (sent alone, as one write; esptool never sends these):
//   @@bridge:status@@    -> one status line back
//   @@bridge:download@@  -> restart the clock into download mode (and detect TX/RX again)
//   @@bridge:run@@       -> restart the clock normally
//   @@bridge:baud=74880@@ -> change the UART baud rate (74880 shows the clock's ROM boot message)
//
// The blue LED (GPIO8, on when LOW) flickers while bytes pass in either direction.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "esp_timer.h"

#define BRIDGE_UART   UART_NUM_1
#define PIN_A         20
#define PIN_B         21
#define PIN_LED       8       // SuperMini blue LED, active LOW
#define PIN_BOOT_BTN  9       // SuperMini BOOT button, LOW when pressed
#define PIN_CLK_IO9   6       // -> clock "9" (strapping pin)
#define PIN_CLK_EN    7       // -> clock "E" (reset)
#define BRIDGE_BAUD   115200
#define CHUNK         256

#define CMD_STATUS    "@@bridge:status@@"
#define CMD_DOWNLOAD  "@@bridge:download@@"
#define CMD_RUN       "@@bridge:run@@"

static volatile TickType_t last_traffic;
static SemaphoreHandle_t lock;
static char status[160] = "starting";
static volatile int pending_cmd;   // 0 none, 1 download, 2 run, 3 status, 4 baud
static volatile uint32_t pending_baud;
static bool pins_known;            // TX/RX found once; later restarts forward the boot message

static void route_uart(int rx, int tx)
{
    ESP_ERROR_CHECK(uart_set_pin(BRIDGE_UART, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    gpio_pullup_en(rx);
}

// Restart the clock. In download mode also find out which pin carries its TX.
static void restart_clock(bool download)
{
    xSemaphoreTake(lock, portMAX_DELAY);

    if (pins_known) {
        // Keep the UART connected so the clock's boot message reaches the PC.
        gpio_set_level(PIN_CLK_IO9, download ? 0 : 1);
        vTaskDelay(pdMS_TO_TICKS(10));
        gpio_set_level(PIN_CLK_EN, 0);
        vTaskDelay(pdMS_TO_TICKS(100));
        gpio_set_level(PIN_CLK_EN, 1);
        vTaskDelay(pdMS_TO_TICKS(100));
        if (!download) gpio_set_level(PIN_CLK_IO9, 1);
        char *p = strstr(status, " mode,");
        if (p) {
            char rest[160];
            snprintf(rest, sizeof rest, "%s", p);
            snprintf(status, sizeof status, "[bridge] %s%.140s", download ? "download" : "run", rest);
        }
        xSemaphoreGive(lock);
        return;
    }

    // Both data pins become plain inputs while the clock restarts.
    gpio_config_t in = {
        .pin_bit_mask = (1ULL << PIN_A) | (1ULL << PIN_B),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&in);

    gpio_set_level(PIN_CLK_IO9, download ? 0 : 1);   // open-drain: 1 = released
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_CLK_EN, 0);
    vTaskDelay(pdMS_TO_TICKS(100));
    gpio_set_level(PIN_CLK_EN, 1);

    // The clock's ROM prints its boot message right after reset. Count LOW samples on each pin.
    uint32_t low_a = 0, low_b = 0;
    int64_t end = esp_timer_get_time() + 600 * 1000;
    while (esp_timer_get_time() < end) {
        if (!gpio_get_level(PIN_A)) low_a++;
        if (!gpio_get_level(PIN_B)) low_b++;
    }
    if (!download) gpio_set_level(PIN_CLK_IO9, 1);

    int rx, tx;
    const char *verdict;
    if (low_a > 20 && low_a > low_b * 4) {
        rx = PIN_A; tx = PIN_B; verdict = "clock TX is on GPIO20"; pins_known = true;
    } else if (low_b > 20 && low_b > low_a * 4) {
        rx = PIN_B; tx = PIN_A; verdict = "clock TX is on GPIO21"; pins_known = true;
    } else {
        rx = PIN_A; tx = PIN_B;
        verdict = (low_a == 0 && low_b == 0)
            ? "no signal from the clock (check E, 9, G, 3V3 and that the clock restarted)"
            : "unclear signal, using GPIO20 as RX";
    }
    route_uart(rx, tx);
    snprintf(status, sizeof status, "[bridge] %s mode, %s (low samples: GPIO20=%lu GPIO21=%lu)\r\n",
             download ? "download" : "run", verdict, (unsigned long)low_a, (unsigned long)low_b);

    uart_flush_input(BRIDGE_UART);
    xSemaphoreGive(lock);
}

static void usb_to_uart(void *arg)
{
    uint8_t buf[CHUNK];
    for (;;) {
        int n = usb_serial_jtag_read_bytes(buf, sizeof buf, portMAX_DELAY);
        if (n <= 0) continue;
        if (n == strlen(CMD_STATUS) && !memcmp(buf, CMD_STATUS, n))     { pending_cmd = 3; continue; }
        if (n == strlen(CMD_DOWNLOAD) && !memcmp(buf, CMD_DOWNLOAD, n)) { pending_cmd = 1; continue; }
        if (n == strlen(CMD_RUN) && !memcmp(buf, CMD_RUN, n))           { pending_cmd = 2; continue; }
        if (n > 16 && n < 32 && !memcmp(buf, "@@bridge:baud=", 14) && !memcmp(buf + n - 2, "@@", 2)) {
            pending_baud = strtoul((const char *)buf + 14, NULL, 10);
            pending_cmd = 4;
            continue;
        }
        xSemaphoreTake(lock, portMAX_DELAY);
        uart_write_bytes(BRIDGE_UART, buf, n);
        xSemaphoreGive(lock);
        last_traffic = xTaskGetTickCount();
    }
}

static void uart_to_usb(void *arg)
{
    uint8_t buf[CHUNK];
    for (;;) {
        // Return as soon as something arrived (1 ms tick), so esptool replies are not delayed.
        int n = uart_read_bytes(BRIDGE_UART, buf, sizeof buf, 1);
        if (n > 0) {
            // If no program has the COM port open, give up quickly instead of blocking.
            usb_serial_jtag_write_bytes(buf, n, pdMS_TO_TICKS(20));
            last_traffic = xTaskGetTickCount();
        }
    }
}

void app_main(void)
{
    lock = xSemaphoreCreateMutex();

    usb_serial_jtag_driver_config_t usb_cfg = {
        .rx_buffer_size = 4096,
        .tx_buffer_size = 4096,
    };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb_cfg));

    uart_config_t uart_cfg = {
        .baud_rate = BRIDGE_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(BRIDGE_UART, 8192, 4096, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(BRIDGE_UART, &uart_cfg));

    gpio_reset_pin(PIN_LED);
    gpio_set_direction(PIN_LED, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_LED, 1);

    // Both clock control lines are open-drain, so nothing is forced HIGH into the clock.
    gpio_config_t od = {
        .pin_bit_mask = (1ULL << PIN_CLK_IO9) | (1ULL << PIN_CLK_EN),
        .mode = GPIO_MODE_OUTPUT_OD,
    };
    gpio_config(&od);
    gpio_set_level(PIN_CLK_IO9, 0);
    gpio_set_level(PIN_CLK_EN, 1);

    gpio_config_t btn = {
        .pin_bit_mask = 1ULL << PIN_BOOT_BTN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn);

    restart_clock(true);

    xTaskCreate(usb_to_uart, "usb2uart", 3072, NULL, 10, NULL);
    xTaskCreate(uart_to_usb, "uart2usb", 3072, NULL, 10, NULL);

    TickType_t pressed_at = 0;
    for (;;) {
        bool busy = (xTaskGetTickCount() - last_traffic) < pdMS_TO_TICKS(30);
        gpio_set_level(PIN_LED, busy ? 0 : 1);

        bool down = gpio_get_level(PIN_BOOT_BTN) == 0;
        if (down && !pressed_at) {
            pressed_at = xTaskGetTickCount();
        } else if (!down && pressed_at) {
            bool long_press = (xTaskGetTickCount() - pressed_at) >= pdMS_TO_TICKS(1000);
            pressed_at = 0;
            restart_clock(!long_press);
        }

        int cmd = pending_cmd;
        if (cmd) {
            pending_cmd = 0;
            if (cmd == 1) restart_clock(true);
            if (cmd == 2) restart_clock(false);
            if (cmd == 4 && pending_baud >= 1200 && pending_baud <= 5000000) {
                uart_set_baudrate(BRIDGE_UART, pending_baud);
                uint32_t b = 0;
                uart_get_baudrate(BRIDGE_UART, &b);
                char msg[48];
                snprintf(msg, sizeof msg, "[bridge] baud %lu\r\n", (unsigned long)b);
                usb_serial_jtag_write_bytes(msg, strlen(msg), pdMS_TO_TICKS(100));
                vTaskDelay(pdMS_TO_TICKS(15));
                continue;
            }
            usb_serial_jtag_write_bytes(status, strlen(status), pdMS_TO_TICKS(100));
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}
