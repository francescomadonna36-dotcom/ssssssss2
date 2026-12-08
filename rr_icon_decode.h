#pragma once
#define ICON_W 72
#define ICON_H 42
/* Decodes the packed PNG for `key` once into a 72x42 RGBA buffer, keeping the
 * aspect ratio and the exact source colours. Returns 1 when ready. */
int rr_icon_get(const char* key, const unsigned char** px);