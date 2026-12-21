// 6-band software equalizer (biquads, float) applied to 16-bit stereo PCM.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EQ_BANDS 6
#define EQ_MAX_DB 12.0f

extern const float EQ_FREQS[EQ_BANDS];      // 60, 150, 400, 1k, 2.4k, 15k

typedef struct { const char *name; float db[EQ_BANDS]; } eq_preset_t;
extern const eq_preset_t EQ_PRESETS[];
extern const int EQ_PRESET_COUNT;

void eq_set_enabled(bool on);
bool eq_enabled(void);
void eq_set_band(int band, float db);
float eq_get_band(int band);
void eq_load_preset(int idx);
int eq_preset(void);                         // -1 = custom (edited)
void eq_set_preset_index(int idx);           // just records it (for restore)
// Called from the player task only.
void eq_process(int16_t *stereo, size_t frames, uint32_t sample_rate);
void eq_reset_state(void);
