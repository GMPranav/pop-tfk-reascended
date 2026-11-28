/* Asset extraction from the original .nds (shared by the game and the launcher; no dependency on the rest of the port).
   Output layout and details: see romfs.c. */
#include "extract.h"
#include "pc_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#define MKDIR(p) mkdir(p, 0777)
#endif

void (*pc_extract_progress)(uint32_t done, uint32_t total);
char pc_extract_error[256];
static int fail(const char *msg) {
    snprintf(pc_extract_error, sizeof pc_extract_error, "%s", msg);
    fprintf(stderr, "%s\n", msg);
    return 1;
}

static void mkdirs(const char *path) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++)
        if (*p == '/' || *p == '\\') {
            char c = *p;
            *p = 0;
            MKDIR(tmp);
            *p = c;
        }
    MKDIR(tmp);
}
static int write_file(const char *path, const uint8_t *data, uint32_t n) {
    char dir[1100];
    snprintf(dir, sizeof dir, "%s", path);
    char *s = strrchr(dir, '/');
    if (s) {
        *s = 0;
        mkdirs(dir);
    }
    FILE *f = fopen(path, "wb");
    if (!f)
        return 0;
    fwrite(data, 1, n, f);
    fclose(f);
    return 1;
}

/* Backward-LZ (BLZ) as used for the ARM9 binary and overlays. Returns the decompressed buffer (malloc) or 0. */
uint8_t *pc_blz_decompress(const uint8_t *pak, uint32_t pak_len, uint32_t *out_len) {
    if (pak_len < 8)
        return 0;
    uint32_t inc = pc_le32(pak + pak_len - 4), hdr = pak[pak_len - 5], enc = pc_le32(pak + pak_len - 8) & 0xffffff;
    if (enc > pak_len || hdr > pak_len)
        return 0;
    uint32_t dec_len = pak_len + inc, stop = pak_len - enc;
    uint8_t *raw = malloc(dec_len);
    memcpy(raw, pak, stop);
    uint32_t p = pak_len - hdr, r = dec_len;
    unsigned flags = 0, mask = 0;
    while (r > stop) {
        mask >>= 1;
        if (!mask) {
            if (p <= stop)
                break;
            flags = pak[--p];
            mask = 0x80;
        }
        if (!(flags & mask)) {
            if (p <= stop)
                break;
            raw[--r] = pak[--p];
        } else {
            if (p < stop + 2)
                break;
            unsigned b1 = pak[--p], b0 = pak[--p];
            unsigned pos = (((b1 << 8) | b0) & 0xfff) + 3, len = (b1 >> 4) + 3;
            while (len-- && r > stop) {
                r--;
                raw[r] = raw[r + pos];
            }
        }
    }
    *out_len = dec_len;
    return raw;
}

/* ---- extraction ---- */
static void walk_fnt(const uint8_t *fnt, uint32_t fnt_size, uint32_t dir_id, const char *path, char **names) {
    uint32_t e = 8 * (dir_id & 0xfff);
    if (e + 8 > fnt_size)
        return;
    uint32_t sub = pc_le32(fnt + e), fid = fnt[e + 4] | (fnt[e + 5] << 8), p = sub;
    for (;;) {
        if (p >= fnt_size)
            return;
        unsigned l = fnt[p++];
        if (!l)
            return;
        int is_dir = l & 0x80;
        l &= 0x7f;
        char nm[256];
        memcpy(nm, fnt + p, l);
        nm[l] = 0;
        p += l;
        char full[1024];
        snprintf(full, sizeof full, "%s%s", path, nm);
        if (is_dir) {
            uint32_t cid = fnt[p] | (fnt[p + 1] << 8);
            p += 2;
            strncat(full, "/", sizeof full - strlen(full) - 1);
            walk_fnt(fnt, fnt_size, cid, full, names);
        } else
            names[fid++] = strdup(full);
    }
}

int pc_extract_rom(const char *rom_path, const char *game_dir) {
    size_t file_size = 0;
    uint8_t *rom = pc_slurp(rom_path, &file_size);
    uint32_t rsz = (uint32_t)file_size;
    if (!rom || rsz < 0x4000)
        return fail("Cannot read the ROM file.");
    char dir[1100], path[1200];
    snprintf(dir, sizeof dir, "%s/data", game_dir);
    mkdirs(dir);
    if (memcmp(rom + 12, "CP5E", 4))
        return fail("Unsupported ROM: this port needs the USA release of Prince of Persia: The Fallen King (game code CP5E).");
    uint32_t a9o = pc_le32(rom + 0x20), a9s = pc_le32(rom + 0x2c);
    if (a9o + a9s > rsz)
        return fail("This does not look like a valid Nintendo DS ROM (bad ARM9 range).");
    /* module parameters: find the pair of nitro magic words (0xDEC00621, 0x2106C0DE) at +0x1c / +0x20 */
    uint32_t mp = 0;
    int found = 0;
    for (uint32_t o = 0; o + 36 <= a9s; o += 4)
        if (pc_le32(rom + a9o + o + 28) == 0xdec00621u && pc_le32(rom + a9o + o + 32) == 0x2106c0deu) {
            mp = o;
            found = 1;
            break;
        }
    if (!found)
        return fail("ARM9 module parameters not found: this is not the expected game ROM.");
    const uint8_t *m = rom + a9o + mp;
    uint32_t al_s = pc_le32(m), al_e = pc_le32(m + 4), al_start = pc_le32(m + 8), cend = pc_le32(m + 20);
    uint8_t *full;
    uint32_t full_len;
    if (cend) {
        full = pc_blz_decompress(rom + a9o, cend - 0x02000000u, &full_len);
        if (!full)
            return fail("ARM9 decompression failed.");
    } else {
        full = malloc(a9s);
        memcpy(full, rom + a9o, a9s);
        full_len = a9s;
    }
    if (cend)
        pc_wr32le(full + mp + 20,
                  0); /* the image is decompressed now: clear compressed_static_end, or crt0 would try to decompress it again */
    uint32_t main_len = al_start - 0x02000000u;
    snprintf(path, sizeof path, "%s/data/arm9.bin", game_dir);
    write_file(path, full, main_len);
    uint32_t p = main_len;
    for (uint32_t e = al_s - 0x02000000u; e < al_e - 0x02000000u; e += 12) {
        uint32_t addr = pc_le32(full + e), size = pc_le32(full + e + 4);
        if (p + size > full_len)
            break;
        snprintf(path, sizeof path, "%s/data/%s.bin", game_dir, addr < 0x02000000u ? "itcm" : "dtcm");
        write_file(path, full + p, size);
        p += size;
    }
    free(full);
    snprintf(path, sizeof path, "%s/data/header.bin", game_dir);
    write_file(path, rom, 0x200);
    uint32_t banner = pc_le32(rom + 0x68);
    if (banner && banner + 0xa00 <= rsz) {
        snprintf(path, sizeof path, "%s/data/banner.bin", game_dir);
        write_file(path, rom + banner, 0xa00);
    }
    uint32_t fnt_o = pc_le32(rom + 0x40), fnt_s = pc_le32(rom + 0x44), fat_o = pc_le32(rom + 0x48), fat_s = pc_le32(rom + 0x4c),
             y9_o = pc_le32(rom + 0x50), y9_s = pc_le32(rom + 0x54);
    snprintf(path, sizeof path, "%s/data/fnt.bin", game_dir);
    write_file(path, rom + fnt_o, fnt_s);
    snprintf(path, sizeof path, "%s/data/y9.bin", game_dir);
    write_file(path, rom + y9_o, y9_s);
    uint32_t nfiles = fat_s / 8;
    char **names = calloc(nfiles, sizeof(char *));
    walk_fnt(rom + fnt_o, fnt_s, 0xf000, "", names);
    for (uint32_t i = 0; i < y9_s / 32; i++) {
        uint32_t fid = pc_le32(rom + y9_o + 32 * i + 24);
        if (fid < nfiles && !names[fid]) {
            char nm[64];
            snprintf(nm, sizeof nm, "overlays/ov%03u.bin", i);
            names[fid] = strdup(nm);
        }
    }
    snprintf(path, sizeof path, "%s/data/manifest.txt", game_dir);
    FILE *mf = fopen(path, "wb");
    if (!mf) {
        snprintf(pc_extract_error, sizeof pc_extract_error, "Cannot write %s (is the folder writable?)", path);
        return 1;
    }
    uint32_t written = 0;
    for (uint32_t i = 0; i < nfiles; i++) {
        uint32_t st = pc_le32(rom + fat_o + 8 * i), en = pc_le32(rom + fat_o + 8 * i + 4);
        char rel[1100];
        if (names[i])
            snprintf(rel, sizeof rel, "%s%s", strncmp(names[i], "overlays/", 9) ? "files/" : "", names[i]);
        else
            snprintf(rel, sizeof rel, "files/_unnamed/%04u.bin", i);
        if (en >= st && en <= rsz) {
            snprintf(path, sizeof path, "%s/data/%s", game_dir, rel);
            write_file(path, rom + st, en - st);
            written++;
        }
        fprintf(mf, "%u\t%s\n", i, rel);
        if (pc_extract_progress && (i & 31) == 0)
            pc_extract_progress(i, nfiles);
    }
    fclose(mf);
    fprintf(stderr, "[extract] wrote %u files to %s/data\n", written, game_dir);
    free(rom);
    return 0;
}
