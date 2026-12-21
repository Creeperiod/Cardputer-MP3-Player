#include "art.h"
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "rom/tjpgd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"     // TJpgDec in the ESP32-S3 ROM (RGB888 output, 1/2/4/8 scaling)

static const char *TAG = "art";

typedef struct {
    FILE *f;
    long remain;
    uint16_t *out;
    int size;            // output is size x size
    int side, cx0, cy0;
} jctx_t;

static SemaphoreHandle_t s_mx;   // the ROM decoder's work buffer is shared
void art_init(void) { if (!s_mx) s_mx = xSemaphoreCreateMutex(); }

static uint8_t s_work[3100] __attribute__((aligned(4)));

static UINT jd_in(JDEC *jd, BYTE *buf, UINT n)
{
    jctx_t *c = jd->device;
    if ((long)n > c->remain) n = c->remain;
    if (n == 0) return 0;
    if (buf) n = fread(buf, 1, n, c->f);
    else fseek(c->f, n, SEEK_CUR);
    c->remain -= n;
    return n;
}

// Maps each decoded pixel of the centred square crop onto the thumbnail.
// Works for both down- and up-scaling (a source pixel fills its whole span).
static UINT jd_out(JDEC *jd, void *bitmap, JRECT *r)
{
    jctx_t *c = jd->device;
    const BYTE *p = bitmap;
    for (int y = r->top; y <= r->bottom; y++) {
        int sy = y - c->cy0;
        bool row_in = sy >= 0 && sy < c->side;
        int ty0 = row_in ? sy * c->size / c->side : 0;
        int ty1 = row_in ? (sy + 1) * c->size / c->side : 0;
        if (ty1 <= ty0) ty1 = ty0 + 1;
        for (int x = r->left; x <= r->right; x++, p += 3) {
            int sx = x - c->cx0;
            if (!row_in || sx < 0 || sx >= c->side) continue;
            uint16_t px = ((p[0] & 0xF8) << 8) | ((p[1] & 0xFC) << 3) | (p[2] >> 3);
            int tx0 = sx * c->size / c->side;
            int tx1 = (sx + 1) * c->size / c->side;
            if (tx1 <= tx0) tx1 = tx0 + 1;
            for (int ty = ty0; ty < ty1 && ty < c->size; ty++)
                for (int tx = tx0; tx < tx1 && tx < c->size; tx++)
                    c->out[ty * c->size + tx] = px;
        }
    }
    return 1;
}

static bool decode_locked(FILE *f, long len, uint16_t *out, int size);

bool art_decode_jpeg(FILE *f, long len, uint16_t *out, int size)
{
    art_init();
    xSemaphoreTake(s_mx, portMAX_DELAY);
    bool ok = decode_locked(f, len, out, size);
    xSemaphoreGive(s_mx);
    return ok;
}

static bool decode_locked(FILE *f, long len, uint16_t *out, int size)
{
    int64_t t0 = esp_timer_get_time();
    JDEC jd;
    jctx_t c = { .f = f, .remain = len, .out = out, .size = size };
    JRESULT r = jd_prepare(&jd, jd_in, s_work, sizeof(s_work), &c);
    if (r != JDR_OK) {
        ESP_LOGW(TAG, "jd_prepare failed (%d)%s", r, r == JDR_FMT3 ? ": progressive JPEG not supported" : "");
        return false;
    }
    int w = jd.width, h = jd.height;
    int s = 3;
    while (s > 0 && ((w < h ? w : h) >> s) < size) s--;
    int dw = (w + (1 << s) - 1) >> s, dh = (h + (1 << s) - 1) >> s;
    c.side = dw < dh ? dw : dh;
    c.cx0 = (dw - c.side) / 2;
    c.cy0 = (dh - c.side) / 2;
    memset(out, 0, size * size * 2);
    r = jd_decomp(&jd, jd_out, s);
    if (r != JDR_OK) {
        ESP_LOGW(TAG, "jd_decomp failed (%d)", r);
        return false;
    }
    ESP_LOGD(TAG, "decoded %dx%d (1/%d) in %d ms", w, h, 1 << s,
             (int)((esp_timer_get_time() - t0) / 1000));
    return true;
}

static uint32_t be32(const uint8_t *b) { return ((uint32_t)b[0] << 24) | (b[1] << 16) | (b[2] << 8) | b[3]; }
static uint32_t syncsafe(const uint8_t *b) { return ((b[0] & 0x7F) << 21) | ((b[1] & 0x7F) << 14) | ((b[2] & 0x7F) << 7) | (b[3] & 0x7F); }

// Skips a null-terminated string in text encoding `enc`; returns bytes consumed or -1.
static long skip_str(FILE *f, int enc, long max)
{
    long n = 0;
    if (enc == 1 || enc == 2) {          // UTF-16: double null, 2-byte aligned
        while (n + 2 <= max) {
            int a = fgetc(f), b = fgetc(f);
            if (a == EOF || b == EOF) return -1;
            n += 2;
            if (a == 0 && b == 0) return n;
        }
    } else {
        while (n < max) {
            int a = fgetc(f);
            if (a == EOF) return -1;
            n++;
            if (a == 0) return n;
        }
    }
    return -1;
}

// Finds the embedded picture. On success leaves `f` at the image data and returns its length.
static long find_apic(FILE *f, long id3_size)
{
    uint8_t h[10];
    fseek(f, 0, SEEK_SET);
    if (fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3)) return 0;
    int ver = h[3];
    if (h[5] & 0x80) { ESP_LOGW(TAG, "unsynchronised ID3 tag, skipping art"); return 0; }
    long pos = 10, end = id3_size;
    if ((h[5] & 0x40) && ver >= 3) {       // extended header
        uint8_t e[4];
        if (fread(e, 1, 4, f) != 4) return 0;
        pos += (ver == 4) ? syncsafe(e) : be32(e) + 4;
    }

    while (pos + 10 < end) {
        fseek(f, pos, SEEK_SET);
        uint8_t fh[10];
        long hdr = (ver == 2) ? 6 : 10;
        if (fread(fh, 1, hdr, f) != (size_t)hdr || fh[0] == 0) return 0;   // padding
        long size;
        bool pic;
        if (ver == 2) {
            size = (fh[3] << 16) | (fh[4] << 8) | fh[5];
            pic = !memcmp(fh, "PIC", 3);
        } else {
            size = (ver == 4) ? syncsafe(fh + 4) : be32(fh + 4);
            pic = !memcmp(fh, "APIC", 4);
            if (pic && (fh[9] & 0x0C)) pic = false;   // compressed / encrypted frame
        }
        if (size <= 0 || pos + hdr + size > end) return 0;
        if (pic) {
            long left = size;
            int enc = fgetc(f); left--;
            if (ver == 2) { fseek(f, 3, SEEK_CUR); left -= 3; }          // "JPG"/"PNG"
            else {
                long m = skip_str(f, 0, left);                           // MIME type
                if (m < 0) return 0;
                left -= m;
            }
            fgetc(f); left--;                                            // picture type
            long d = skip_str(f, enc, left);                             // description
            if (d < 0) return 0;
            left -= d;
            uint8_t sig[2];
            long at = ftell(f);
            if (left > 2 && fread(sig, 1, 2, f) == 2 && sig[0] == 0xFF && sig[1] == 0xD8) {
                fseek(f, at, SEEK_SET);
                return left;
            }
            ESP_LOGI(TAG, "embedded picture is not a JPEG (PNG?), skipping");
        }
        pos += hdr + size;
    }
    return 0;
}

bool art_load_embedded(FILE *f, long id3_size, uint16_t *out, int size)
{
    if (id3_size <= 0) return false;
    long len = find_apic(f, id3_size);
    return len > 0 && art_decode_jpeg(f, len, out, size);
}

bool art_load_folder(const char *dir, uint16_t *out, int size, const char **src)
{
    static const char *names[] = { "cover.jpg", "folder.jpg", "front.jpg", "albumartsmall.jpg" };
    char path[320];
    for (int i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        FILE *g = fopen(path, "rb");
        if (!g) continue;
        fseek(g, 0, SEEK_END);
        long len = ftell(g);
        fseek(g, 0, SEEK_SET);
        bool ok = art_decode_jpeg(g, len, out, size);
        fclose(g);
        if (ok) {
            if (src) *src = names[i];
            return true;
        }
    }
    return false;
}

bool art_load(FILE *f, long id3_size, const char *dir, uint16_t *out, int size, const char **src)
{
    if (art_load_embedded(f, id3_size, out, size)) {
        if (src) *src = "embedded";
        return true;
    }
    if (art_load_folder(dir, out, size, src)) return true;
    if (src) *src = "none";
    return false;
}
