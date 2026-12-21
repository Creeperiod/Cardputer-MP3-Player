// Persistent settings in NVS (namespace "cpmp3", separate from Launcher's keys).
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    char dir[256];
    char file[256];
    uint32_t pos_ms;
    int volume;
    bool shuffle;
    int repeat;
    bool eq_on;
    int eq_preset;
    float eq_db[6];
    bool valid;            // a track was saved
} settings_t;

void settings_init(void);
void settings_load(settings_t *s);
void settings_save(const settings_t *s);
