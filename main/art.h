// Album art thumbnail: embedded ID3v2 APIC/PIC picture (JPEG), or
// cover.jpg / folder.jpg / front.jpg in the track's folder.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define ART_SIZE 64   // thumbnail is ART_SIZE x ART_SIZE RGB565

void art_init(void);

// All decoders write a size x size RGB565 thumbnail (centre-cropped square).
// `f` is the open MP3 file (its position is changed), `id3_size` the ID3v2
// tag length (0 if none). `src` (may be NULL) says where the picture came from.
bool art_load(FILE *f, long id3_size, const char *dir, uint16_t *out, int size, const char **src);
bool art_load_embedded(FILE *f, long id3_size, uint16_t *out, int size);
bool art_load_folder(const char *dir, uint16_t *out, int size, const char **src);
bool art_decode_jpeg(FILE *f, long len, uint16_t *out, int size);
