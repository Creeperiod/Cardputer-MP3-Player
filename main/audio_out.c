#include "audio_out.h"
#include "es8311.h"
#include "board.h"
#include "freertos/FreeRTOS.h"
#include "driver/i2s_std.h"
#include "esp_log.h"

static const char *TAG = "audio_out";
static i2s_chan_handle_t s_tx;
static uint32_t s_rate = 44100;
static bool s_enabled;
static int s_volume = 60;

esp_err_t audio_out_init(void)
{
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.auto_clear = true;          // output silence on underrun / pause
    chan.dma_desc_num = 6;
    chan.dma_frame_num = 480;
    ESP_ERROR_CHECK(i2s_new_channel(&chan, &s_tx, NULL));

    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(s_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = BOARD_I2S_BCLK,
            .ws = BOARD_I2S_WS,
            .dout = BOARD_I2S_DOUT,
            .din = I2S_GPIO_UNUSED,
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &std));
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));
    s_enabled = true;   // BCLK must run for the codec to have a clock

    esp_err_t err = es8311_init();
    if (err != ESP_OK) ESP_LOGE(TAG, "codec init failed: %s", esp_err_to_name(err));
    es8311_set_volume(s_volume);
    return err;
}

esp_err_t audio_out_set_rate(uint32_t rate)
{
    if (rate == s_rate) return ESP_OK;
    if (s_enabled) i2s_channel_disable(s_tx);
    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(rate);
    esp_err_t err = i2s_channel_reconfig_std_clock(s_tx, &clk);
    if (err == ESP_OK) s_rate = rate;
    i2s_channel_enable(s_tx);
    s_enabled = true;
    ESP_LOGI(TAG, "sample rate %lu", (unsigned long)rate);
    return err;
}

esp_err_t audio_out_write(const int16_t *stereo, size_t frames)
{
    size_t written = 0;
    return i2s_channel_write(s_tx, stereo, frames * 2 * sizeof(int16_t), &written, portMAX_DELAY);
}

void audio_out_pause(bool paused)
{
    // Keep BCLK running (codec clock); auto_clear sends silence while we stop writing.
    es8311_mute(paused);
}

void audio_out_set_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    s_volume = percent;
    es8311_set_volume(percent);
}

int audio_out_get_volume(void) { return s_volume; }
