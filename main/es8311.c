// Minimal ES8311 DAC-only setup for the Cardputer ADV.
// Register sequence follows M5Unified's Cardputer ADV speaker callback:
// MCLK is taken from BCLK (I2S 16-bit stereo -> BCLK = 32*fs, x8 = 256*fs),
// so any sample rate works without reprogramming the codec.
#include "es8311.h"
#include "i2c_bus.h"
#include "board.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "es8311";
static i2c_master_dev_handle_t s_dev;
static int s_volume = 60;
static bool s_muted;

static esp_err_t wr(uint8_t reg, uint8_t val) { return i2c_reg_write(s_dev, reg, val); }

esp_err_t es8311_init(void)
{
    ESP_ERROR_CHECK(i2c_bus_add(BOARD_ES8311_ADDR, &s_dev));
    uint8_t id1 = 0, id2 = 0;
    esp_err_t err = i2c_reg_read(s_dev, 0xFD, &id1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "codec not responding at 0x%02x", BOARD_ES8311_ADDR);
        return err;
    }
    i2c_reg_read(s_dev, 0xFE, &id2);
    ESP_LOGI(TAG, "chip id %02x%02x", id1, id2);

    wr(0x00, 0x1F);               // reset
    vTaskDelay(pdMS_TO_TICKS(20));
    wr(0x00, 0x80);               // CSM power on, slave mode
    wr(0x01, 0xB5);               // MCLK from SCLK (BCLK), enable clocks
    wr(0x02, 0x18);               // pre-div 1, MULT_PRE x8
    wr(0x09, 0x0C);               // DAC serial port: I2S, 16-bit
    wr(0x0D, 0x01);               // power up analog
    wr(0x12, 0x00);               // power up DAC
    wr(0x13, 0x10);               // enable output to HP drive
    wr(0x37, 0x08);               // bypass DAC equalizer
    wr(0x31, 0x00);               // unmute
    return es8311_set_volume(s_volume);
}

esp_err_t es8311_set_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    s_volume = percent;
    // 0.5 dB steps, 0xBF = 0 dB. Map 1..100 to -50 dB..0 dB.
    uint8_t reg = 0;
    if (percent > 0 && !s_muted) reg = (uint8_t)(0xBF - (100 - percent));
    return wr(0x32, reg);
}

esp_err_t es8311_mute(bool mute)
{
    s_muted = mute;
    wr(0x31, mute ? 0x60 : 0x00);
    return es8311_set_volume(s_volume);
}
