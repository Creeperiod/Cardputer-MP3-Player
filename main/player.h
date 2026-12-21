#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef enum { PLAYER_STOPPED, PLAYER_PLAYING, PLAYER_PAUSED } player_state_t;
typedef enum { REPEAT_OFF, REPEAT_ALL, REPEAT_ONE } repeat_mode_t;

typedef struct {
    player_state_t state;
    char title[96];
    int index, count;          // position in playlist
    uint32_t pos_ms, dur_ms;   // dur_ms == 0 if unknown
    int bitrate_kbps, sample_rate, channels;
    bool shuffle;
    repeat_mode_t repeat;
    char error[64];            // last error, empty if none
} player_status_t;

void player_init(void);
// Takes a copy of `names` (file names inside `dir`).
void player_set_playlist(const char *dir, const char *const *names, int count);
void player_play(int index);
void player_play_at(int index, uint32_t start_ms, bool paused);
void player_set_modes(bool shuffle, int repeat);
// Folder and file name of the current track; false if nothing loaded.
bool player_get_current(char *dir, size_t dlen, char *file, size_t flen);
void player_toggle_pause(void);
void player_stop(void);
void player_next(void);
void player_prev(void);
void player_seek(int delta_sec);
void player_toggle_shuffle(void);
void player_cycle_repeat(void);
void player_get_status(player_status_t *out);
// Album art (ART_SIZE x ART_SIZE RGB565). The generation number changes
// whenever a new track's art (or lack of it) is published.
uint32_t player_art_gen(void);
bool player_copy_art(uint16_t *dst, uint32_t *gen);
