/* DS texture memory: texel reads, the HD texture of a polygon, capture, the GPU texture cache and the materials. */
#include "gx_internal.h"

/* ---- textures ---- */
static uint8_t tex8(uint32_t a) {
    const uint8_t *b = pc_texture_bank[(a >> 17) & 3];
    return b ? b[a & 0x1ffff] : 0;
}
uint16_t tex16(uint32_t a) {
    return (uint16_t)(tex8(a) | (tex8(a + 1) << 8));
}
static uint16_t pal16t(uint32_t a) {
    a &= 0x1ffff;
    uint32_t slot = a >> 14;
    const uint8_t *b = 0;
    uint32_t o = a & 0x3fff;
    if (slot < 4 && pc_texpal_bank[0]) {
        b = pc_texpal_bank[0];
        o = a & 0xffff;
    } else {
        int idx = slot == 0 ? 1 : slot == 1 ? 2 : slot == 4 ? 3 : slot == 5 ? 4 : 0;
        if (idx)
            b = pc_texpal_bank[idx];
    }
    return b ? (uint16_t)(b[o] | (b[o + 1] << 8)) : 0;
}

/* returns 0xAAbbbbbgggggrrrrr style: bits 0-14 rgb555, bits 16-20 alpha (0..31) */
uint32_t texel(uint32_t tp, uint32_t pl, int ix, int iy) {
    int sw = 8 << ((tp >> 20) & 7), sh = 8 << ((tp >> 23) & 7), fmt = (tp >> 26) & 7;
    uint32_t base = (tp & 0xffff) * 8;
    if (tp & 0x10000) {
        if (tp & 0x40000) {
            int m = ix & (2 * sw - 1);
            ix = m >= sw ? 2 * sw - 1 - m : m;
        } else
            ix &= sw - 1;
    } else
        ix = ix < 0 ? 0 : ix >= sw ? sw - 1 : ix;
    if (tp & 0x20000) {
        if (tp & 0x80000) {
            int m = iy & (2 * sh - 1);
            iy = m >= sh ? 2 * sh - 1 - m : m;
        } else
            iy &= sh - 1;
    } else
        iy = iy < 0 ? 0 : iy >= sh ? sh - 1 : iy;
    uint32_t i = (uint32_t)(iy * sw + ix), idx, alpha = 31, col;
    switch (fmt) {
        case 1: {
            uint8_t b = tex8(base + i);
            idx = b & 31;
            alpha = (b >> 5) * 4 + (b >> 7);
            col = pal16t(pl * 16 + idx * 2);
            return (col & 0x7fff) | (alpha << 16);
        }
        case 2: {
            uint8_t b = tex8(base + (i >> 2));
            idx = (b >> ((i & 3) * 2)) & 3;
            col = pal16t(pl * 8 + idx * 2);
            return (col & 0x7fff) | ((idx == 0 && (tp & 0x20000000) ? 0u : 31u) << 16);
        }
        case 3: {
            uint8_t b = tex8(base + (i >> 1));
            idx = (i & 1) ? b >> 4 : b & 15;
            col = pal16t(pl * 16 + idx * 2);
            return (col & 0x7fff) | ((idx == 0 && (tp & 0x20000000) ? 0u : 31u) << 16);
        }
        case 4: {
            idx = tex8(base + i);
            col = pal16t(pl * 16 + idx * 2);
            return (col & 0x7fff) | ((idx == 0 && (tp & 0x20000000) ? 0u : 31u) << 16);
        }
        case 5: {
            int bx = ix >> 2, by = iy >> 2, bi = by * (sw >> 2) + bx;
            uint32_t da = base + bi * 4, row = tex8(da + (iy & 3));
            idx = (row >> ((ix & 3) * 2)) & 3;
            uint32_t ia = 0x20000 + ((da & 0x1ffff) >> 1) + (da >= 0x40000 ? 0x20000 : 0) + 0;
            ia = (da >= 0x40000 ? 0x60000 : 0x20000) + ((da & 0x1ffff) >> 1);
            uint16_t info = tex16(ia);
            uint32_t po = pl * 16 + (info & 0x3fff) * 4, md = info >> 14;
            uint16_t p0 = pal16t(po), p1 = pal16t(po + 2), p2 = pal16t(po + 4), p3 = pal16t(po + 6);
#define MIX(a, b, wa, wb)                                                                                                                  \
    ((((((a) & 31) * (wa) + ((b) & 31) * (wb)) / 8) & 31) | (((((a >> 5) & 31) * (wa) + ((b >> 5) & 31) * (wb)) / 8 & 31) << 5) |          \
     (((((a >> 10) & 31) * (wa) + ((b >> 10) & 31) * (wb)) / 8 & 31) << 10))
            switch (md) {
                case 0:
                    col = idx == 0 ? p0 : idx == 1 ? p1 : idx == 2 ? p2 : 0;
                    if (idx == 3)
                        alpha = 0;
                    break;
                case 1:
                    col = idx == 0 ? p0 : idx == 1 ? p1 : idx == 2 ? MIX(p0, p1, 4, 4) : 0;
                    if (idx == 3)
                        alpha = 0;
                    break;
                case 2: col = idx == 0 ? p0 : idx == 1 ? p1 : idx == 2 ? p2 : p3; break;
                default: col = idx == 0 ? p0 : idx == 1 ? p1 : idx == 2 ? MIX(p0, p1, 5, 3) : MIX(p0, p1, 3, 5); break;
            }
            return (col & 0x7fff) | (alpha << 16);
        }
        case 6: {
            uint8_t b = tex8(base + i);
            idx = b & 7;
            alpha = b >> 3;
            col = pal16t(pl * 16 + idx * 2);
            return (col & 0x7fff) | (alpha << 16);
        }
        case 7: col = tex16(base + i * 2); return (col & 0x7fff) | ((col & 0x8000) ? 31u << 16 : 0);
    }
    return 0x7fff | (31u << 16);
}

/* PC_CAPTURE=1 (or CaptureMisses=1): everything the neural bake does not cover yet is written to <game>/data/capture/ as it appears (tools/bake_captured.py
   upscales it and adds it to tex.hd / textures_hd/sprites): textures as <fmt>_<w>x<h>_<crc>_<palcrc>_<o>.png + .pal (the exact palette bytes, o = colour 0 opaque) */
int pc_capture(void) {
    static int on = -1;
    if (on < 0)
        on = pc_env->capture ? 1 : pc_cfg_int("CaptureMisses", 0);
    return on;
}
static void capture_texture(uint32_t tp, uint32_t pl, int fmt, int w, int h, uint32_t crc, const uint8_t *pal, int palbytes, int opaque0) {
    static uint64_t seen[2048];
    static int ns;
    uint32_t pc2 = 0xffffffffu;
    for (int i = 0; i < palbytes; i++)
        pc2 = dsp_crc_byte(pc2, pal[i]);
    pc2 = ~pc2;
    uint64_t k = ((uint64_t)crc << 32) | (pc2 ^ (opaque0 ? 0x5a5a5a5aull : 0));
    for (int i = 0; i < ns; i++)
        if (seen[i] == k)
            return;
    if (ns < 2048)
        seen[ns++] = k;
    char dir[700], path[800];
    snprintf(dir, sizeof dir, "%s/data/capture", pc_game_dir);
    _mkdir(dir);
    snprintf(dir, sizeof dir, "%s/data/capture/tex", pc_game_dir);
    _mkdir(dir);
    snprintf(path, sizeof path, "%s/%d_%dx%d_%08x_%08x_%d.png", dir, fmt, w, h, crc, pc2, opaque0);
    FILE *t = fopen(path, "rb");
    if (t) {
        fclose(t);
        return;
    }
    uint8_t *px = (uint8_t *)malloc((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t t2 = texel(tp, pl, x, y);
            uint8_t *q = px + ((size_t)y * w + x) * 4;
            q[0] = (uint8_t)((t2 & 31) * 255 / 31);
            q[1] = (uint8_t)(((t2 >> 5) & 31) * 255 / 31);
            q[2] = (uint8_t)(((t2 >> 10) & 31) * 255 / 31);
            q[3] = (uint8_t)(((t2 >> 16) & 31) * 255 / 31);
        }
    pc_png_write_rgba(path, px, w, h);
    free(px);
    snprintf(path, sizeof path, "%s/%d_%dx%d_%08x_%08x_%d.pal", dir, fmt, w, h, crc, pc2, opaque0);
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(pal, 1, (size_t)palbytes, f);
        fclose(f);
    }
    fprintf(stderr, "[capture] texture %s\n", path);
}

/* the HD version of the texture a polygon uses (0 = none): key = CRC of the texel bytes, palette compared by content */
const HdTex *hd_for(uint32_t tp, uint32_t pl) {
    static struct {
        uint32_t tp, pl;
        unsigned stamp;
        const HdTex *hd;
    } cache[1024];
    static unsigned stamp;
    int fmt = (tp >> 26) & 7, w = 8 << ((tp >> 20) & 7), h = 8 << ((tp >> 23) & 7);
    if (fmt == 0 || fmt == 5)
        return 0;                                                           /* (direct colour, fmt 7, is supported: the gems of the map) */
    int opaque0 = (fmt == 2 || fmt == 3 || fmt == 4) && !(tp & 0x20000000); /* colour 0 opaque: only HD images without alpha fit */
    if (0) {
        if (pc_env->trace_hdmiss) {
            static uint32_t seen[512];
            static int ns;
            int dup = 0;
            for (int i = 0; i < ns; i++)
                if (seen[i] == tp)
                    dup = 1;
            if (!dup && ns < 512) {
                seen[ns++] = tp;
                fprintf(stderr, "[hdskip] fmt %d %dx%d tex %08x (colour 0 opaque)\n", fmt, w, h, tp);
            }
        }
        return 0;
    } /* HD alpha assumes colour 0 is transparent */
    if (pc_frame != stamp) {
        stamp = pc_frame;
        memset(cache, 0, sizeof cache);
    }
    uint32_t key = tp, slot = (key * 2654435761u ^ pl * 40503u) >> 22;
    if (cache[slot].stamp == stamp + 1 && cache[slot].tp == key && cache[slot].pl == pl)
        return cache[slot].hd;
    int bpt = fmt == 2 ? 2 : fmt == 3 ? 4 : fmt == 7 ? 16 : 8;
    uint32_t base = (tp & 0xffff) * 8, rawn = (uint32_t)w * h * bpt / 8, crc = 0xffffffffu;
    for (uint32_t i = 0; i < rawn; i++)
        crc = dsp_crc_byte(crc, tex8(base + i));
    crc = ~crc;
    int npal = fmt == 7 ? 0 : fmt == 2 ? 4 : fmt == 3 ? 16 : fmt == 4 ? 256 : fmt == 1 ? 32 : 8;
    uint8_t pal[512];
    uint32_t pb = fmt == 2 ? pl * 8 : pl * 16;
    for (int i = 0; i < npal; i++) {
        uint16_t c = pal16t(pb + i * 2);
        pal[i * 2] = (uint8_t)c;
        pal[i * 2 + 1] = (uint8_t)(c >> 8);
    }
    const HdTex *hd = pc_texhd_find(crc, fmt, w, h, pal, npal * 2, opaque0);
    if (!hd && pc_capture())
        capture_texture(tp, pl, fmt, w, h, crc, pal, npal * 2, opaque0);
    if (!hd && pc_env->trace_hdmiss) {
        static uint32_t seen[512][2];
        static int ns;
        int dup = 0;
        for (int i = 0; i < ns; i++)
            if (seen[i][0] == crc && seen[i][1] == pl)
                dup = 1;
        if (!dup && ns < 512) {
            seen[ns][0] = crc;
            seen[ns][1] = pl;
            ns++;
            fprintf(stderr, "[hdmiss] f%u fmt %d %dx%d crc %08x pltt %x tex %08x\n", pc_frame, fmt, w, h, crc, pl, tp);
        }
    }
    cache[slot].tp = key;
    cache[slot].pl = pl;
    cache[slot].stamp = stamp + 1;
    cache[slot].hd = hd;
    return hd;
}

/* ---- GPU back end (glr.c): the polygons assembled above are drawn by OpenGL instead of the banded software rasterizer ---- */
static uint64_t fnv64(const void *d, size_t n, uint64_t h) {
    const uint8_t *p = (const uint8_t *)d;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        h = (h ^ w) * 0x100000001B3ull;
        h ^= h >> 29;
    }
    for (; i < n; i++)
        h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}
static void vram_read(uint32_t a, uint32_t n, uint8_t *dst) {
    while (n) {
        const uint8_t *b = pc_texture_bank[(a >> 17) & 3];
        uint32_t off = a & 0x1ffff, k = 0x20000 - off;
        if (k > n)
            k = n;
        if (b)
            memcpy(dst, b + off, k);
        else
            memset(dst, 0, k);
        a += k;
        dst += k;
        n -= k;
    }
}
GlTexSlot gl_tcache[1024];
/* texture id (glr.c table) of the texture a polygon uses: the HD version when there is one, else the DS texture decoded to RGBA, keyed by a hash of its texel bytes and palette */
int gl_texture_for(const Poly *p) {
    uint32_t tp = p->tex, pl = p->pltt;
    int fmt = (tp >> 26) & 7, w = 8 << ((tp >> 20) & 7), h = 8 << ((tp >> 23) & 7);
    if (p->hd) {
        uint64_t key = (uint64_t)(uintptr_t)p->hd ^ 0x5bd1e9955bd1e995ull;
        int id = glr_tex_find(key);
        return id >= 0 ? id : glr_tex_add_hd(key, p->hd);
    }
    uint32_t slot = (tp * 2654435761u ^ pl * 40503u) >> 22;
    if (gl_tcache[slot].id > 0 && gl_tcache[slot].tp == tp && gl_tcache[slot].pl == pl)
        return gl_tcache[slot].id - 1;
    static uint8_t buf[0x20000 + 0x8000];
    static uint8_t palbuf[0x8000];
    uint32_t base = (tp & 0xffff) * 8, nt = fmt == 1 || fmt == 4 || fmt == 6 ? (uint32_t)w * h
                                            : fmt == 2                       ? (uint32_t)w * h / 4
                                            : fmt == 3                       ? (uint32_t)w * h / 2
                                            : fmt == 5                       ? (uint32_t)w * h / 4
                                                                             : (uint32_t)w * h * 2;
    uint64_t key = 0xcbf29ce484222325ull;
    for (uint32_t off = 0; off < nt; off += sizeof buf) {
        uint32_t k = nt - off < sizeof buf ? nt - off : (uint32_t)sizeof buf;
        vram_read(base + off, k, buf);
        key = fnv64(buf, k, key);
    }
    if (fmt == 5) {
        uint32_t ia = (base >= 0x40000 ? 0x60000 : 0x20000) + ((base & 0x1ffff) >> 1);
        vram_read(ia, (uint32_t)w * h / 8, buf);
        key = fnv64(buf, (uint32_t)w * h / 8, key);
    }
    uint32_t pb = fmt == 2 ? pl * 8 : pl * 16, npb = fmt == 1   ? 64
                                                     : fmt == 2 ? 8
                                                     : fmt == 3 ? 32
                                                     : fmt == 4 ? 512
                                                     : fmt == 6 ? 16
                                                     : fmt == 5 ? 0x8000
                                                                : 0;
    for (uint32_t i = 0; i < npb; i += 2) {
        uint16_t c = pal16t(pb + i);
        palbuf[i] = (uint8_t)c;
        palbuf[i + 1] = (uint8_t)(c >> 8);
    }
    key = fnv64(palbuf, npb, key);
    key = fnv64(&tp, 4, key ^ ((uint64_t)fmt << 56) ^ ((uint64_t)w << 40) ^ ((uint64_t)h << 20)) & 0x7fffffffffffffffull;
    key ^= (uint64_t)(tp & 0x20000000) << 20;
    int id = glr_tex_find(key);
    if (id < 0) {
        uint8_t *px = (uint8_t *)malloc((size_t)w * h * 4);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                uint32_t t = texel(tp, pl, x, y);
                uint8_t *q = px + ((size_t)y * w + x) * 4;
                q[0] = (uint8_t)((t & 31) * 255 / 31);
                q[1] = (uint8_t)(((t >> 5) & 31) * 255 / 31);
                q[2] = (uint8_t)(((t >> 10) & 31) * 255 / 31);
                q[3] = (uint8_t)(((t >> 16) & 31) * 255 / 31);
            }
        id = glr_tex_add(key, w, h, px);
        free(px);
    }
    gl_tcache[slot].tp = tp;
    gl_tcache[slot].pl = pl;
    gl_tcache[slot].id = id + 1;
    return id;
}

/* Materials: textures whose look comes from highlights painted into the texels (the glass discs of the map nodes). Keyed by the CRC32 of the texel bytes (the key of tex.hd). */
/* emit > 0: self-lit (flames): full texture colour, no scene shading */ /* light > 0: a glow texture (a torch halo): not drawn as is, it becomes a flickering halo and a point light of that strength; light < 0: a light source that is drawn as usual (a flame) */
static GlMat gl_mats[256];
static int gl_nmats = -1;
static void gl_mats_load(void) {
    gl_nmats = 0;
    gl_mats[gl_nmats].crc = 0x548f144c;
    gl_mats[gl_nmats].deshine = 0.9f;
    gl_mats[gl_nmats].spec = 0.8f;
    gl_nmats++; /* built in: the glass discs of the map nodes */
    gl_mats[gl_nmats].crc = 0x2a52dfaf;
    gl_mats[gl_nmats].deshine = 0.0f;
    gl_mats[gl_nmats].spec = 1.4f;
    gl_nmats++; /* built in: the map gems (the sparkle map on the gem body: a real reflection instead) */
    gl_mats[gl_nmats].crc = 0x65852b4f;
    gl_mats[gl_nmats].hide = pc_env->gemglow ? 0 : 1;
    gl_nmats++; /* built in: the green / red node discs */
    gl_mats[gl_nmats].crc = 0xe03ecd64;
    gl_mats[gl_nmats].hide = 1;
    gl_nmats++; /* built in: the glow the prince leaves on the ground after an action (not drawn) */
    if (pc_env->testglow) {
        gl_mats[gl_nmats].crc = (uint32_t)strtoul(pc_env->testglow, 0, 16);
        gl_mats[gl_nmats].light = 1.5f;
        gl_nmats++;
    } /* debug: treat this texture crc as a glow */
    char path[512];
    snprintf(path, sizeof path, "%s/data/materials.txt", pc_game_dir);
    FILE *f = fopen(
        path,
        "r"); /* lines: crc(hex) deshine spec hide light emit blue   ( # comments ); blue 1: only for polygons tinted blue (the outline of interactable objects), 2: and its aura casts no light */
    if (f) {
        char ln[256];
        while (fgets(ln, sizeof ln, f) && gl_nmats < 256) {
            unsigned c;
            float d, sp, lg = 0, em = 0;
            int hd = 0, bl = 0;
            if (ln[0] != '#' && sscanf(ln, "%x %f %f %d %f %f %d", &c, &d, &sp, &hd, &lg, &em, &bl) >= 3) {
                gl_mats[gl_nmats].crc = c;
                gl_mats[gl_nmats].deshine = d;
                gl_mats[gl_nmats].spec = sp;
                gl_mats[gl_nmats].hide = hd;
                gl_mats[gl_nmats].light = lg;
                gl_mats[gl_nmats].emit = em;
                gl_mats[gl_nmats].blue = bl;
                gl_nmats++;
            }
        }
        fclose(f);
    }
}
/* A texture without an entry in data/materials.txt (an entry "crc 0 0" says: looked at, plain): written once as <crc>_<fmt>_<w>x<h>_<pltt>.png to data/capture/surface/
   while CaptureMisses is on (PC_SURVEY=dir: every texture, to that directory), so playing through the game collects the surfaces that still need a material. */
static void log_surface(uint32_t tp, uint32_t pl, int fmt, uint32_t crc) {
    static uint64_t seen[2048];
    static int ns;
    const char *all = pc_env->survey;
    if (!all && !pc_capture())
        return;
    uint64_t k = ((uint64_t)crc << 32) | pl;
    for (int i = 0; i < ns; i++)
        if (seen[i] == k)
            return;
    if (ns >= 2048)
        return;
    seen[ns++] = k;
    int w = 8 << ((tp >> 20) & 7), h = 8 << ((tp >> 23) & 7);
    char dir[700], path[800];
    if (all)
        snprintf(dir, sizeof dir, "%s", all);
    else {
        snprintf(dir, sizeof dir, "%s/data/capture", pc_game_dir);
        _mkdir(dir);
        snprintf(dir, sizeof dir, "%s/data/capture/surface", pc_game_dir);
    }
    _mkdir(dir);
    snprintf(path, sizeof path, "%s/%08x_%d_%dx%d_%x.png", dir, crc, fmt, w, h, pl);
    FILE *t = fopen(path, "rb");
    if (t) {
        fclose(t);
        return;
    }
    uint8_t *px = (uint8_t *)malloc((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t t2 = texel(tp, pl, x, y);
            uint8_t *q = px + ((size_t)y * w + x) * 4;
            q[0] = (uint8_t)((t2 & 31) * 255 / 31);
            q[1] = (uint8_t)(((t2 >> 5) & 31) * 255 / 31);
            q[2] = (uint8_t)(((t2 >> 10) & 31) * 255 / 31);
            q[3] = (uint8_t)(((t2 >> 16) & 31) * 255 / 31);
        }
    pc_png_write_rgba(path, px, w, h);
    free(px);
}
static uint32_t gl_crc_tp[256], gl_crc_pl[256], gl_crc_v[256], gl_crc_ok[256];
uint32_t gl_poly_crc(const Poly *p, int *ok) {
    int fmt = (p->tex >> 26) & 7;
    *ok = 0;
    if (fmt == 0 || fmt == 5 || (fmt != 1 && fmt != 6 && !p->hd))
        return 0; /* any textured polygon whose texture has an HD version (or is A3I5 / A5I3: the crc is of its texels) */
    uint32_t crc;
    *ok = 1;
    if (p->hd)
        return p->hd->crc;
    uint32_t slot = (p->tex * 2654435761u ^ p->pltt * 40503u) >> 24;
    if (gl_crc_ok[slot] == (unsigned)pc_frame + 1 && gl_crc_tp[slot] == p->tex && gl_crc_pl[slot] == p->pltt)
        return gl_crc_v[slot];
    int w = 8 << ((p->tex >> 20) & 7), h = 8 << ((p->tex >> 23) & 7);
    uint32_t base = (p->tex & 0xffff) * 8;
    crc = 0xffffffffu;
    for (int i = 0; i < w * h; i++)
        crc = dsp_crc_byte(crc, tex8(base + i));
    crc = ~crc;
    gl_crc_ok[slot] = (unsigned)pc_frame + 1;
    gl_crc_tp[slot] = p->tex;
    gl_crc_pl[slot] = p->pltt;
    gl_crc_v[slot] = crc;
    return crc;
}
const GlMat *gl_material_for(const Poly *p) {
    if (gl_nmats < 0)
        gl_mats_load();
    int fmt = (p->tex >> 26) & 7, ok;
    uint32_t crc = gl_poly_crc(p, &ok);
    if (!ok)
        return 0;
    if (pc_env->trace_material) {
        static uint32_t seen[64];
        static int ns;
        int dup = 0;
        for (int i = 0; i < ns; i++)
            if (seen[i] == crc)
                dup = 1;
        if (!dup && ns < 64) {
            seen[ns++] = crc;
            fprintf(stderr, "[material] fmt1 texture tex=%08x pltt=%x crc=%08x\n", p->tex, p->pltt, crc);
        }
    }
    for (int i = 0; i < gl_nmats; i++)
        if (gl_mats[i].crc == crc)
            return &gl_mats[i];
    log_surface(p->tex, p->pltt, fmt, crc);
    return 0;
}
