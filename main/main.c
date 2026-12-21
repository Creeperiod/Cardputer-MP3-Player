// Cardputer ADV MP3 player
#include "board.h"
#include "i2c_bus.h"
#include "audio_out.h"
#include "keyboard.h"
#include "display.h"
#include "player.h"
#include "art.h"
#include "ui.h"
#include "settings.h"
#include "battery.h"
#include "eq.h"
#include <stdio.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "main";

// Prints the current thumbnail as hex rows (for checking the art decoder on a PC).
static void dump_art(void)
{
    static uint16_t px[ART_SIZE * ART_SIZE];
    uint32_t gen;
    if (!player_copy_art(px, &gen)) {
        printf("ART NONE\n");
        return;
    }
    printf("ART BEGIN %d %d\n", ART_SIZE, ART_SIZE);
    for (int y = 0; y < ART_SIZE; y++) {
        for (int x = 0; x < ART_SIZE; x++) printf("%04x", px[y * ART_SIZE + x]);
        printf("\n");
    }
    printf("ART END\n");
    fflush(stdout);
}

// Serial remote control: characters typed in `idf.py monitor` act as key
// presses. '#' dumps the album art thumbnail, '?' prints free heap.
static void poll_serial(void)
{
    uint8_t buf[16];
    int n = usb_serial_jtag_read_bytes(buf, sizeof(buf), 0);
    for (int i = 0; i < n; i++) {
        uint8_t c = buf[i];
        if (c == '#') { dump_art(); continue; }
        if (c == '@') { ui_debug_rows(); continue; }
        if (c == '$') { ui_screenshot(); continue; }
        if (c == '!') {
            player_status_t st; player_get_status(&st);
            int mv = 0, pct = battery_read(&mv);
            printf("STATUS state=%d track=%d/%d pos=%lu dur=%lu title=\"%s\" vol=%d shuf=%d rep=%d batt=%d%% %dmV eq=%s preset=%d [",
                   st.state, st.index + 1, st.count, (unsigned long)st.pos_ms, (unsigned long)st.dur_ms, st.title,
                   audio_out_get_volume(), st.shuffle, st.repeat, pct, mv, eq_enabled() ? "on" : "off", eq_preset());
            for (int b = 0; b < EQ_BANDS; b++) printf(" %.1f", (double)eq_get_band(b));
            printf(" ]\n");
            continue;
        }
        if (c == '?') {
            printf("HEAP free=%u min=%u\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
            continue;
        }
        if (c == '^') c = KEY_G0;                 // G0 button over serial
        if (c == '\r' || c == '\n') c = KEY_ENTER;
        else if (c == 0x7F) c = KEY_BACKSPACE;
        bool fn = c >= 'A' && c <= 'Z';          // uppercase over serial = Fn + letter
        if (fn) c = c - 'A' + 'a';
        key_event_t ev = { .key = c, .base = c, .pressed = true, .fn = fn };
        ui_handle_key(&ev);
    }
}

void app_main(void)
{
    usb_serial_jtag_driver_config_t ucfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    if (usb_serial_jtag_driver_install(&ucfg) == ESP_OK) usb_serial_jtag_vfs_use_driver();

    ESP_ERROR_CHECK(i2c_bus_init());
    ESP_ERROR_CHECK(display_init());
    if (audio_out_init() != ESP_OK) ESP_LOGE(TAG, "audio init failed");
    if (keyboard_init() != ESP_OK) ESP_LOGE(TAG, "keyboard init failed");
    settings_init();
    battery_init();
    player_init();
    ui_init();
    ESP_LOGI(TAG, "ready, free heap %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT));

    TickType_t last = 0;
    for (;;) {
        key_event_t ev;
        while (keyboard_poll(&ev)) ui_handle_key(&ev);
        poll_serial();
        TickType_t now = xTaskGetTickCount();
        if (now - last >= pdMS_TO_TICKS(200)) {
            last = now;
            ui_tick();
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
