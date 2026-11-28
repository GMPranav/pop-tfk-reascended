/* Audio remaster step (remaster.c): builds <game_dir>/data/audio_hd/waves.hd from the extracted sound_data.sdat. */
#ifndef PC_REMASTER_H
#define PC_REMASTER_H
#include <stdint.h>
#include <stddef.h>

/* 0 = ok. progress(done, total) is called after every wave; err receives a message on failure. */
int pc_remaster_audio(const char *game_dir, void (*progress)(int done, int total), char *err, size_t errsz);

/* waves.hd layout (little endian): "TFKH", u32 version, u32 count, u32 total_samples;
   count x { u32 crc, u32 offset (samples), u32 length (samples), u32 upsample factor };  then total_samples x int16.
   The crc is the CRC32 of the wave in the SDAT (12 byte SWAV header + data); the length is native total samples * factor. */
#define HD_MAGIC 0x484b4654u
/* Texture remaster step (texremaster.c): builds <game_dir>/data/textures_hd/tex.hd from the extracted 3D textures.
   Layout (little endian): u32 magic TEX_MAGIC, u32 version, u32 count, u32 file size; then count x TEnt (532 bytes: u32 crc of the raw texel bytes,
   u32 file offset of the pixels, u16 native w, u16 native h, u8 DS texture format, u8 scale, u8 flags (1 = RGBA else RGB), u8 pad,
   u16 palette length in bytes, u8 palette[512] = the palette the HD image was built from). Pixels are (w*scale) x (h*scale) x 3|4 bytes. */
int pc_remaster_textures(const char *game_dir, void (*progress)(int done, int total), char *err, size_t errsz);
#define TEX_MAGIC 0x54564b54u

/* 2D remaster step (remaster2d.c): decodes data/files/2d/bitmap and pre-fills the 2D block cache <game_dir>/data/hd2d/blocks_<N>x.hd (see upscale2d.c). N = render scale 2..4. */
int pc_remaster_2d(const char *game_dir, int N, void (*progress)(int done, int total), char *err, size_t errsz);
#endif
