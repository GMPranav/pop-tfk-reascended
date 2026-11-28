/* PoP: The Fallen King - PC build: loads the game image, starts the lifted entry point. */
#include "pc.h"
#include "pc_util.h"
#include "pc_input.h"
#include "pc_layout.h"
#include "upscale2d.h"
#include "lifted_syms.h"
#include "remaster.h"
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#endif

/* a file the game cannot start without */
static uint8_t *load_or_die(const char *path, size_t *size) {
    uint8_t *b = pc_slurp(path, size);
    if (!b) {
        fprintf(stderr, "cannot open %s\n", path);
        exit(1);
    }
    return b;
}
static void *game_thread(void *arg) {
    (void)arg;
    pc_threads_start(SYM_Entry);
    return 0;
}

static unsigned prof_hist[0x100000];
static void *profile_thread(void *arg) { /* PC_PROFILE: samples the last guest function entered */
    (void)arg;
    unsigned from = (unsigned)atoi(pc_env->profile);
    for (;;) {
        Sleep(1);
        if (pc_frame < from)
            continue;
        uint32_t a = rt_ring[(rt_ringpos - 1) & 65535];
        if (a >= 0x01ff8000u && a < 0x01ff8000u + 0x400000u)
            prof_hist[(a - 0x01ff8000u) >> 2]++;
    }
    return 0;
}
static void profile_dump(void) {
    if (!pc_env->profile)
        return;
    unsigned total = 0;
    for (unsigned i = 0; i < 0x100000; i++)
        total += prof_hist[i];
    fprintf(stderr, "[prof] %u samples\n", total);
    for (int k = 0; k < 40; k++) {
        unsigned best = 0, bi = 0;
        for (unsigned i = 0; i < 0x100000; i++)
            if (prof_hist[i] > best) {
                best = prof_hist[i];
                bi = i;
            }
        if (!best)
            break;
        fprintf(stderr, "[prof] %08x %u (%.1f%%)\n", 0x01ff8000u + bi * 4, best, 100.0 * best / total);
        prof_hist[bi] = 0;
    }
}

/* Headless runs. PC_SHOTS="600,1200,2400" with PC_SHOTDIR=dir: save both screens as dir/shot_<frame>.ppm when the game reaches those frames
   ("+n": n frames after the first hero state change). PC_STOP_FRAME=n or +n: end the run there. */
static uint32_t shot_frames[32];
static int nshots, shot_done[32], shot_rel[32];
static int det_headless;
static volatile int det_stopped;

static void parse_shots(void) {
    for (const char *sp = pc_env->shots; sp && *sp && nshots < 32;) {
        char *e;
        if (*sp == '+') {
            sp++;
            shot_rel[nshots] = 1;
        }
        shot_frames[nshots++] = (uint32_t)strtoul(sp, &e, 10);
        if (e == sp)
            break;
        sp = *e == ',' ? e + 1 : e;
    }
}

static void take_shots(void) {
    for (int k = 0; k < nshots; k++) {
        if (shot_done[k] || (shot_rel[k] ? (!pc_sync_base || pc_frame - pc_sync_base < shot_frames[k]) : pc_frame < shot_frames[k]))
            continue;
        shot_done[k] = 1;
        static uint32_t up[PC_FRAME_MAX_W * 192 * 4], lo[PC_FRAME_MAX_W * 192 * 4], out[1280 * 768];
        PcFrameInfo fi;
        for (int f = 0; f < 6; f++) /* the screen layout changes only after it has been asked for a few times */
            pc_gfx_render_frame(up, lo, &fi);
        pc_layout_compose(&fi, up, lo, out, pc_canvas_w, pc_canvas_h);
        char fn[512];
        snprintf(fn, sizeof fn, "%s/shot_%u.ppm", pc_env->shotdir ? pc_env->shotdir : ".", shot_frames[k]);
        if (pc_write_ppm(fn, out, pc_canvas_w, pc_canvas_h))
            fprintf(stderr, "[shot] saved %s at frame %u\n", fn, pc_frame);
        else
            fprintf(stderr, "[shot] FAILED to open %s\n", fn);
    }
}

static int stop_reached(void) {
    const char *s = pc_env->stop_frame;
    if (!s)
        return 0;
    if (s[0] == '+')
        return pc_sync_base && pc_frame - pc_sync_base >= (uint32_t)atoi(s + 1);
    return pc_frame >= (uint32_t)atoi(s);
}

/* PC_DET, headless: the guest thread comes here right after every VBlank, so screenshots and the stop frame fall on exact frames and two runs
   of the same scenario give the same output */
void pc_det_vblank(void) {
    if (!det_headless)
        return;
    take_shots();
    if (stop_reached()) {
        det_stopped = 1;
        for (;;) { /* stay here: nothing more happens in the game while the main thread shuts down */
#ifdef _WIN32
            Sleep(1000);
#endif
        }
    }
}

/* directory the game lives in: --game-dir, PC_GAMEDIR, or the folder of the executable */
static void find_game_dir(int argc, char **argv) {
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--game-dir")) {
            snprintf(pc_game_dir, sizeof pc_game_dir, "%s", argv[i + 1]);
            return;
        }
    if (pc_env->gamedir) {
        snprintf(pc_game_dir, sizeof pc_game_dir, "%s", pc_env->gamedir);
        return;
    }
#ifdef _WIN32
    char exe[1024];
    DWORD n = GetModuleFileNameA(0, exe, sizeof exe);
    if (n && n < sizeof exe) {
        char *s = strrchr(exe, '\\');
        if (s) {
            *s = 0;
            snprintf(pc_game_dir, sizeof pc_game_dir, "%s", exe);
        }
    }
#endif
}

/* data/ missing: use a .nds next to the executable, or ask for one */
static int first_run_extract(void) {
#ifdef _WIN32
    char pat[1200], rom[1200] = "";
    snprintf(pat, sizeof pat, "%s\\*.nds", pc_game_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        snprintf(rom, sizeof rom, "%s\\%s", pc_game_dir, fd.cFileName);
        FindClose(h);
    } else {
        OPENFILENAMEA ofn;
        memset(&ofn, 0, sizeof ofn);
        ofn.lStructSize = sizeof ofn;
        ofn.lpstrFile = rom;
        ofn.nMaxFile = sizeof rom;
        ofn.lpstrFilter = "Nintendo DS ROM (*.nds)\0*.nds\0All files\0*.*\0";
        ofn.lpstrTitle = "Select your Prince of Persia: The Fallen King ROM (.nds) to extract the game data";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (!GetOpenFileNameA(&ofn))
            return 0;
    }
    return pc_extract_rom(rom, pc_game_dir) == 0;
#else
    return 0;
#endif
}

int main(int argc, char **argv) {
#ifdef _WIN32
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_PIPE)
            freopen("CONOUT$", "w", stdout);
        if (GetFileType(GetStdHandle(STD_ERROR_HANDLE)) != FILE_TYPE_PIPE)
            freopen("CONOUT$", "w", stderr);
    }
#endif
    char path[1024];
    size_t n;
    find_game_dir(argc, argv);
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--extract")) {
            int rc = pc_extract_rom(argv[i + 1], pc_game_dir);
            if (!rc)
                fprintf(stderr, "Done. Start the game without arguments.\n");
            return rc;
        }
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--remaster-audio")) { /* rebuild data/audio_hd (also done by the launcher after extraction) */
            char err[256] = "";
            int rc = pc_remaster_audio(pc_game_dir, 0, err, sizeof err);
            fprintf(stderr, "%s%s\n", rc ? "Remaster failed: " : "Remastered audio written to ", rc ? err : pc_game_dir);
            return rc;
        }
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--remaster-2d")) { /* rebuild data/hd2d for the current Render3D setting */
            int scale = (i + 1 < argc && argv[i + 1][0] >= '2' && argv[i + 1][0] <= '4') ? atoi(argv[i + 1]) : pc_cfg_int("Render3D", 2);
            char err[256] = "";
            int rc = pc_remaster_2d(pc_game_dir, scale, 0, err, sizeof err);
            fprintf(stderr, "%s%s\n", rc ? "2D remaster failed: " : "Remastered 2D graphics written to ", rc ? err : pc_game_dir);
            return rc;
        }
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--remaster-textures")) { /* rebuild data/textures_hd */
            char err[256] = "";
            int rc = pc_remaster_textures(pc_game_dir, 0, err, sizeof err);
            fprintf(stderr, "%s%s\n", rc ? "Texture remaster failed: " : "Remastered textures written to ", rc ? err : pc_game_dir);
            return rc;
        }
    if (!pc_romfs_load(pc_game_dir)) {
        fprintf(stderr, "[data] no game data in %s/data - extracting from the ROM\n", pc_game_dir);
        if (!first_run_extract() || !pc_romfs_load(pc_game_dir)) {
            fprintf(stderr, "Game data missing. Run: TFK_PC.exe --extract <path to the .nds ROM>\n");
            return 1;
        }
    }
    const char *root = pc_game_dir;
    snprintf(path, sizeof path, "%s/data/arm9.bin", root);
    uint8_t *a9 = load_or_die(path, &n);
    memcpy(pc_ram, a9, n < PC_RAM_SIZE ? n : PC_RAM_SIZE);
    snprintf(path, sizeof path, "%s/data/itcm.bin", root);
    uint8_t *it = load_or_die(path, &n);
    memcpy(pc_itcm, it, n < sizeof pc_itcm ? n : sizeof pc_itcm);
    pc_itcm_image = it;
    pc_itcm_image_size = n;
    snprintf(path, sizeof path, "%s/data/dtcm.bin", root);
    uint8_t *dt = load_or_die(path, &n);
    memcpy(pc_dtcm, dt, n < sizeof pc_dtcm ? n : sizeof pc_dtcm);
    pc_dtcm_image = dt;
    pc_dtcm_image_size = n;
    if (pc_rom) {                                /* what the DS boot ROM leaves in the shared system area */
        pc_mem_write(0x027ffe00, pc_rom, 0x200); /* cartridge header copy */
        rt_wr32(0x027ff800, 0x00000fc2);
        rt_wr32(0x027ff804, 0x00000fc2); /* chip id */
        rt_wr16(0x027ff808, rt_rd16(0x027ffe00 + 0x15e));
        rt_wr16(0x027ff80a, rt_rd16(0x027ffe00 + 0x15c));
        rt_wr16(0x027ff80c, 0x5835);
    }
    /* touch screen calibration (user settings +0x58): adc (0,0) -> pixel (0,0), adc (0xff0,0xbf0) -> pixel (255,191), so raw = pixel * 16 */
    rt_wr16(0x027ffc80 + 0x58, 0);
    rt_wr16(0x027ffc80 + 0x5a, 0);
    rt_wr16(0x027ffc80 + 0x5c, 0); /* adc_x1, adc_y1, scr_x1 | scr_y1<<8 */
    rt_wr16(0x027ffc80 + 0x5e, 0xff0);
    rt_wr16(0x027ffc80 + 0x60, 0xbf0);
    rt_wr16(0x027ffc80 + 0x62, 255 | (191 << 8)); /* adc_x2, adc_y2, scr_x2 | scr_y2<<8 */
    rt_wr16(0x027ffce4, 1);                       /* firmware user settings (copied by the DS boot ROM to 0x027ffc80): language = English */
    if (pc_env->det)
        pc_det_period = (uint32_t)strtoul(pc_env->det, 0, 10);
    if (pc_env->watchr) {
        char *e;
        pc_rwatch_lo = (uint32_t)strtoul(pc_env->watchr, &e, 16);
        pc_rwatch_len = *e == ',' ? (uint32_t)strtoul(e + 1, 0, 16) : 0x100;
    }
    if (pc_env->watch)
        pc_watch = (uint32_t)strtoul(pc_env->watch, 0, 16);
    hle_init_all();
    if (pc_env->trace_fn)
        pc_trace_functions(pc_env->trace_fn);
    pc_layout_init();
    pc_gx_scale(); /* reads Render3D / RemasterTextures before any thread uses the 3D engine */
    if (pc_env->profile) {
        pthread_t pt;
        pthread_create(&pt, 0, profile_thread, 0);
    } /* PC_PROFILE=frame: from that frame on, sample the last guest function entered every ~1 ms; the top of the histogram is printed at the end */
    int windowed = pc_env->headless == 0; /* PC_HEADLESS=1: no window (tests: PC_SECS, PC_SHOTS, ...) */
    if (!windowed) {
        parse_shots();
        det_headless = pc_det_period != 0;
    }
    pc_start_clock();
    if (pc_env->fakeaudio)
        pc_snd_start_fake_device();
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 16u << 20);
    pthread_create(&th, &at, game_thread, 0);
    const char *w = pc_env->secs;
    if (windowed)
        return pc_window_run(w ? atoi(w) : 0); /* runs until the window is closed (or PC_SECS) */
    for (unsigned long ms = 0, lim = (w ? atoi(w) : 8) * 1000ul; ms < lim; ms += 50) {
#ifdef _WIN32
        Sleep(50);
#endif
        if (pc_det_period) { /* the guest thread takes the screenshots (pc_det_vblank) */
            if (det_stopped)
                break;
            continue;
        }
        take_shots();
        if (stop_reached())
            break;
    }
    pc_upscale_save();
    profile_dump();
    fprintf(stderr, "[main] time limit; calls=%u faults=%u\n", rt_calls, rt_fault);
    if (pc_env->vramdump) { /* PC_VRAMDUMP=prefix: <prefix>.objb (128 KB), .objb.pal, .bga (512 KB), .bgb (128 KB) as the game sees them */
        const char *ext[4] = {".objb", ".bga", ".bgb", ".obja"};
        uint32_t base[4] = {0x06600000, 0x06000000, 0x06200000, 0x06400000}, len[4] = {0x20000, 0x80000, 0x20000, 0x40000};
        for (int k = 0; k < 4; k++) {
            char fn[512];
            snprintf(fn, sizeof fn, "%s%s", pc_env->vramdump, ext[k]);
            FILE *f = fopen(fn, "wb");
            for (uint32_t i = 0; f && i < len[k]; i++)
                fputc(*pc_vram_ptr(base[k] + i), f);
            if (f)
                fclose(f);
        }
        char fn[512];
        snprintf(fn, sizeof fn, "%s.pal", pc_env->vramdump);
        FILE *f = fopen(fn, "wb");
        if (f) {
            fwrite(pc_pal, 1, 0x800, f);
            fclose(f);
        }
    }
    if (pc_rwatch_len) {
        fprintf(stderr, "[rwatch] reads of %08x..:", pc_rwatch_lo);
        for (int i = 0; i < 256; i++)
            if (pc_rwatch_count[i])
                fprintf(stderr, " +%x:%u", i * 4, pc_rwatch_count[i]);
        fprintf(stderr, "\n");
    }
    if (pc_env->threads) { /* guest threads: state 1 = ready, 0 = waiting / sleeping; priority; wait queue pointer */
        uint32_t cur = rt_rd32(0x02135e38), t = rt_rd32(0x02135e3c);
        fprintf(stderr, "[threads] current %08x list:", cur);
        for (int k = 0; t && k < 16; k++, t = rt_rd32(t + 0x68))
            fprintf(stderr, " {%08x st=%u pri=%u q=%08x mutex=%08x}", t, rt_rd16(t + 0x64), rt_rd32(t + 0x60), rt_rd32(t + 0x6c),
                    rt_rd32(t + 0x70));
        fprintf(stderr, "\n");
    }
    if (pc_env->oamdump) {
        fprintf(stderr, "[irq] IE=%08x IF=%08x IME=%u DISPSTAT=%04x\n", pc_irq_ie(), *pc_irq_if(), pc_irq_ime(),
                pc_io_reg32(0x04000004) & 0xffff); /* visible sprites of both engines, then the display registers */
        for (int e = 0; e < 2; e++) {
            uint32_t rb = e ? 0x04001000 : 0x04000000;
            fprintf(stderr,
                    "[oam] engine %c dispcnt=%08x bldcnt=%08x bldy=%08x bright=%08x win0=%08x win1=%08x bg0cnt=%08x bg1cnt=%08x "
                    "bg2cnt=%08x bg3cnt=%08x\n",
                    'A' + e, pc_io_reg32(rb), pc_io_reg32(rb + 0x50), pc_io_reg32(rb + 0x54), pc_io_reg32(rb + 0x6c),
                    pc_io_reg32(rb + 0x40), pc_io_reg32(rb + 0x44), pc_io_reg32(rb + 8) & 0xffff, pc_io_reg32(rb + 8) >> 16,
                    pc_io_reg32(rb + 0xc) & 0xffff, pc_io_reg32(rb + 0xc) >> 16);
            for (int i = 0; i < 128; i++) {
                uint8_t *o = (e ? pc_oam + 0x400 : pc_oam) + i * 8;
                unsigned a0 = o[0] | (o[1] << 8), a1 = o[2] | (o[3] << 8), a2 = o[4] | (o[5] << 8);
                if ((a0 & 0x300) == 0x200 || (a0 >> 14) == 3)
                    continue;
                fprintf(stderr, "[oam]  %3d: a0=%04x a1=%04x a2=%04x  y=%u x=%u tile=%u pal=%u pri=%u shape=%u size=%u 8bpp=%u\n", i, a0,
                        a1, a2, a0 & 255, a1 & 511, a2 & 1023, a2 >> 12, (a2 >> 10) & 3, a0 >> 14, a1 >> 14, (a0 >> 13) & 1);
            }
        }
    }
    if (pc_env->shot) { /* PC_SHOT=file.ppm: render one frame (the final 16:9 picture) without a window */
        static uint32_t up[PC_FRAME_MAX_W * 192 * 4], lo[PC_FRAME_MAX_W * 192 * 4], out[1280 * 768];
        PcFrameInfo fi;
        pc_gfx_render_frame(up, lo, &fi);
        pc_layout_compose(&fi, up, lo, out, pc_canvas_w, pc_canvas_h);
        pc_write_ppm(pc_env->shot, out, pc_canvas_w, pc_canvas_h);
    }
    /* function entries up to the first OS_Halt = what the game did before it went idle */
    uint32_t total = rt_ringpos < 65536 ? rt_ringpos : 65536, first = rt_ringpos < 65536 ? 0 : rt_ringpos;
    for (uint32_t k = 0; k < total; k++)
        if (rt_ring[(first + k) & 65535] == SYM_OS_Halt) {
            total = k;
            break;
        }
    if (pc_env->dumpring) {
        FILE *rf = fopen(pc_env->dumpring, "w");
        if (rf) {
            uint32_t n = rt_ringpos < 65536 ? rt_ringpos : 65536;
            for (uint32_t k = 0; k < n; k++)
                fprintf(rf, "%08x\n", rt_ring[k]);
            fclose(rf);
        } else {
            fprintf(stderr, "[main] cannot write %s\n", pc_env->dumpring);
        }
    }
    fprintf(stderr, "functions entered before the first OS_Halt: %u; last 60:\n", total);
    for (uint32_t k = total > 60 ? total - 60 : 0; k < total; k++)
        fprintf(stderr, " %08x", rt_ring[(first + k) & 65535]);
    fprintf(stderr, "\n");
    if (pc_env->ring_file) { /* every function entry in order (first 65536), for tools/ringnames.py */
        FILE *f = fopen(pc_env->ring_file, "w");
        if (f) {
            uint32_t cnt = rt_ringpos < 65536 ? rt_ringpos : 65536;
            for (uint32_t k = 0; k < cnt; k++)
                fprintf(f, "%08x\n", rt_ring[(first + k) & 65535]);
            fclose(f);
        } else {
            fprintf(stderr, "[main] cannot write %s\n", pc_env->ring_file);
        }
    }
    return 0;
}
