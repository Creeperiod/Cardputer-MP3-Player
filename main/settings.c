#include "settings.h"
#include <string.h>
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include <math.h>

static const char *TAG = "settings";
static bool s_ok;
static settings_t s_last;   // to avoid rewriting unchanged keys (flash wear)

void settings_init(void)
{
    // Launcher owns the NVS partition; never erase it, just use our namespace.
    esp_err_t err = nvs_flash_init();
    s_ok = (err == ESP_OK);
    if (!s_ok) ESP_LOGW(TAG, "NVS unavailable (%s), settings won't persist", esp_err_to_name(err));
}

void settings_load(settings_t *s)
{
    memset(s, 0, sizeof(*s));
    s->volume = 60; s->repeat = 1; s->eq_on = true; s->eq_preset = 1;
    if (!s_ok) return;
    nvs_handle_t h;
    if (nvs_open("cpmp3", NVS_READONLY, &h) != ESP_OK) { s_last = *s; return; }
    size_t n = sizeof(s->dir);
    bool a = nvs_get_str(h, "dir", s->dir, &n) == ESP_OK;
    n = sizeof(s->file);
    bool b = nvs_get_str(h, "file", s->file, &n) == ESP_OK;
    s->valid = a && b;
    uint8_t u8; uint32_t u32;
    if (nvs_get_u32(h, "pos", &u32) == ESP_OK) s->pos_ms = u32;
    if (nvs_get_u8(h, "vol", &u8) == ESP_OK) s->volume = u8;
    if (nvs_get_u8(h, "shuf", &u8) == ESP_OK) s->shuffle = u8;
    if (nvs_get_u8(h, "rep", &u8) == ESP_OK) s->repeat = u8;
    if (nvs_get_u8(h, "eqon", &u8) == ESP_OK) s->eq_on = u8;
    if (nvs_get_u8(h, "eqpre", &u8) == ESP_OK) s->eq_preset = (int8_t)u8;
    int8_t db[6]; n = sizeof(db);
    if (nvs_get_blob(h, "eqdb", db, &n) == ESP_OK && n == 6)
        for (int i = 0; i < 6; i++) s->eq_db[i] = db[i] / 2.0f;
    else s->eq_preset = s->eq_preset < 0 ? 1 : s->eq_preset;
    nvs_close(h);
    s_last = *s;
}

void settings_save(const settings_t *s)
{
    if (!s_ok) return;
    nvs_handle_t h;
    if (nvs_open("cpmp3", NVS_READWRITE, &h) != ESP_OK) return;
    if (strcmp(s->dir, s_last.dir)) nvs_set_str(h, "dir", s->dir);
    if (strcmp(s->file, s_last.file)) nvs_set_str(h, "file", s->file);
    if (s->pos_ms != s_last.pos_ms) nvs_set_u32(h, "pos", s->pos_ms);
    if (s->volume != s_last.volume) nvs_set_u8(h, "vol", s->volume);
    if (s->shuffle != s_last.shuffle) nvs_set_u8(h, "shuf", s->shuffle);
    if (s->repeat != s_last.repeat) nvs_set_u8(h, "rep", s->repeat);
    if (s->eq_on != s_last.eq_on) nvs_set_u8(h, "eqon", s->eq_on);
    if (s->eq_preset != s_last.eq_preset) nvs_set_u8(h, "eqpre", (uint8_t)(int8_t)s->eq_preset);
    if (memcmp(s->eq_db, s_last.eq_db, sizeof(s->eq_db))) {
        int8_t db[6];
        for (int i = 0; i < 6; i++) db[i] = (int8_t)lroundf(s->eq_db[i] * 2);
        nvs_set_blob(h, "eqdb", db, 6);
    }
    esp_err_t err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) s_last = *s;
    else ESP_LOGW(TAG, "save failed: %s", esp_err_to_name(err));
}
