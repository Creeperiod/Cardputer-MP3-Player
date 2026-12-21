#include "eq.h"
#include <math.h>
#include <string.h>

const float EQ_FREQS[EQ_BANDS] = { 60, 150, 400, 1000, 2400, 15000 };

const eq_preset_t EQ_PRESETS[] = {
    { "Flat",   {  0,  0,    0, 0,  0, 0 } },
    { "Mine",   {  3,  4, -11.5f, 0, -2, 4 } },   // from the user's Spotify curve
    { "Bass",   {  6,  4,    1, 0,  0, 0 } },
    { "Treble", {  0,  0,    0, 1,  4, 6 } },
    { "Vocal",  { -2, -1,    2, 4,  3, 0 } },
};
const int EQ_PRESET_COUNT = sizeof(EQ_PRESETS) / sizeof(EQ_PRESETS[0]);

typedef struct { float b0, b1, b2, a1, a2; } coef_t;
typedef struct { float z1, z2; } st_t;

static volatile bool s_on = true;
static float s_db[EQ_BANDS];
static int s_preset;
static volatile uint32_t s_ver = 1;      // bumped on any change
static uint32_t s_applied_ver, s_rate;
static coef_t s_c[EQ_BANDS];
static bool s_active[EQ_BANDS];
static st_t s_st[EQ_BANDS][2];
static float s_pre = 1.0f;

void eq_set_enabled(bool on) { s_on = on; s_ver++; }
bool eq_enabled(void) { return s_on; }
float eq_get_band(int b) { return s_db[b]; }
int eq_preset(void) { return s_preset; }
void eq_set_preset_index(int idx) { s_preset = idx; }

void eq_set_band(int b, float db)
{
    if (b < 0 || b >= EQ_BANDS) return;
    if (db > EQ_MAX_DB) db = EQ_MAX_DB;
    if (db < -EQ_MAX_DB) db = -EQ_MAX_DB;
    s_db[b] = db;
    s_preset = -1;
    s_ver++;
}

void eq_load_preset(int idx)
{
    if (idx < 0 || idx >= EQ_PRESET_COUNT) return;
    memcpy(s_db, EQ_PRESETS[idx].db, sizeof(s_db));
    s_preset = idx;
    s_ver++;
}

void eq_reset_state(void) { memset(s_st, 0, sizeof(s_st)); }

// RBJ audio-EQ-cookbook filters: low shelf, 4 peaking, high shelf.
static void design(void)
{
    float maxdb = 0;
    for (int i = 0; i < EQ_BANDS; i++) {
        float g = s_db[i];
        if (g > maxdb) maxdb = g;
        s_active[i] = fabsf(g) > 0.05f;
        if (!s_active[i]) continue;
        float f = EQ_FREQS[i];
        if (f > 0.45f * s_rate) f = 0.45f * s_rate;
        float A = powf(10.f, g / 40.f), w = 2.f * (float)M_PI * f / s_rate;
        float cs = cosf(w), sn = sinf(w);
        float b0, b1, b2, a0, a1, a2;
        if (i == 0 || i == EQ_BANDS - 1) {
            float al = sn / 2.f * sqrtf(2.f), sa = 2.f * sqrtf(A) * al;
            if (i == 0) {        // low shelf
                b0 = A * ((A + 1) - (A - 1) * cs + sa);
                b1 = 2 * A * ((A - 1) - (A + 1) * cs);
                b2 = A * ((A + 1) - (A - 1) * cs - sa);
                a0 = (A + 1) + (A - 1) * cs + sa;
                a1 = -2 * ((A - 1) + (A + 1) * cs);
                a2 = (A + 1) + (A - 1) * cs - sa;
            } else {             // high shelf
                b0 = A * ((A + 1) + (A - 1) * cs + sa);
                b1 = -2 * A * ((A - 1) + (A + 1) * cs);
                b2 = A * ((A + 1) + (A - 1) * cs - sa);
                a0 = (A + 1) - (A - 1) * cs + sa;
                a1 = 2 * ((A - 1) - (A + 1) * cs);
                a2 = (A + 1) - (A - 1) * cs - sa;
            }
        } else {                 // peaking, Q = 1
            float al = sn / 2.f;
            b0 = 1 + al * A; b1 = -2 * cs; b2 = 1 - al * A;
            a0 = 1 + al / A; a1 = -2 * cs; a2 = 1 - al / A;
        }
        s_c[i] = (coef_t){ b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
    }
    s_pre = powf(10.f, -maxdb / 20.f);   // headroom so boosts don't clip
}

void eq_process(int16_t *x, size_t frames, uint32_t rate)
{
    if (!s_on) return;
    if (s_applied_ver != s_ver || s_rate != rate) {
        bool rate_changed = s_rate != rate;
        s_rate = rate;
        s_applied_ver = s_ver;
        design();
        if (rate_changed) eq_reset_state();
    }
    bool any = false;
    for (int i = 0; i < EQ_BANDS; i++) any |= s_active[i];
    if (!any) return;

    for (size_t n = 0; n < frames; n++) {
        for (int ch = 0; ch < 2; ch++) {
            float v = x[2 * n + ch] * s_pre;
            for (int i = 0; i < EQ_BANDS; i++) {
                if (!s_active[i]) continue;
                const coef_t *c = &s_c[i];
                st_t *s = &s_st[i][ch];
                float y = c->b0 * v + s->z1;
                s->z1 = c->b1 * v - c->a1 * y + s->z2;
                s->z2 = c->b2 * v - c->a2 * y;
                v = y;
            }
            if (v > 32767.f) v = 32767.f;
            if (v < -32768.f) v = -32768.f;
            x[2 * n + ch] = (int16_t)v;
        }
    }
}
