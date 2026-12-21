// MP3 playback engine: reads from SD, decodes with Helix, writes to audio_out.
#include "player.h"
#include "audio_out.h"
#include "mp3dec.h"
#include "art.h"
#include "eq.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_random.h"

static const char *TAG = "player";

typedef enum { CMD_PLAY, CMD_PAUSE, CMD_STOP, CMD_NEXT, CMD_PREV, CMD_SEEK } cmd_type_t;
typedef struct { cmd_type_t type; int arg; uint32_t start_ms; bool paused; } cmd_t;

static QueueHandle_t s_q;
static SemaphoreHandle_t s_mx;
static player_status_t s_st;

static char s_dir[256];
static char **s_names;
static int s_count;

#define INBUF_SIZE 4096
static void lock(void);
static void unlock(void);
static uint8_t s_in[INBUF_SIZE];
static int16_t s_pcm[MAX_NCHAN * MAX_NGRAN * MAX_NSAMP];
static int16_t s_stereo[MAX_NGRAN * MAX_NSAMP * 2];

// Album art: decoded into s_art_dec by the player task, published to s_art.
static uint16_t s_art_dec[ART_SIZE * ART_SIZE];
static uint16_t s_art[ART_SIZE * ART_SIZE];
static bool s_art_valid;
static uint32_t s_art_gen;
static volatile uint32_t s_art_req;          // bumped per track; stale results are dropped
static char s_art_path[512], s_art_dir[256];
static TaskHandle_t s_art_task;

static void art_task(void *arg)
{
    static char path[512], dir[256];
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint32_t req;
        lock();
        req = s_art_req;
        strlcpy(path, s_art_path, sizeof(path));
        strlcpy(dir, s_art_dir, sizeof(dir));
        unlock();
        const char *src = "none";
        bool ok = false;
        FILE *f = fopen(path, "rb");
        if (f) {
            uint8_t h[10];
            long id3 = 0;
            if (fread(h, 1, 10, f) == 10 && !memcmp(h, "ID3", 3)) {
                id3 = ((h[6] & 0x7F) << 21) | ((h[7] & 0x7F) << 14) | ((h[8] & 0x7F) << 7) | (h[9] & 0x7F);
                id3 += 10 + ((h[5] & 0x10) ? 10 : 0);
            }
            ok = art_load(f, id3, dir, s_art_dec, ART_SIZE, &src);
            fclose(f);
        }
        lock();
        if (req == s_art_req) {
            s_art_valid = ok;
            if (ok) memcpy(s_art, s_art_dec, sizeof(s_art));
            s_art_gen++;
        }
        unlock();
        ESP_LOGI(TAG, "art: %s", src);
    }
}

static void lock(void)   { xSemaphoreTake(s_mx, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mx); }
static void send(cmd_type_t t, int arg) { cmd_t c = { t, arg, 0, false }; xQueueSend(s_q, &c, pdMS_TO_TICKS(100)); }

void player_play_at(int index, uint32_t start_ms, bool paused)
{
    cmd_t c = { CMD_PLAY, index, start_ms, paused };
    xQueueSend(s_q, &c, pdMS_TO_TICKS(100));
}

void player_set_modes(bool shuffle, int repeat)
{
    lock(); s_st.shuffle = shuffle; s_st.repeat = (repeat_mode_t)(repeat % 3); unlock();
}

bool player_get_current(char *dir, size_t dlen, char *file, size_t flen)
{
    lock();
    bool ok = s_count > 0 && s_st.index >= 0 && s_st.index < s_count && s_st.title[0];
    if (ok) { strlcpy(dir, s_dir, dlen); strlcpy(file, s_names[s_st.index], flen); }
    unlock();
    return ok;
}

void player_play(int index)       { send(CMD_PLAY, index); }
void player_toggle_pause(void)    { send(CMD_PAUSE, 0); }
void player_stop(void)            { send(CMD_STOP, 0); }
void player_next(void)            { send(CMD_NEXT, 0); }
void player_prev(void)            { send(CMD_PREV, 0); }
void player_seek(int delta_sec)   { send(CMD_SEEK, delta_sec); }

void player_toggle_shuffle(void)  { lock(); s_st.shuffle = !s_st.shuffle; unlock(); }
void player_cycle_repeat(void)    { lock(); s_st.repeat = (s_st.repeat + 1) % 3; unlock(); }
void player_get_status(player_status_t *out) { lock(); *out = s_st; unlock(); }

uint32_t player_art_gen(void) { return s_art_gen; }

bool player_copy_art(uint16_t *dst, uint32_t *gen)
{
    lock();
    bool v = s_art_valid;
    if (v) memcpy(dst, s_art, sizeof(s_art));
    if (gen) *gen = s_art_gen;
    unlock();
    return v;
}

void player_set_playlist(const char *dir, const char *const *names, int count)
{
    // Stop first so the decoder never reads a freed name.
    player_stop();
    vTaskDelay(pdMS_TO_TICKS(50));
    lock();
    for (int i = 0; i < s_count; i++) free(s_names[i]);
    free(s_names);
    s_names = count ? calloc(count, sizeof(char *)) : NULL;
    s_count = 0;
    for (int i = 0; i < count && s_names; i++) {
        s_names[i] = strdup(names[i]);
        if (s_names[i]) s_count++;
    }
    strlcpy(s_dir, dir, sizeof(s_dir));
    s_st.count = s_count;
    unlock();
}

static void set_title(const char *name)
{
    strlcpy(s_st.title, name, sizeof(s_st.title));
    char *dot = strrchr(s_st.title, '.');
    if (dot) *dot = 0;
}

// Size of an ID3v2 tag at the start of the file (0 if none).
static long id3v2_size(FILE *f)
{
    uint8_t h[10];
    fseek(f, 0, SEEK_SET);
    if (fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3) != 0) return 0;
    long sz = ((h[6] & 0x7F) << 21) | ((h[7] & 0x7F) << 14) | ((h[8] & 0x7F) << 7) | (h[9] & 0x7F);
    sz += 10;
    if (h[5] & 0x10) sz += 10;  // footer
    return sz;
}

// Frame count from a Xing/Info VBR header in the first frame, or 0.
static uint32_t xing_frames(const uint8_t *frame, int len)
{
    for (int i = 4; i + 12 < len && i < 48; i++) {
        if (!memcmp(frame + i, "Xing", 4) || !memcmp(frame + i, "Info", 4)) {
            const uint8_t *p = frame + i + 4;
            if (p[3] & 0x01)
                return ((uint32_t)p[4] << 24) | (p[5] << 16) | (p[6] << 8) | p[7];
            return 0;
        }
    }
    return 0;
}

static int pick_next(int cur, int dir, bool user)
{
    if (s_count == 0) return -1;
    if (!user && s_st.repeat == REPEAT_ONE) return cur;
    if (s_st.shuffle && s_count > 1) {
        int n;
        do { n = esp_random() % s_count; } while (n == cur);
        return n;
    }
    int n = cur + dir;
    if (n >= s_count) return (s_st.repeat == REPEAT_ALL || user) ? 0 : -1;
    if (n < 0) return s_count - 1;
    return n;
}

typedef enum { END_EOF, END_CMD, END_ERROR } end_reason_t;

// Plays one file. Returns why it ended; on END_CMD *pending holds the command.
static end_reason_t play_file(int index, uint32_t start_ms, bool start_paused, cmd_t *pending)
{
    char path[512];
    lock();
    if (index < 0 || index >= s_count) { unlock(); return END_ERROR; }
    snprintf(path, sizeof(path), "%s/%s", s_dir, s_names[index]);
    s_st.index = index;
    set_title(s_names[index]);
    s_st.pos_ms = s_st.dur_ms = 0;
    s_st.bitrate_kbps = s_st.sample_rate = s_st.channels = 0;
    s_st.error[0] = 0;
    s_st.state = PLAYER_PLAYING;
    unlock();

    FILE *f = fopen(path, "rb");
    if (!f) {
        lock(); snprintf(s_st.error, sizeof(s_st.error), "Can't open file"); unlock();
        ESP_LOGE(TAG, "open failed: %s", path);
        return END_ERROR;
    }
    setvbuf(f, NULL, _IOFBF, 4096);
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    long data_start = id3v2_size(f);

    // Album art loads in the background so audio starts immediately.
    lock();
    s_art_req++;
    s_art_valid = false;
    s_art_gen++;
    strlcpy(s_art_path, path, sizeof(s_art_path));
    strlcpy(s_art_dir, s_dir, sizeof(s_art_dir));
    unlock();
    xTaskNotifyGive(s_art_task);
    ESP_LOGI(TAG, "play \"%s\"", s_st.title);

    fseek(f, data_start, SEEK_SET);
    long data_len = fsize - data_start;

    HMP3Decoder dec = MP3InitDecoder();
    if (!dec) { fclose(f); return END_ERROR; }

    int left = 0;
    uint8_t *rp = s_in;
    bool eof = false, first = true, paused = start_paused;
    uint64_t samples_out = 0;     // since base_ms
    uint32_t base_ms = 0;
    int sr = 0;
    int bad = 0;
    end_reason_t why = END_EOF;

    audio_out_pause(paused);
    eq_reset_state();
    if (paused) { lock(); s_st.state = PLAYER_PAUSED; s_st.pos_ms = start_ms; unlock(); }

    for (;;) {
        // Commands
        cmd_t c;
        TickType_t wait = paused ? pdMS_TO_TICKS(50) : 0;
        if (xQueueReceive(s_q, &c, wait) == pdTRUE) {
            if (c.type == CMD_PAUSE) {
                paused = !paused;
                audio_out_pause(paused);
                lock(); s_st.state = paused ? PLAYER_PAUSED : PLAYER_PLAYING; unlock();
            } else if (c.type == CMD_SEEK && s_st.dur_ms > 0 && data_len > 0) {
                int64_t cur = base_ms + (sr ? samples_out * 1000 / sr : 0);
                int64_t t = cur + (int64_t)c.arg * 1000;
                if (t < 0) t = 0;
                if (t >= s_st.dur_ms) t = s_st.dur_ms - 1000;
                if (t < 0) t = 0;
                long off = data_start + (long)((double)t / s_st.dur_ms * data_len);
                fseek(f, off, SEEK_SET);
                left = 0; rp = s_in; eof = false;
                base_ms = (uint32_t)t; samples_out = 0;
                lock(); s_st.pos_ms = base_ms; unlock();
            } else if (c.type != CMD_SEEK) {
                *pending = c;
                why = END_CMD;
                break;
            }
        }
        if (paused) continue;

        // Refill input
        if (left < MAINBUF_SIZE && !eof) {
            memmove(s_in, rp, left);
            rp = s_in;
            size_t n = fread(s_in + left, 1, INBUF_SIZE - left, f);
            if (n == 0) eof = true;
            left += n;
        }
        if (left <= 0) break;

        int off = MP3FindSyncWord(rp, left);
        if (off < 0) {
            if (eof) break;
            left = 0;
            continue;
        }
        rp += off; left -= off;

        if (first) {
            MP3FrameInfo fi;
            if (s_st.dur_ms == 0 && MP3GetNextFrameInfo(dec, &fi, rp) == ERR_MP3_NONE) {
                uint32_t frames = xing_frames(rp, left);
                int spf = (fi.version == MPEG1) ? 1152 : 576;
                lock();
                if (frames && fi.samprate)
                    s_st.dur_ms = (uint32_t)((uint64_t)frames * spf * 1000 / fi.samprate);
                else if (fi.bitrate)
                    s_st.dur_ms = (uint32_t)((uint64_t)data_len * 8000 / fi.bitrate);
                unlock();
                if (start_ms > 0 && s_st.dur_ms > start_ms + 1000) {
                    long off2 = data_start + (long)((double)start_ms / s_st.dur_ms * data_len);
                    fseek(f, off2, SEEK_SET);
                    left = 0; rp = s_in; eof = false;
                    base_ms = start_ms; samples_out = 0;
                    lock(); s_st.pos_ms = base_ms; unlock();
                    start_ms = 0;
                    continue;   // first stays true; the next frame header is parsed again
                }
                start_ms = 0;
            }
        }

        int err = MP3Decode(dec, &rp, &left, s_pcm, 0);
        if (err == ERR_MP3_INDATA_UNDERFLOW || err == ERR_MP3_MAINDATA_UNDERFLOW) {
            if (eof) break;
            if (left >= INBUF_SIZE - 16) { rp++; left--; }   // stuck, skip a byte
            continue;
        }
        if (err != ERR_MP3_NONE) {
            if (left > 0) { rp++; left--; }
            if (++bad > 200) {
                lock(); snprintf(s_st.error, sizeof(s_st.error), "Decode error %d", err); unlock();
                why = END_ERROR;
                break;
            }
            continue;
        }
        bad = 0;

        MP3FrameInfo fi;
        MP3GetLastFrameInfo(dec, &fi);
        if (fi.samprate != sr) {
            sr = fi.samprate;
            audio_out_set_rate(sr);
        }
        if (first) {
            first = false;
            lock();
            s_st.sample_rate = fi.samprate;
            s_st.channels = fi.nChans;
            s_st.bitrate_kbps = fi.bitrate / 1000;
            unlock();
        }

        int frames;
        const int16_t *out;
        if (fi.nChans == 1) {
            frames = fi.outputSamps;
            for (int i = 0; i < frames; i++) s_stereo[2 * i] = s_stereo[2 * i + 1] = s_pcm[i];
            out = s_stereo;
        } else {
            frames = fi.outputSamps / 2;
            out = s_pcm;
        }
        if (out != s_stereo) { memcpy(s_stereo, out, frames * 4); out = s_stereo; }
        eq_process(s_stereo, frames, sr);
        audio_out_write(out, frames);
        samples_out += frames;

        lock();
        s_st.pos_ms = base_ms + (uint32_t)(samples_out * 1000 / sr);
        if (fi.bitrate) s_st.bitrate_kbps = fi.bitrate / 1000;
        unlock();
    }

    MP3FreeDecoder(dec);
    fclose(f);
    return why;
}

static void player_task(void *arg)
{
    cmd_t c;
    for (;;) {
        xQueueReceive(s_q, &c, portMAX_DELAY);
    handle:
        if (c.type == CMD_STOP || c.type == CMD_PAUSE || c.type == CMD_SEEK) {
            lock(); s_st.state = PLAYER_STOPPED; s_st.pos_ms = 0; unlock();
            if (c.type == CMD_PAUSE && s_count > 0) c = (cmd_t){ CMD_PLAY, s_st.index, 0, false };
            else continue;
        }
        int idx;
        if (c.type == CMD_PLAY) idx = c.arg;
        else if (c.type == CMD_NEXT) idx = pick_next(s_st.index, +1, true);
        else /* PREV */ idx = (s_st.pos_ms > 3000) ? s_st.index : pick_next(s_st.index, -1, true);

        int errors = 0;
        uint32_t start_ms = (c.type == CMD_PLAY) ? c.start_ms : 0;
        bool start_paused = (c.type == CMD_PLAY) ? c.paused : false;
        while (idx >= 0) {
            cmd_t pending;
            end_reason_t r = play_file(idx, start_ms, start_paused, &pending);
            start_ms = 0; start_paused = false;
            if (r == END_CMD) { c = pending; goto handle; }
            if (r == END_ERROR && ++errors >= s_count) break;   // every file failed
            if (r == END_EOF) errors = 0;
            idx = pick_next(idx, +1, false);
        }
        lock(); s_st.state = PLAYER_STOPPED; s_st.pos_ms = 0; unlock();
        audio_out_pause(true);
    }
}

void player_init(void)
{
    s_q = xQueueCreate(8, sizeof(cmd_t));
    s_mx = xSemaphoreCreateMutex();
    s_st.repeat = REPEAT_ALL;
    art_init();
    xTaskCreatePinnedToCore(art_task, "art", 4096, NULL, 2, &s_art_task, 0);
    xTaskCreatePinnedToCore(player_task, "player", 12288, NULL, 6, NULL, 1);
}
