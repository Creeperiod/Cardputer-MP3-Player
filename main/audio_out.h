// Audio output: the player writes interleaved 16-bit stereo PCM here.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// Output is the ES8311 codec: the speaker, or the 3.5 mm jack when plugged in
// (the jack switches the speaker amplifier off in hardware).
esp_err_t audio_out_init(void);

esp_err_t audio_out_set_rate(uint32_t sample_rate);
// Blocks until written. `frames` = stereo sample pairs.
esp_err_t audio_out_write(const int16_t *stereo, size_t frames);
void audio_out_pause(bool paused);
void audio_out_set_volume(int percent);
int audio_out_get_volume(void);
