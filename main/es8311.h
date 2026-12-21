#pragma once
#include <stdbool.h>
#include "esp_err.h"

esp_err_t es8311_init(void);
// 0..100, 0 = muted
esp_err_t es8311_set_volume(int percent);
esp_err_t es8311_mute(bool mute);
