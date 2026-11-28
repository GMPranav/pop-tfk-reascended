#ifndef PC_SPRITE_OVERRIDE_H
#define PC_SPRITE_OVERRIDE_H

#include <stdint.h>

/* Checks if an HD replacement sprite exists for this content hash.
   If found, rescales it to (tw x th) ARGB pixels and returns 1.
   If not found, returns 0. */
int pc_sprite_override_get(uint64_t hash, int tw, int th, uint32_t *dst);

/* Dumps the sprite as a PNG if PC_DUMP_SPRITES environment variable is set */
void pc_sprite_dump_if_enabled(uint64_t hash, const uint32_t *src, int w, int h);

/* writes straight RGBA8 as a PNG (capture of the images the neural bake still lacks) */
void pc_sprite_capture(uint64_t hash, const uint32_t *src, int w, int h);
int pc_png_write_rgba(const char *path, const uint8_t *rgba, int w, int h);

#endif
