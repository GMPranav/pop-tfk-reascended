/* Menu text recovery (textrun.c): the game draws its text with the 3 level pixel fonts of data/files/font and slices the words into OAM sprites.
   A run of neighbouring sprite images is decoded back into glyphs (exact template matching against the font tables) and redrawn at the output
   resolution with the original typeface (Tahoma / Times New Roman Bold through GDI) as fill + outline in the sprite's own two colours. */
#ifndef PC_TEXTRUN_H
#define PC_TEXTRUN_H
#include <stdint.h>
/* spr[i]: bw[i] x bh ARGB (alpha 0 = transparent) of the i-th sprite of a run, left to right, contiguous. On success returns 1 and out[i] points to the
   (bw[i] * N) x (bh * N) replacement image, valid at least until the next pc_textrun_begin(). */
void pc_textrun_begin(void); /* starts a batch: pictures handed out within one batch are not evicted by later calls of the same batch */
int pc_textrun_get(const uint32_t *const *spr, const int *bw, int count, int bh, int N, const uint32_t **out);
#endif
