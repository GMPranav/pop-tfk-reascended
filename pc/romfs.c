/* Game data: extraction from the original .nds and the virtual game card.
   The port never needs the .nds at run time. `TFK_PC.exe --extract <rom.nds>` unpacks what the game uses into game/data/:
     arm9.bin itcm.bin dtcm.bin   the ARM9 program (BLZ-decompressed; the 2 KB secure area stays as in the ROM, it is never executed here)
     header.bin banner.bin        cartridge header and banner
     y9.bin fnt.bin               ARM9 overlay table, NitroFS name table
     overlays/ovNNN.bin           overlay files exactly as stored in the ROM (the game decompresses them itself)
     files/<path>                 every NitroFS file (textures, models, sounds, localization, ...) as a loose file you can edit
     manifest.txt                 "<fat id>\t<relative path>" for every file
   At start-up pc_romfs_load() reads game/data/ and assembles the card image in memory (header, tables, files in id order, FAT rebuilt),
   so replacing a file with one of a different size works. card.c serves the game's card reads from that image. */
#include "pc.h"
#include "pc_util.h"
#include "extract.h"
#include <stdlib.h>
#include <string.h>

char pc_game_dir[1024] = ".";
uint32_t pc_sdat_rom_start = 0, pc_sdat_rom_size = 0;
static uint32_t pc_sdat_rom_id = 0xffffffffu;

/* ---- virtual game card ---- */

int pc_romfs_load(const char *game_dir) {
    char path[1200];
    size_t n;
#define LOAD(var, name)                                                                                                                    \
    snprintf(path, sizeof path, "%s/data/%s", game_dir, name);                                                                             \
    uint8_t *var = pc_slurp(path, &n);                                                                                                     \
    uint32_t var##_n = n;                                                                                                                  \
    if (!var)                                                                                                                              \
    return 0
    LOAD(header, "header.bin");
    LOAD(fnt, "fnt.bin");
    LOAD(y9, "y9.bin");
    snprintf(path, sizeof path, "%s/data/banner.bin", game_dir);
    size_t banner_n = 0;
    uint8_t *banner = pc_slurp(path, &banner_n);
    snprintf(path, sizeof path, "%s/data/manifest.txt", game_dir);
    size_t man_n;
    uint8_t *man = pc_slurp(path, &man_n);
    if (!man)
        return 0;
    uint32_t nfiles = 0;
    for (uint32_t i = 0; i < man_n; i++)
        if (man[i] == '\n')
            nfiles++;
    uint8_t **fd = calloc(nfiles, sizeof(uint8_t *));
    uint32_t *fn = calloc(nfiles, 4);
    char *s = (char *)man;
    uint32_t total = 0x4000 + ((y9_n + 511) & ~511u) + ((fnt_n + 511) & ~511u) + ((nfiles * 8 + 511) & ~511u) + 0x1000;
    for (uint32_t li = 0; li < nfiles; li++) {
        char *e = strchr(s, '\n');
        if (!e)
            break;
        *e = 0;
        char *tab = strchr(s, '\t');
        uint32_t id = (uint32_t)atoi(s);
        if (tab && id < nfiles) {
            char *rel = tab + 1;
            size_t l = strlen(rel);
            if (l && rel[l - 1] == '\r')
                rel[l - 1] = 0;
            if (strstr(rel, "sound_data.sdat"))
                pc_sdat_rom_id = id;
            snprintf(path, sizeof path, "%s/data/%s", game_dir, rel);
            size_t len = 0;
            fd[id] = pc_slurp(path, &len);
            fn[id] = (uint32_t)len;
            total += (fn[id] + 511) & ~511u;
        }
        s = e + 1;
    }
    uint8_t *img = calloc(1, total);
    uint32_t pos = 0x4000;
    memcpy(img, header, header_n < 0x200 ? header_n : 0x200);
    uint32_t y9_o = pos;
    memcpy(img + pos, y9, y9_n);
    pos += (y9_n + 511) & ~511u;
    uint32_t fnt_o = pos;
    memcpy(img + pos, fnt, fnt_n);
    pos += (fnt_n + 511) & ~511u;
    uint32_t fat_o = pos;
    pos += (nfiles * 8 + 511) & ~511u;
    uint32_t ban_o = pos;
    if (banner)
        memcpy(img + pos, banner, banner_n);
    pos += 0x1000;
    for (uint32_t i = 0; i < nfiles; i++) {
        if (i == pc_sdat_rom_id) {
            pc_sdat_rom_start = pos;
            pc_sdat_rom_size = fn[i];
        }
        if (fd[i])
            memcpy(img + pos, fd[i], fn[i]);
        pc_wr32le(img + fat_o + 8 * i, pos);
        pc_wr32le(img + fat_o + 8 * i + 4, pos + fn[i]);
        pos += (fn[i] + 511) & ~511u;
    }
    pc_wr32le(img + 0x40, fnt_o);
    pc_wr32le(img + 0x44, fnt_n);
    pc_wr32le(img + 0x48, fat_o);
    pc_wr32le(img + 0x4c, nfiles * 8);
    pc_wr32le(img + 0x50, y9_o);
    pc_wr32le(img + 0x54, y9_n);
    pc_wr32le(img + 0x68, banner ? ban_o : 0);
    pc_wr32le(img + 0x80, pos);
    pc_rom = img;
    pc_rom_size = pos;
    /* decompressed images of the lifted overlays (what sits in RAM once the game has loaded and decompressed them) */
    for (int i = 0; i < 4; i++) {
        uint32_t fid = pc_le32(y9 + 32 * i + 24), comp = pc_le32(y9 + 32 * i + 28);
        if (fid >= nfiles || !fd[fid])
            return 0;
        if (comp >> 24 & 1)
            pc_ov_image[i] = pc_blz_decompress(fd[fid], comp & 0xffffff, &pc_ov_size[i]);
        else {
            pc_ov_image[i] = fd[fid];
            pc_ov_size[i] = fn[fid];
        }
        if (!pc_ov_image[i])
            return 0;
    }
    return 1;
}
