#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "lvgl.h"

esp_err_t display_init(void);
lv_display_t *display_get(void);
void display_backlight(bool on);
