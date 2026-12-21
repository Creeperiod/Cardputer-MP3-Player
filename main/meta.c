#include "meta.h"
#include <string.h>
#include <stdint.h>

static uint32_t be32(const uint8_t *b) { return ((uint32_t)b[0] << 24) | (b[1] << 16) | (b[2] << 8) | b[3]; }
static uint32_t ss32(const uint8_t *b) { return ((b[0] & 0x7F) << 21) | ((b[1] & 0x7F) << 14) | ((b[2] & 0x7F) << 7) | (b[3] & 0x7F); }

static size_t put_utf8(char *o, size_t room, uint32_t cp)
{
    char t[4]; size_t n;
    if (cp < 0x80) { t[0] = cp; n = 1; }
    else if (cp < 0x800) { t[0] = 0xC0 | (cp >> 6); t[1] = 0x80 | (cp & 0x3F); n = 2; }
    else if (cp < 0x10000) { t[0] = 0xE0 | (cp >> 12); t[1] = 0x80 | ((cp >> 6) & 0x3F); t[2] = 0x80 | (cp & 0x3F); n = 3; }
    else { t[0] = 0xF0 | (cp >> 18); t[1] = 0x80 | ((cp >> 12) & 0x3F); t[2] = 0x80 | ((cp >> 6) & 0x3F); t[3] = 0x80 | (cp & 0x3F); n = 4; }
    if (n >= room) return 0;
    memcpy(o, t, n);
    return n;
}

// Decodes an ID3 text frame body. NUL separators (v2.4 multi-value) become ", ".
static void decode_text(const uint8_t *d, size_t len, char *out, size_t olen)
{
    size_t o = 0;
    out[0] = 0;
    if (len < 1 || olen < 2) return;
    int enc = d[0];
    d++; len--;
    bool be = (enc == 2);
    if (enc == 1 && len >= 2) {
        if (d[0] == 0xFF && d[1] == 0xFE) { be = false; d += 2; len -= 2; }
        else if (d[0] == 0xFE && d[1] == 0xFF) { be = true; d += 2; len -= 2; }
    }
    bool pending_sep = false;
    for (size_t i = 0; i < len;) {
        uint32_t cp;
        if (enc == 1 || enc == 2) {
            if (i + 1 >= len) break;
            cp = be ? (d[i] << 8 | d[i + 1]) : (d[i + 1] << 8 | d[i]);
            i += 2;
            if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < len) {
                uint32_t lo = be ? (d[i] << 8 | d[i + 1]) : (d[i + 1] << 8 | d[i]);
                i += 2;
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            if (cp == 0xFEFF) continue;       // BOM of a following value
        } else if (enc == 3) {
            // UTF-8: copy bytes through
            cp = d[i++];
            if (cp == 0) { pending_sep = o > 0; continue; }
            if (pending_sep) { if (o + 2 < olen) { out[o++] = ','; out[o++] = ' '; } pending_sep = false; }
            if (o + 1 < olen) out[o++] = (char)cp;
            continue;
        } else {
            cp = d[i++];                      // ISO-8859-1
        }
        if (cp == 0) { pending_sep = o > 0; continue; }
        if (pending_sep) { if (o + 2 < olen) { out[o++] = ','; out[o++] = ' '; } pending_sep = false; }
        o += put_utf8(out + o, olen - o, cp);
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = 0;
}

bool meta_read(FILE *f, char *title, size_t tlen, char *artist, size_t alen, long *id3_size)
{
    title[0] = artist[0] = 0;
    *id3_size = 0;
    uint8_t h[10];
    fseek(f, 0, SEEK_SET);
    if (fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3)) return false;
    int ver = h[3];
    long end = ss32(h + 6) + 10;
    *id3_size = end + ((h[5] & 0x10) ? 10 : 0);
    if (h[5] & 0x80) return true;             // unsynchronised: skip text
    long pos = 10;
    if ((h[5] & 0x40) && ver >= 3) {
        uint8_t e[4];
        if (fread(e, 1, 4, f) != 4) return true;
        pos += (ver == 4) ? ss32(e) : be32(e) + 4;
    }
    uint8_t buf[300];
    while (pos + 10 < end && (!title[0] || !artist[0])) {
        fseek(f, pos, SEEK_SET);
        uint8_t fh[10];
        long hdr = (ver == 2) ? 6 : 10;
        if (fread(fh, 1, hdr, f) != (size_t)hdr || fh[0] == 0) break;
        long size;
        bool is_title, is_artist;
        if (ver == 2) {
            size = (fh[3] << 16) | (fh[4] << 8) | fh[5];
            is_title = !memcmp(fh, "TT2", 3);
            is_artist = !memcmp(fh, "TP1", 3);
        } else {
            size = (ver == 4) ? ss32(fh + 4) : be32(fh + 4);
            is_title = !memcmp(fh, "TIT2", 4);
            is_artist = !memcmp(fh, "TPE1", 4);
            if (fh[9] & 0x0E) is_title = is_artist = false;   // compressed/encrypted/unsync frame
        }
        if (size <= 0 || pos + hdr + size > end) break;
        if (is_title || is_artist) {
            size_t n = size < (long)sizeof(buf) ? (size_t)size : sizeof(buf);
            if (fread(buf, 1, n, f) == n) {
                if (is_title) decode_text(buf, n, title, tlen);
                else decode_text(buf, n, artist, alen);
            }
        }
        pos += hdr + size;
    }
    return true;
}

void meta_from_filename(const char *name, char *title, size_t tlen, char *artist, size_t alen)
{
    char base[256];
    strlcpy(base, name, sizeof(base));
    char *dot = strrchr(base, '.');
    if (dot) *dot = 0;
    char *sep = strstr(base, " - ");
    if (sep) {
        *sep = 0;
        strlcpy(artist, base, alen);
        strlcpy(title, sep + 3, tlen);
    } else {
        artist[0] = 0;
        strlcpy(title, base, tlen);
    }
}
