// Title / artist from ID3v2 tags (v2.2-v2.4), converted to UTF-8.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

// Reads from the start of `f`. Fills whatever it finds (empty string if not).
// *id3_size gets the whole tag length (0 if no tag). Returns true if a tag exists.
bool meta_read(FILE *f, char *title, size_t tlen, char *artist, size_t alen, long *id3_size);

// Splits "Artist, Collab - Track.mp3" into artist and title (no extension).
void meta_from_filename(const char *name, char *title, size_t tlen, char *artist, size_t alen);
