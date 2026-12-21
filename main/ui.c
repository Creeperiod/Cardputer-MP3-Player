// LVGL UI: file browser, now-playing screen, help.
// The browser list is virtualised (fixed number of row labels) to keep RAM
// low; the Stamp-S3A has no PSRAM.
#include "ui.h"
#include "player.h"
#include "audio_out.h"
#include "sdcard.h"
#include "art.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "display.h"
#include "settings.h"
#include "battery.h"
#include "eq.h"
#include "meta.h"
#include "freertos/semphr.h"
#include <ctype.h>
#include "lvgl.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>

#define ROWS        4
#define ROW_H       26
#define MAX_ENTRIES 512
#define COL_BG      lv_color_hex(0x000000)
#define COL_FG      lv_color_hex(0xE8E8E8)
#define COL_DIM     lv_color_hex(0x8A9199)
#define COL_ACCENT  lv_color_hex(0x2FA8FF)
#define COL_SEL     lv_color_hex(0x1E4A6E)

typedef struct {
    char *name;
    char *title, *artist;       // from ID3 tags, NULL until loaded / if missing
    bool is_dir;
    uint8_t meta_st;            // 0 not loaded, 1 loaded
} entry_t;

static char s_cwd[256] = SD_MOUNT;
static entry_t s_ent[MAX_ENTRIES];
static int s_n, s_sel, s_top;
static bool s_sd_ok;

typedef enum { VIEW_BROWSER, VIEW_PLAYING } view_t;
static view_t s_view = VIEW_BROWSER;

// browser widgets
static lv_obj_t *scr_browser, *lbl_path, *lbl_bcount, *row_bg[ROWS], *lbl_bfoot;
static lv_obj_t *row_title[ROWS], *row_sub[ROWS];

// Background loader for browser tags. s_bmx guards s_ent/s_n
// against the loader task, s_dir_gen changes on every rescan.
static SemaphoreHandle_t s_bmx;
static TaskHandle_t s_btask;
static volatile uint32_t s_dir_gen;
static volatile bool s_browse_redraw;
// now-playing widgets
static lv_obj_t *art_box, *art_img, *art_ph;
static uint16_t s_art_px[ART_SIZE * ART_SIZE];
static uint32_t s_art_gen = UINT32_MAX;
static lv_image_dsc_t s_art_dsc = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC,
        .cf = LV_COLOR_FORMAT_RGB565,
        .w = ART_SIZE,
        .h = ART_SIZE,
        .stride = ART_SIZE * 2,
    },
    .data_size = sizeof(s_art_px),
    .data = (const uint8_t *)s_art_px,
};
static lv_obj_t *scr_play, *lbl_state, *lbl_title, *lbl_info, *bar_pos, *lbl_time, *lbl_pfoot, *lbl_idx;
// overlays
static lv_obj_t *ovl;            // help / exit confirm / EQ
static int ovl_kind;             // 0 none, 2 help, 4 exit confirm, 5 EQ

// EQ screen
static int eq_sel;
static lv_obj_t *eq_title, *eq_bar[EQ_BANDS], *eq_val[EQ_BANDS], *eq_freq[EQ_BANDS];

// screen power, battery, persistence
static bool s_screen_on = true;
static int64_t s_last_key_us, s_dirty_at_us, s_last_pos_save_us, s_last_batt_us;
static bool s_dirty;
static int s_batt = -1;
static int64_t now_us(void) { return esp_timer_get_time(); }
static void mark_dirty(void) { s_dirty = true; s_dirty_at_us = now_us(); }

// ---------- helpers ----------
static lv_obj_t *mk_label(lv_obj_t *parent, const lv_font_t *font, lv_color_t col)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, col, 0);
    lv_label_set_text(l, "");
    return l;
}

static lv_obj_t *mk_screen(void)
{
    lv_obj_t *s = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s, COL_BG, 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
    return s;
}

static bool is_mp3(const char *n)
{
    size_t l = strlen(n);
    return l > 4 && strcasecmp(n + l - 4, ".mp3") == 0;
}

static int cmp_ent(const void *a, const void *b)
{
    const entry_t *x = a, *y = b;
    if (x->is_dir != y->is_dir) return x->is_dir ? -1 : 1;
    return strcasecmp(x->name, y->name);
}

static void fmt_time(char *buf, size_t n, uint32_t ms)
{
    uint32_t s = ms / 1000;
    if (s >= 3600) snprintf(buf, n, "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    else snprintf(buf, n, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

static void footer_text(char *buf, size_t n)
{
    player_status_t st;
    player_get_status(&st);
    const char *rep = st.repeat == REPEAT_ONE ? "Rpt1" : st.repeat == REPEAT_ALL ? "RptAll" : "RptOff";
    const char *bat = s_batt < 0 ? "" : s_batt > 80 ? LV_SYMBOL_BATTERY_FULL : s_batt > 55 ? LV_SYMBOL_BATTERY_3 :
                      s_batt > 30 ? LV_SYMBOL_BATTERY_2 : s_batt > 10 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
    char bpct[16] = "";
    if (s_batt >= 0) snprintf(bpct, sizeof(bpct), "%d%%", s_batt);
    snprintf(buf, n, LV_SYMBOL_VOLUME_MAX " %d%%  %s  %s  %s  %s %s", audio_out_get_volume(),
             st.shuffle ? LV_SYMBOL_SHUFFLE : "-", rep, eq_enabled() ? "EQ" : "--", bat, bpct);
}

// ---------- browser ----------
static void free_entries(void)
{
    for (int i = 0; i < s_n; i++) {
        free(s_ent[i].name);
        free(s_ent[i].title);
        free(s_ent[i].artist);
    }
    memset(s_ent, 0, sizeof(entry_t) * s_n);
    s_n = 0;
}

static void scan_dir(void)
{
    xSemaphoreTake(s_bmx, portMAX_DELAY);
    s_dir_gen++;
    free_entries();
    s_sel = s_top = 0;
    DIR *d = opendir(s_cwd);
    if (!d) { xSemaphoreGive(s_bmx); return; }
    struct dirent *e;
    while ((e = readdir(d)) && s_n < MAX_ENTRIES) {
        if (e->d_name[0] == '.') continue;
        if (!strcasecmp(e->d_name, "System Volume Information")) continue;
        bool dir = e->d_type == DT_DIR;
        if (!dir && !is_mp3(e->d_name)) continue;
        s_ent[s_n].name = strdup(e->d_name);
        if (!s_ent[s_n].name) break;
        s_ent[s_n].is_dir = dir;
        s_n++;
    }
    closedir(d);
    xSemaphoreGive(s_bmx);
    qsort(s_ent, s_n, sizeof(entry_t), cmp_ent);
    ESP_LOGI("ui", "%s: %d entries", s_cwd, s_n);
    for (int i = 0; i < s_n; i++)
        ESP_LOGI("ui", "  [%d] %s%s", i, s_ent[i].name, s_ent[i].is_dir ? "/" : "");
}

// Reads ID3 title/artist for the rows on screen (selected first) and a few
// rows ahead, one file at a time, so scrolling never waits on the SD card.
static void browse_task(void *arg)
{
    static char path[512], title[160], artist[160];
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        for (;;) {
            int k = -1;
            xSemaphoreTake(s_bmx, portMAX_DELAY);
            uint32_t gen = s_dir_gen;
            int order[ROWS + 6], n = 0;
            order[n++] = s_sel;
            for (int i = 0; i < ROWS; i++) order[n++] = s_top + i;
            for (int i = 0; i < 4; i++) order[n++] = s_top + ROWS + i;
            order[n++] = s_top - 1;
            for (int i = 0; i < n && k < 0; i++) {
                int c = order[i];
                if (c < 0 || c >= s_n || s_ent[c].is_dir || s_ent[c].meta_st) continue;
                k = c;
                snprintf(path, sizeof(path), "%s/%s", s_cwd, s_ent[c].name);
            }
            xSemaphoreGive(s_bmx);
            if (k < 0) break;

            long id3 = 0;
            title[0] = artist[0] = 0;
            FILE *f = fopen(path, "rb");
            if (f) {
                meta_read(f, title, sizeof(title), artist, sizeof(artist), &id3);
                fclose(f);
            }
            // Tags list artists as "A/B"; show them like the file names: "A, B".
            static char tmp[160];
            size_t o = 0;
            for (const char *p = artist; *p && o + 3 < sizeof(tmp); p++) {
                if (*p == '/') { tmp[o++] = ','; tmp[o++] = ' '; while (p[1] == ' ') p++; }
                else tmp[o++] = *p;
            }
            tmp[o] = 0;
            strlcpy(artist, tmp, sizeof(artist));

            xSemaphoreTake(s_bmx, portMAX_DELAY);
            if (gen == s_dir_gen && k < s_n) {
                entry_t *e = &s_ent[k];
                e->title = title[0] ? strdup(title) : NULL;
                e->artist = artist[0] ? strdup(artist) : NULL;
                e->meta_st = 1;
            }
            xSemaphoreGive(s_bmx);
            s_browse_redraw = true;
        }
    }
}

static void draw_browser(void)
{
    const char *shown = s_cwd + strlen(SD_MOUNT);
    lv_label_set_text_fmt(lbl_path, LV_SYMBOL_SD_CARD " %s", *shown ? shown : "/");
    if (s_sd_ok && s_n > 0) lv_label_set_text_fmt(lbl_bcount, "%d / %d", s_sel + 1, s_n);
    else lv_label_set_text(lbl_bcount, "");

    if (!s_sd_ok || s_n == 0) {
        for (int i = 0; i < ROWS; i++) lv_obj_add_flag(row_bg[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(row_bg[0], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_opa(row_bg[0], LV_OPA_TRANSP, 0);
        lv_label_set_text(row_title[0], s_sd_ok ? "No folders or .mp3 files" : "No SD card found.");
        lv_label_set_text(row_sub[0], s_sd_ok ? "" : "Insert card, press Enter");
        return;
    }
    if (s_sel < s_top) s_top = s_sel;
    if (s_sel >= s_top + ROWS) s_top = s_sel - ROWS + 1;

    static char t[160], a[160];
    xSemaphoreTake(s_bmx, portMAX_DELAY);
    for (int i = 0; i < ROWS; i++) {
        int k = s_top + i;
        if (k >= s_n) { lv_obj_add_flag(row_bg[i], LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_remove_flag(row_bg[i], LV_OBJ_FLAG_HIDDEN);
        entry_t *e = &s_ent[k];
        if (e->is_dir) {
            lv_label_set_text_fmt(row_title[i], LV_SYMBOL_DIRECTORY " %s", e->name);
            lv_label_set_text(row_sub[i], "Folder");
        } else {
            // Tags win; the file name ("Artist, Collab - Title.mp3") fills any gap.
            meta_from_filename(e->name, t, sizeof(t), a, sizeof(a));
            lv_label_set_text(row_title[i], e->title ? e->title : t);
            lv_label_set_text(row_sub[i], e->artist ? e->artist : a);
        }
        bool sel = (k == s_sel);
        lv_obj_set_style_bg_opa(row_bg[i], sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_label_set_long_mode(row_title[i], sel ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_DOT);
        lv_label_set_long_mode(row_sub[i], sel ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_DOT);
    }
    xSemaphoreGive(s_bmx);
    if (s_btask) xTaskNotifyGive(s_btask);
}

// Playlist = all mp3 files in this folder; directories come first in s_ent.
static void start_playlist(uint32_t start_ms, bool paused)
{
    static const char *names[MAX_ENTRIES];
    int cnt = 0, start = 0;
    for (int i = 0; i < s_n; i++) {
        if (s_ent[i].is_dir) continue;
        if (i == s_sel) start = cnt;
        names[cnt++] = s_ent[i].name;
    }
    player_set_playlist(s_cwd, names, cnt);
    player_play_at(start, start_ms, paused);
    s_view = VIEW_PLAYING;
    lv_screen_load(scr_play);
}

static void jump_to(char c)
{
    c = tolower((unsigned char)c);
    for (int k = 1; k <= s_n; k++) {
        int i = (s_sel + k) % s_n;
        if (tolower((unsigned char)s_ent[i].name[0]) == c) { s_sel = i; return; }
    }
}

static void open_selected(void)
{
    if (!s_sd_ok) {
        s_sd_ok = sdcard_mount() == ESP_OK;
        if (s_sd_ok) scan_dir();
        return;
    }
    if (s_sel >= s_n) return;
    entry_t *e = &s_ent[s_sel];
    if (e->is_dir) {
        size_t l = strlen(s_cwd);
        if (l + 1 + strlen(e->name) < sizeof(s_cwd)) {
            snprintf(s_cwd + l, sizeof(s_cwd) - l, "/%s", e->name);
            scan_dir();
        }
        return;
    }
    start_playlist(0, false);
}

static void go_up(void)
{
    if (strcmp(s_cwd, SD_MOUNT) == 0) return;
    char prev[256];
    char *slash = strrchr(s_cwd, '/');
    strlcpy(prev, slash + 1, sizeof(prev));
    *slash = 0;
    scan_dir();
    for (int i = 0; i < s_n; i++)
        if (s_ent[i].is_dir && !strcmp(s_ent[i].name, prev)) { s_sel = i; break; }
}

// ---------- now playing ----------
static void update_art(void)
{
    if (player_art_gen() == s_art_gen) return;
    bool have = player_copy_art(s_art_px, &s_art_gen);
    if (have) {
        lv_image_cache_drop(&s_art_dsc);
        lv_image_set_src(art_img, &s_art_dsc);
        lv_obj_invalidate(art_img);
        lv_obj_remove_flag(art_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(art_ph, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(art_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(art_ph, LV_OBJ_FLAG_HIDDEN);
    }
}

static void draw_playing(void)
{
    player_status_t st;
    player_get_status(&st);
    update_art();
    const char *icon = st.state == PLAYER_PLAYING ? LV_SYMBOL_PLAY :
                       st.state == PLAYER_PAUSED ? LV_SYMBOL_PAUSE : LV_SYMBOL_STOP;
    lv_label_set_text(lbl_state, icon);
    if (st.count) lv_label_set_text_fmt(lbl_idx, "%d / %d", st.index + 1, st.count);
    else lv_label_set_text(lbl_idx, "");

    const char *t = st.title[0] ? st.title : "Nothing playing";
    if (strcmp(lv_label_get_text(lbl_title), t)) lv_label_set_text(lbl_title, t);

    if (st.error[0]) lv_label_set_text(lbl_info, st.error);
    else if (st.sample_rate)
        lv_label_set_text_fmt(lbl_info, "%d kbps  %d.%d kHz\n%s", st.bitrate_kbps,
                              st.sample_rate / 1000, (st.sample_rate % 1000) / 100,
                              st.channels == 1 ? "mono" : "stereo");
    else lv_label_set_text(lbl_info, "");

    char a[16], b[16];
    fmt_time(a, sizeof(a), st.pos_ms);
    if (st.dur_ms) {
        fmt_time(b, sizeof(b), st.dur_ms);
        lv_label_set_text_fmt(lbl_time, "%s / %s", a, b);
        lv_bar_set_value(bar_pos, (int)((uint64_t)st.pos_ms * 1000 / st.dur_ms), LV_ANIM_OFF);
    } else {
        lv_label_set_text(lbl_time, a);
        lv_bar_set_value(bar_pos, 0, LV_ANIM_OFF);
    }
}

static void draw_footers(void)
{
    char buf[96];
    footer_text(buf, sizeof(buf));
    lv_label_set_text(lbl_bfoot, buf);
    lv_label_set_text(lbl_pfoot, buf);
}

// ---------- overlays ----------
static void close_overlay(void)
{
    if (ovl) lv_obj_delete(ovl);
    ovl = NULL;
    ovl_kind = 0;
}

static lv_obj_t *mk_overlay(int w, int h)
{
    close_overlay();
    lv_obj_t *o = lv_obj_create(lv_layer_top());
    lv_obj_set_size(o, w, h);
    lv_obj_center(o);
    lv_obj_set_style_bg_color(o, lv_color_hex(0x1C232B), 0);
    lv_obj_set_style_border_color(o, COL_ACCENT, 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_radius(o, 4, 0);
    lv_obj_set_style_pad_all(o, 4, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    ovl = o;
    return o;
}

static void show_help(void)
{
    lv_obj_t *o = mk_overlay(236, 131);
    lv_obj_set_style_bg_color(o, COL_BG, 0);
    lv_obj_t *m = mk_label(o, &lv_font_montserrat_12, COL_FG);
    lv_label_set_text(m,
        "; .  up/down    Enter  open/play\n"
        ",  Bksp  back   Tab  browser/player\n"
        "Space/G0 pause  n p  next/prev\n"
        "- =  volume     , /  seek (player)\n"
        "s shuffle  r repeat  x stop\n"
        "e EQ  b screen off  q exit\n"
        "Browser: letters jump, Fn+letter = cmd");
    ovl_kind = 2;
}

static void save_now(void)
{
    settings_t st = {0};
    player_status_t ps;
    player_get_status(&ps);
    st.valid = player_get_current(st.dir, sizeof(st.dir), st.file, sizeof(st.file));
    st.pos_ms = ps.pos_ms;
    st.volume = audio_out_get_volume();
    st.shuffle = ps.shuffle;
    st.repeat = ps.repeat;
    st.eq_on = eq_enabled();
    st.eq_preset = eq_preset();
    for (int i = 0; i < EQ_BANDS; i++) st.eq_db[i] = eq_get_band(i);
    settings_save(&st);
    s_dirty = false;
    s_last_pos_save_us = now_us();
}

static void restore(void)
{
    settings_t st;
    settings_load(&st);
    audio_out_set_volume(st.volume);
    player_set_modes(st.shuffle, st.repeat);
    if (st.eq_preset >= 0 && st.eq_preset < EQ_PRESET_COUNT) eq_load_preset(st.eq_preset);
    else for (int i = 0; i < EQ_BANDS; i++) eq_set_band(i, st.eq_db[i]);
    eq_set_enabled(st.eq_on);
    if (!s_sd_ok || !st.valid || strncmp(st.dir, SD_MOUNT, strlen(SD_MOUNT))) return;
    DIR *d = opendir(st.dir);
    if (!d) return;
    closedir(d);
    strlcpy(s_cwd, st.dir, sizeof(s_cwd));
    scan_dir();
    for (int i = 0; i < s_n; i++) {
        if (!s_ent[i].is_dir && !strcmp(s_ent[i].name, st.file)) {
            s_sel = i;
            ESP_LOGI("ui", "resuming %s at %lu ms (paused)", st.file, (unsigned long)st.pos_ms);
            start_playlist(st.pos_ms, true);
            return;
        }
    }
}

static void draw_eq(void)
{
    int p = eq_preset();
    lv_label_set_text_fmt(eq_title, "EQ %s  %s", eq_enabled() ? "ON" : "OFF",
                          p >= 0 ? EQ_PRESETS[p].name : "Custom");
    for (int i = 0; i < EQ_BANDS; i++) {
        float db = eq_get_band(i);
        lv_bar_set_value(eq_bar[i], (int)lroundf(db * 2), LV_ANIM_OFF);
        {   // LVGL's printf has no %f: format tenths by hand
            int t = (int)(db * 10.0f + (db < 0 ? -0.5f : 0.5f));
            char vb[32];
            snprintf(vb, sizeof(vb), "%c%d.%d", t < 0 ? '-' : (t > 0 ? '+' : ' '), abs(t) / 10, abs(t) % 10);
            lv_label_set_text(eq_val[i], vb);
        }
        lv_color_t c = i == eq_sel ? COL_ACCENT : COL_DIM;
        lv_obj_set_style_text_color(eq_freq[i], c, 0);
        lv_obj_set_style_text_color(eq_val[i], i == eq_sel ? COL_FG : COL_DIM, 0);
        lv_obj_set_style_bg_color(eq_bar[i], eq_enabled() ? c : lv_color_hex(0x404850), LV_PART_INDICATOR);
    }
}

static void show_eq(void)
{
    static const char *fl[EQ_BANDS] = { "60", "150", "400", "1k", "2.4k", "15k" };
    lv_obj_t *o = mk_overlay(236, 131);
    lv_obj_set_style_bg_color(o, COL_BG, 0);
    eq_title = mk_label(o, &lv_font_montserrat_12, COL_ACCENT);
    lv_obj_set_pos(eq_title, 0, -2);
    lv_obj_t *hint = mk_label(o, &lv_font_montserrat_12, COL_DIM);
    lv_label_set_text(hint, "Spc on/off  p preset");
    lv_obj_align(hint, LV_ALIGN_TOP_RIGHT, 0, -2);
    for (int i = 0; i < EQ_BANDS; i++) {
        int x = 4 + i * 37;
        eq_val[i] = mk_label(o, &lv_font_montserrat_12, COL_DIM);
        lv_obj_set_pos(eq_val[i], x - 2, 14);
        eq_bar[i] = lv_bar_create(o);
        lv_bar_set_mode(eq_bar[i], LV_BAR_MODE_SYMMETRICAL);
        lv_bar_set_range(eq_bar[i], -24, 24);
        lv_obj_set_size(eq_bar[i], 10, 64);
        lv_obj_set_pos(eq_bar[i], x + 8, 31);
        lv_obj_set_style_bg_color(eq_bar[i], lv_color_hex(0x2A323B), LV_PART_MAIN);
        eq_freq[i] = mk_label(o, &lv_font_montserrat_12, COL_DIM);
        lv_label_set_text(eq_freq[i], fl[i]);
        lv_obj_set_pos(eq_freq[i], x, 98);
    }
    ovl_kind = 5;
    draw_eq();
}

static void eq_key(const key_event_t *ev)
{
    uint8_t k = ev->base;
    if (k == ',') eq_sel = (eq_sel + EQ_BANDS - 1) % EQ_BANDS;
    else if (k == '/') eq_sel = (eq_sel + 1) % EQ_BANDS;
    else if (k == ';') eq_set_band(eq_sel, eq_get_band(eq_sel) + 1);
    else if (k == '.') eq_set_band(eq_sel, eq_get_band(eq_sel) - 1);
    else if (k == ' ') eq_set_enabled(!eq_enabled());
    else if (k == 'p') eq_load_preset((eq_preset() + 1) % EQ_PRESET_COUNT);
    else { close_overlay(); return; }
    mark_dirty();
    draw_eq();
}

static void screen_set(bool on)
{
    s_screen_on = on;
    display_backlight(on);
}

static void show_exit_confirm(void)
{
    lv_obj_t *o = mk_overlay(200, 70);
    lv_obj_t *t = mk_label(o, &lv_font_montserrat_14, COL_ACCENT);
    lv_label_set_text(t, "Exit to Launcher?");
    lv_obj_t *m = mk_label(o, &lv_font_montserrat_12, COL_FG);
    lv_label_set_text(m, "Enter = restart into Launcher\nany other key = stay");
    lv_obj_align(m, LV_ALIGN_TOP_LEFT, 0, 22);
    ovl_kind = 4;
}

// Launcher comes up on every boot, so leaving the player is just a clean restart.
static void exit_to_launcher(void)
{
    save_now();
    player_stop();
    audio_out_pause(true);
    lvgl_port_unlock();
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_restart();
}

// ---------- public ----------
void ui_init(void)
{
    s_bmx = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(browse_task, "browse", 4096, NULL, 1, &s_btask, 0);
    lvgl_port_lock(0);

    // Browser
    scr_browser = mk_screen();
    lbl_path = mk_label(scr_browser, &lv_font_montserrat_12, COL_ACCENT);
    lv_obj_set_width(lbl_path, 170);
    lv_label_set_long_mode(lbl_path, LV_LABEL_LONG_DOT);
    lv_obj_align(lbl_path, LV_ALIGN_TOP_LEFT, 2, 1);
    lbl_bcount = mk_label(scr_browser, &lv_font_montserrat_12, COL_DIM);   // same style as the player's counter
    lv_obj_align(lbl_bcount, LV_ALIGN_TOP_RIGHT, -4, 1);
    // Rows:  Title
    //        Artist(s)
    for (int i = 0; i < ROWS; i++) {
        row_bg[i] = lv_obj_create(scr_browser);
        lv_obj_remove_style_all(row_bg[i]);
        lv_obj_set_size(row_bg[i], 240, ROW_H);
        lv_obj_set_pos(row_bg[i], 0, 16 + i * ROW_H);
        lv_obj_set_style_bg_color(row_bg[i], COL_SEL, 0);
        lv_obj_remove_flag(row_bg[i], LV_OBJ_FLAG_SCROLLABLE);
        row_title[i] = mk_label(row_bg[i], &lv_font_montserrat_14, COL_FG);
        lv_obj_set_width(row_title[i], 232);
        lv_obj_set_pos(row_title[i], 4, -1);
        row_sub[i] = mk_label(row_bg[i], &lv_font_montserrat_12, COL_DIM);
        lv_obj_set_width(row_sub[i], 232);
        lv_obj_set_pos(row_sub[i], 4, 12);
    }
    lbl_bfoot = mk_label(scr_browser, &lv_font_montserrat_12, COL_DIM);
    lv_obj_align(lbl_bfoot, LV_ALIGN_BOTTOM_LEFT, 2, -1);

    // Now playing:  [state]                      [n / N]
    //               [64x64 art]  title (scrolling)
    //                            bitrate / rate / channels
    //                            time
    //               [=========== progress ===========]
    //               footer
    scr_play = mk_screen();
    lbl_state = mk_label(scr_play, &lv_font_montserrat_14, COL_ACCENT);
    lv_obj_align(lbl_state, LV_ALIGN_TOP_LEFT, 4, 2);
    lbl_idx = mk_label(scr_play, &lv_font_montserrat_12, COL_DIM);
    lv_obj_align(lbl_idx, LV_ALIGN_TOP_RIGHT, -4, 1);      // same spot as the browser counter

    art_box = lv_obj_create(scr_play);
    lv_obj_remove_style_all(art_box);
    lv_obj_set_size(art_box, ART_SIZE, ART_SIZE);
    lv_obj_set_pos(art_box, 4, 20);
    lv_obj_set_style_bg_color(art_box, lv_color_hex(0x2A323B), 0);
    lv_obj_set_style_bg_opa(art_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(art_box, 3, 0);
    lv_obj_set_style_clip_corner(art_box, true, 0);
    lv_obj_remove_flag(art_box, LV_OBJ_FLAG_SCROLLABLE);
    art_ph = mk_label(art_box, &lv_font_montserrat_16, COL_DIM);
    lv_label_set_text(art_ph, LV_SYMBOL_AUDIO);
    lv_obj_center(art_ph);
    art_img = lv_image_create(art_box);
    lv_obj_set_pos(art_img, 0, 0);
    lv_obj_add_flag(art_img, LV_OBJ_FLAG_HIDDEN);

    const int tx = 4 + ART_SIZE + 6, tw = 240 - tx - 4;
    lbl_title = mk_label(scr_play, &lv_font_montserrat_16, COL_FG);
    lv_obj_set_width(lbl_title, tw);
    lv_label_set_long_mode(lbl_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_pos(lbl_title, tx, 20);
    lbl_info = mk_label(scr_play, &lv_font_montserrat_12, COL_DIM);
    lv_obj_set_width(lbl_info, tw);
    lv_obj_set_pos(lbl_info, tx, 41);
    lbl_time = mk_label(scr_play, &lv_font_montserrat_14, COL_FG);
    lv_obj_set_pos(lbl_time, tx, 72);
    bar_pos = lv_bar_create(scr_play);
    lv_obj_set_size(bar_pos, 232, 5);
    lv_obj_set_pos(bar_pos, 4, 92);
    lv_bar_set_range(bar_pos, 0, 1000);
    lv_obj_set_style_bg_color(bar_pos, lv_color_hex(0x2A323B), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar_pos, lv_color_hex(0x5CBEFF), LV_PART_INDICATOR);
    lbl_pfoot = mk_label(scr_play, &lv_font_montserrat_12, COL_DIM);
    lv_obj_align(lbl_pfoot, LV_ALIGN_BOTTOM_LEFT, 2, -1);

    s_sd_ok = sdcard_mount() == ESP_OK;
    if (s_sd_ok) scan_dir();
    draw_browser();
    draw_playing();
    draw_footers();
    lv_screen_load(scr_browser);
    restore();
    if (s_view == VIEW_BROWSER) draw_browser();
    lvgl_port_unlock();
    s_last_key_us = s_last_pos_save_us = now_us();
}

static void handle_overlay_key(const key_event_t *ev)
{
    if (ovl_kind == 5) { eq_key(ev); return; }
    if (ovl_kind == 4) {
        if (ev->key == KEY_ENTER) exit_to_launcher();
        close_overlay();
        return;
    }
    close_overlay();
}

void ui_handle_key(const key_event_t *ev)
{
    if (!ev->pressed) return;
    s_last_key_us = now_us();
    if (!s_screen_on) {
        // G0 toggles play/pause with the screen kept off; any other key wakes it.
        if (ev->key == KEY_G0) { player_toggle_pause(); mark_dirty(); }
        else screen_set(true);
        return;
    }
    lvgl_port_lock(0);

    if (ovl_kind) {
        handle_overlay_key(ev);
        lvgl_port_unlock();
        return;
    }

    uint8_t k = ev->base;   // act on the printed key; Fn-arrows also map here
    switch (ev->key) {
    case KEY_UP:    k = ';'; break;
    case KEY_DOWN:  k = '.'; break;
    case KEY_LEFT:  k = ','; break;
    case KEY_RIGHT: k = '/'; break;
    default: break;
    }

    if (s_view == VIEW_BROWSER && s_sd_ok && !ev->fn && k < 0x80 && isalnum(k)) {
        jump_to(k);
        draw_browser();
        lvgl_port_unlock();
        return;
    }

    switch (k) {
    case ' ': case KEY_G0: player_toggle_pause(); mark_dirty(); break;
    case 'e': show_eq(); break;
    case 'b': screen_set(false); break;
    case 'n': player_next(); break;
    case 'p': player_prev(); break;
    case 'x': player_stop(); break;
    case '=': audio_out_set_volume(audio_out_get_volume() + 5); mark_dirty(); break;
    case '-': audio_out_set_volume(audio_out_get_volume() - 5); mark_dirty(); break;
    case 's': player_toggle_shuffle(); mark_dirty(); break;
    case 'r': player_cycle_repeat(); mark_dirty(); break;
    case 'h': show_help(); break;
    case 'q': show_exit_confirm(); break;
    case KEY_TAB:
        s_view = s_view == VIEW_BROWSER ? VIEW_PLAYING : VIEW_BROWSER;
        lv_screen_load(s_view == VIEW_BROWSER ? scr_browser : scr_play);
        break;
    default:
        if (s_view == VIEW_BROWSER) {
            if (k == ';' && s_sel > 0) s_sel--;
            else if (k == '.' && s_sel < s_n - 1) s_sel++;
            else if (k == KEY_ENTER || k == '/') open_selected();
            else if (k == ',' || k == KEY_BACKSPACE || k == '`') go_up();
        } else {
            if (k == ',') player_seek(-10);
            else if (k == '/') player_seek(+10);
            else if (k == ';') { audio_out_set_volume(audio_out_get_volume() + 5); mark_dirty(); }
            else if (k == '.') { audio_out_set_volume(audio_out_get_volume() - 5); mark_dirty(); }
            else if (k == KEY_BACKSPACE || k == '`') {
                s_view = VIEW_BROWSER;
                lv_screen_load(scr_browser);
            }
        }
        break;
    }
    if (s_view == VIEW_BROWSER) draw_browser();
    draw_playing();
    draw_footers();
    lvgl_port_unlock();
}

// ---- serial screenshot: re-render the whole screen and stream the pixels ----
static volatile bool s_shot;

static void shot_flush_cb(lv_event_t *e)
{
    if (!s_shot) return;
    lv_display_t *d = lv_event_get_target(e);
    const lv_area_t *a = lv_event_get_param(e);
    lv_draw_buf_t *buf = lv_display_get_buf_active(d);
    if (!a || !buf) return;
    int w = lv_area_get_width(a), h = lv_area_get_height(a);
    printf("SHOT AREA %d %d %d %d\n", (int)a->x1, (int)a->y1, w, h);
    static char line[240 * 4 + 2];
    const uint16_t *px = (const uint16_t *)buf->data;
    for (int y = 0; y < h; y++) {
        int o = 0;
        for (int x = 0; x < w; x++) o += sprintf(line + o, "%04x", px[y * w + x]);
        line[o++] = '\n';
        fwrite(line, 1, o, stdout);
    }
}

static void shot_done_cb(lv_event_t *e)
{
    if (!s_shot) return;
    s_shot = false;
    printf("SHOT END\n");
    fflush(stdout);
}

void ui_screenshot(void)
{
    static bool hooked;
    lvgl_port_lock(0);
    lv_display_t *d = lv_display_get_default();
    if (!hooked) {
        lv_display_add_event_cb(d, shot_flush_cb, LV_EVENT_FLUSH_START, NULL);
        lv_display_add_event_cb(d, shot_done_cb, LV_EVENT_REFR_READY, NULL);
        hooked = true;
    }
    printf("SHOT BEGIN %d %d\n", (int)lv_display_get_horizontal_resolution(d), (int)lv_display_get_vertical_resolution(d));
    s_shot = true;
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
    lvgl_port_unlock();
}

void ui_debug_rows(void)
{
    lvgl_port_lock(0);
    printf("ROWS %d/%d\n", s_sel + 1, s_n);
    for (int i = 0; i < ROWS; i++) {
        if (lv_obj_has_flag(row_bg[i], LV_OBJ_FLAG_HIDDEN)) continue;
        printf("ROW%d%s title=\"%s\" artist=\"%s\"\n", i, s_top + i == s_sel ? "*" : " ",
               lv_label_get_text(row_title[i]), lv_label_get_text(row_sub[i]));
    }
    lvgl_port_unlock();
}

void ui_tick(void)
{
    int64_t t = now_us();
    if (s_last_batt_us == 0 || t - s_last_batt_us > 10000000) {
        int mv;
        s_batt = battery_read(&mv);
        if (s_last_batt_us == 0) ESP_LOGI("ui", "battery %d%% (%d mV)", s_batt, mv);
        s_last_batt_us = t;
    }
    player_status_t ps;
    player_get_status(&ps);
    if ((s_dirty && t - s_dirty_at_us > 2000000) ||
        (ps.state == PLAYER_PLAYING && t - s_last_pos_save_us > 15000000)) save_now();
    if (s_screen_on && ps.state == PLAYER_PLAYING && !ovl_kind && t - s_last_key_us > 30000000)
        screen_set(false);
    if (!s_screen_on) return;
    lvgl_port_lock(0);
    if (s_browse_redraw && s_view == VIEW_BROWSER && !ovl_kind) {
        s_browse_redraw = false;
        draw_browser();
    }
    draw_playing();
    draw_footers();
    lvgl_port_unlock();
}
