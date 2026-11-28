/* Diagnostics of the compositor: traces of the frame's shape and the layout, dumps of the screens and the main RAM, and the
   labels drawn on the arena's screens. All but the overlay need pc_diag(). */
#include "gfx_internal.h"
#include <direct.h>

void trace_frame(const GfxFrame *f) {
    int N = f->N;
    int ow = f->ow;
    int widecfg = f->widecfg;
    int scene3d = f->scene3d;
    int a_top = f->a_top;
    uint32_t pow = f->pow;
    Engine a = f->a;
    Engine b = f->b;
    const uint32_t *buf_a = f->buf_a;
    { /* game/frame_trace.txt: every change of the frame's shape (which engine is on top, widths, 3D on / off, the layer enables) and every frame whose 3D screen came out black or with a broken width */
        static FILE *tf;
        static unsigned lines, last[8], nblack;
        static int off = -1;
        if (off < 0)
            off = !pc_diag();
        if (!off && lines < 4000) {
            int gw = pc_gx_width(), sc3 = 1;
            pc_gx_frame_hd(&sc3);
            unsigned cur[8] = {
                (unsigned)ow,  (unsigned)gw,
                (unsigned)sc3, (unsigned)a_top | (unsigned)scene3d << 1 | (unsigned)gfx_arena.flag << 4 | (unsigned)widecfg << 2,
                pow,           r32(&a, 0),
                r32(&b, 0),    pc_io_reg32(0x04000064)};
            int sample = 0, dark = 0;
            const uint32_t *ab = buf_a;
            for (int y = 0; y < H * N; y += 11)
                for (int x = 0; x < ow; x += 13) {
                    sample++;
                    if (!(ab[(size_t)y * ow + x] & 0xffffff))
                        dark++;
                }
            int black = sample && dark * 100 >= sample * 97;
            if (memcmp(cur, last, sizeof cur) || (black && !nblack) || (!black && nblack)) {
                if (!tf) {
                    tf = pc_trace_open("frame_trace.txt");
                    if (tf)
                        fprintf(tf, "# f | ow = engine A output width | gxw = width of the 3D frame | gxs = its scale | flags: 1 A on top, "
                                    "2 3D scene, 4 widescreen layout | POWCNT | DISPCNT A / B | N | black = the A screen is black\n");
                }
                if (tf) {
                    fprintf(tf, "f%u ow %u gxw %u gxs %u flags %u pow %08x dispA %08x dispB %08x capcnt %08x %s\n", pc_frame, cur[0],
                            cur[1], cur[2], cur[3], cur[4], cur[5], cur[6], cur[7], black ? "BLACK" : "");
                    fflush(tf);
                    lines++;
                }
                memcpy(last, cur, sizeof last);
                nblack = (unsigned)black;
            }
        }
    }
}

void dump_dual(const GfxFrame *f) {
    int N = f->N;
    int dual = f->dual;
    Engine a = f->a;
    Engine b = f->b;
    uint32_t *upper = f->upper;
    uint32_t *lower = f->lower;
    if (dual) { /* game/dualdump: the first frames of a screen swap period, both screens at the DS size, before and after the hold */
        static int dumped, run;
        static unsigned lastf;
        if (pc_frame > lastf + 90)
            run = 0;
        lastf = pc_frame;
        if (run < 24 && dumped < 2 * 24 && pc_diag()) {
            char dp[700];
            snprintf(dp, sizeof dp, "%s/dualdump", pc_game_dir);
            _mkdir(dp);
            for (int k = 0; k < 2; k++) {
                snprintf(dp, sizeof dp, "%s/dualdump/f%u_%s.ppm", pc_game_dir, pc_frame, k ? "bottom" : "top");
                const uint32_t *scr = k ? lower : upper;
                static uint32_t shot[W * H];
                for (int y = 0; y < H; y++)
                    for (int x = 0; x < W; x++)
                        shot[y * W + x] = scr[(size_t)(y * N) * (W * N) + x * N];
                pc_write_ppm(dp, shot, W, H);
            }
            if (run < 8) {
                snprintf(dp, sizeof dp, "%s/dualdump/oam_f%u.txt", pc_game_dir, pc_frame);
                FILE *of = fopen(dp, "w");
                if (of) {
                    fprintf(of, "vramcnt");
                    for (int q = 0; q < 10; q++)
                        fprintf(of, " %02x", pc_vramcnt[q]);
                    fprintf(of, "\nobjB[0..16]");
                    for (int q = 0; q < 16; q++)
                        fprintf(of, " %02x", vram8(0x06600000 + q));
                    fprintf(of, "\nobjB[0x20000-16..]");
                    for (int q = 0; q < 16; q++)
                        fprintf(of, " %02x", vram8(0x06600000 + 0x4000 * 3 + q));
                    fprintf(of, "\nbankD[0..16]");
                    {
                        const uint8_t *bd = pc_vram_bank(3);
                        for (int q = 0; q < 16; q++)
                            fprintf(of, " %02x", bd[q]);
                    }
                    fprintf(of, "\n");
                    for (int en = 0; en < 2; en++) {
                        const Engine *ee = en ? &b : &a;
                        fprintf(of, "engine %c dispcnt %08x bgcnt2 %04x\n", en ? 'B' : 'A', r32(ee, 0), r16(ee, 12));
                        for (int i = 0; i < 128; i++) {
                            const uint8_t *o = ee->oam + i * 8;
                            unsigned a0 = o[0] | (o[1] << 8), a1 = o[2] | (o[3] << 8), a2 = o[4] | (o[5] << 8);
                            if (!((a0 >> 8) & 1) && ((a0 >> 9) & 1))
                                continue;
                            fprintf(of, " #%d a0 %04x a1 %04x a2 %04x\n", i, a0, a1, a2);
                        }
                    }
                    fclose(of);
                }
            }
            run++;
            dumped++;
        }
    }
}

void draw_arena_overlay(const GfxFrame *f) {
    int N = f->N;
    int dual = f->dual;
    uint32_t *upper = f->upper;
    uint32_t *lower = f->lower;
    if (dual && !gfx_arena.warm &&
        (pc_env->overlay ||
         pc_cfg_int(
             "DebugOverlay",
             0))) { /* a label on each screen: which camera's picture it shows, from which capture and how old it is (for reading a recording against the logs) */
        static const char *glyphs = "0123456789TLCBFASN:";
        static const uint16_t font[19] = {0x7b6f, 0x2c97, 0x73e7, 0x73cf, 0x5bc9, 0x79cf, 0x79ef, 0x7249, 0x7bef, 0x7bcf,
                                          0x7492, 0x9247, 0x7927, 0x6b76, 0x79a4, 0x2bed, 0x79cf, 0x5ffd, 0x0410};
        for (int scr = 0; scr < 2; scr++) {
            uint32_t *dst = scr ? lower : upper;
            int slot = scr ? 0 : 1;
            char txt[64];
            static unsigned ls[2], lc[2];
            unsigned ser = 0;
            pc_gx_cam3d(slot, &ser);
            if (ser != ls[slot]) {
                ls[slot] = ser;
                lc[slot] = pc_frame;
            }
            snprintf(txt, sizeof txt, "%c C%d S%u A%u N%u", scr ? 'L' : 'T', slot, ser % 10000, pc_frame - lc[slot], pc_frame % 10000);
            int px = 2 * N, py = 2 * N;
            for (const char *c = txt; *c; c++) {
                const char *g = strchr(glyphs, c[0]);
                if (c[0] == ' ') {
                    px += 4 * N * 2;
                    continue;
                }
                if (g) {
                    uint16_t bits = font[g - glyphs];
                    for (int ry = 0; ry < 5; ry++)
                        for (int rx = 0; rx < 3; rx++)
                            if (bits & (1 << (14 - ry * 3 - rx)))
                                for (int dy = 0; dy < 2 * N; dy++)
                                    for (int dx = 0; dx < 2 * N; dx++) {
                                        int X = px + rx * 2 * N + dx, Y = py + ry * 2 * N + dy;
                                        if (X < W * N && Y < H * N)
                                            dst[(size_t)Y * W * N + X] = 0xffffff00u;
                                    }
                }
                px += 4 * N * 2;
            }
        }
    }
}

void dump_swaps(const GfxFrame *f) {
    int N = f->N;
    int dual = f->dual;
    uint32_t *upper = f->upper;
    uint32_t *lower = f->lower;
    if (dual && !gfx_arena.warm &&
        pc_diag()) { /* game/swapdump/: whenever the top picture suddenly looks like what the bottom one showed a frame ago (and not like its own previous picture), both screens of that frame and of the one before are saved, with the numbers of the frame */
        static int pu[192], pl[192], have;
        static uint32_t keep_u[256 * 192], keep_l[256 * 192];
        static unsigned nev;
        int cu[192], cl[192];
        int cwid = W * N / 16, chei = H * N / 12;
        for (int t = 0; t < 192; t++) {
            int tx = t % 16, ty = t / 16;
            uint32_t c1 = upper[(size_t)(ty * chei + chei / 2) * W * N + tx * cwid + cwid / 2],
                     c2 = lower[(size_t)(ty * chei + chei / 2) * W * N + tx * cwid + cwid / 2];
            cu[t] = (int)(((c1 >> 16) & 255) * 3 + ((c1 >> 8) & 255) * 5 + (c1 & 255));
            cl[t] = (int)(((c2 >> 16) & 255) * 3 + ((c2 >> 8) & 255) * 5 + (c2 & 255));
        }
        if (have && nev < 24) {
            long own = 0, cross = 0, between = 0;
            for (int t = 0; t < 192; t++) {
                own += labs(cu[t] - pu[t]) + labs(cl[t] - pl[t]);
                cross += labs(cu[t] - pl[t]) + labs(cl[t] - pu[t]);
                between += labs(pu[t] - pl[t]);
            }
            if (between > 192L * 400 && cross * 2 < own && own > 192L * 300) {
                nev++;
                char dp[700];
                snprintf(dp, sizeof dp, "%s/swapdump", pc_game_dir);
                _mkdir(dp);
                for (int k = 0; k < 4; k++) {
                    snprintf(dp, sizeof dp, "%s/swapdump/e%02u_f%u_%s_%s.ppm", pc_game_dir, nev, pc_frame, k < 2 ? "now" : "before",
                             k & 1 ? "bottom" : "top");
                    const uint32_t *scr = k == 0 ? upper : k == 1 ? lower : k == 2 ? keep_u : keep_l;
                    static uint32_t shot[160 * 120];
                    for (int y = 0; y < 120; y++)
                        for (int x = 0; x < 160; x++)
                            shot[y * 160 + x] = k < 2 ? scr[(size_t)(y * H * N / 120) * W * N + x * W * N / 160]
                                                      : scr[(size_t)(y * 192 / 120) * 256 + x * 256 / 160];
                    pc_write_ppm(dp, shot, 160, 120);
                }
            }
        }
        memcpy(pu, cu, sizeof pu);
        memcpy(pl, cl, sizeof pl);
        have = 1;
        for (int y = 0; y < 192; y++)
            for (int x = 0; x < 256; x++) {
                keep_u[y * 256 + x] = upper[(size_t)(y * H * N / 192) * W * N + x * W * N / 256];
                keep_l[y * 256 + x] = lower[(size_t)(y * H * N / 192) * W * N + x * W * N / 256];
            }
    }
}

void dump_ram(const GfxFrame *f) {
    int dual = f->dual;
    { /* game/ramdump/: to find the game's own variable for "fight" and "cutscene": the main RAM (4 MB) is saved twice after each change of the arena state (the game's switch and our two screen state have been
           steady for 150 and 400 frames), so that two dumps of one state show what is constant in it and the dumps of different states show what differs. */
        static unsigned st_prev = ~0u, st_since, ndump;
        static int off = -1, got[2];
        if (off < 0)
            off = !pc_diag();
        unsigned st = dual ? 2u
                      : gfx_arena.any
                          ? 1u
                          : 0u; /* (the game's switch drops out for a few frames in the fight: only the debounced state counts) */
        if (st != st_prev) {
            st_prev = st;
            st_since = pc_frame;
            got[0] = got[1] = 0;
        }
        if (!off && st && ndump < 14)
            for (int d = 0; d < 2; d++)
                if (!got[d] && pc_frame - st_since >= (d ? 400u : 150u)) {
                    got[d] = 1;
                    ndump++;
                    char dp[700];
                    snprintf(dp, sizeof dp, "%s/ramdump", pc_game_dir);
                    _mkdir(dp);
                    snprintf(dp, sizeof dp, "%s/ramdump/%02u_f%u_flag%u_dual%u_%s.bin", pc_game_dir, ndump, pc_frame,
                             (unsigned)gfx_arena.flag, (unsigned)dual, d ? "b" : "a");
                    FILE *rf = fopen(dp, "wb");
                    if (rf) {
                        fwrite(pc_ram, 1, PC_RAM_SIZE, rf);
                        fclose(rf);
                    }
                }
    }
}

void trace_layout(const GfxFrame *f, int cur_mode) {
    int ow = f->ow;
    int wide = f->wide;
    int scene3d = f->scene3d;
    int dual = f->dual;
    uint32_t pow = f->pow;
    Engine a = f->a;
    Engine b = f->b;
    { /* game/layout_trace.txt: which screens are shown and why. A line whenever the layout, the arena state, the game's switch or the swapping changes, and one every 30 frames */
        static FILE *lf;
        static unsigned lines, last_key = ~0u, last_f;
        static int off = -1;
        if (off < 0)
            off = !pc_diag();
        if (!off && lines < 20000) {
            int recent = (gfx_arena.swaps & 0xffff) != 0;
            unsigned key = (unsigned)cur_mode | (unsigned)dual << 4 | (unsigned)gfx_arena.any << 5 | (unsigned)recent << 6 |
                           (unsigned)scene3d << 7 | (unsigned)gfx_arena.warm << 8 | (unsigned)wide << 9 |
                           (unsigned)(pc_frame - pc_gx_topcam_frame < 24) << 10 |
                           ((unsigned)(gfx_arena.skulls != 0) << 11 ^ (pc_io_reg32(0x0400006c) & 0xffff) << 12 ^
                            (pc_io_reg32(0x0400106c) & 0xffff) << 20);
            static int second;
            if (key != last_key || pc_frame - last_f >= 30 || second) {
                second = (pc_frame - last_f >= 30 && key == last_key) ? 1 : 0;
                if (!lf) {
                    lf = pc_trace_open("layout_trace.txt");
                    if (lf)
                        fprintf(lf, "# f | layout: 0 both screens, 1 top only, 2 bottom only, 3 wide (see pc_layout.h) | dual = arena two "
                                    "screen mode | topcam_age = frames since the arena's upper camera was last drawn | meanvy = mean "
                                    "view-space height of the last 3D frame | switch = the game's dual screen switch | swapping = the "
                                    "screens swapped in the last 16 frames | hold = frames left before dual ends | 3D = 3D scene on the "
                                    "main engine | warm = arena warm up | wide = 16:9 3D width\n");
                }
                if (lf) {
                    fprintf(lf,
                            "f%u layout %d dual %d switch %d cutvar %d skulls %d swapping %d topcam_age %u meanvy %.1f npolys %u toptex "
                            "%08x rig_age %u matches %u hold %d 3D %d warm %d wide %d | pow %08x dispA %08x capcnt %08x ow %d bright "
                            "%04x/%04x dispB %08x%s\n",
                            pc_frame, cur_mode, dual, gfx_arena.flag, gfx_arena.cut, gfx_arena.skulls, recent,
                            pc_frame - pc_gx_topcam_frame > 999 ? 999u : pc_frame - pc_gx_topcam_frame, pc_gx_mean_vy, pc_gx_npolys,
                            pc_gx_toptex, pc_frame - pc_gx_rig_frame > 999 ? 999u : pc_frame - pc_gx_rig_frame, pc_gx_rig_matches,
                            gfx_arena.dual_left, scene3d, gfx_arena.warm, wide, pow, r32(&a, 0), pc_io_reg32(0x04000064), ow,
                            pc_io_reg32(0x0400006c) & 0xffff, pc_io_reg32(0x0400106c) & 0xffff, r32(&b, 0),
                            key == last_key ? "  (heartbeat)" : "");
                    fflush(lf);
                    lines++;
                }
                last_key = key;
                last_f = pc_frame;
            }
        }
    }
}
