/* ROM asset extraction (extract.c). */
#ifndef PC_EXTRACT_H
#define PC_EXTRACT_H
#include <stdint.h>
uint8_t *pc_blz_decompress(const uint8_t *pak, uint32_t pak_len, uint32_t *out_len); /* backward LZ (ARM9 / overlays); malloc'd result */
int pc_extract_rom(const char *rom_path, const char *game_dir);                      /* unpack the .nds into <game_dir>/data; 0 = ok */
extern void (*pc_extract_progress)(uint32_t done, uint32_t total);                   /* optional: called after every extracted file */
extern char pc_extract_error[256];                                                   /* message of the last failure */
#endif
