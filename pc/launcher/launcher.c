/* TFK_Launcher.exe - launcher for the PC port of Prince of Persia: The Fallen King, in the style of the original Prince of Persia (2008)
   PC launcher: artwork background, four flat dark buttons (Extract Game Assets / Launch the game! / Settings / Quit) and a tabbed settings
   view (Graphics / Audio / Controls) with Default / OK / Cancel. Lives next to TFK_PC.exe in game/. It extracts the game assets from the
   user's own .nds ROM into game/data (pc/extract.c, the same code as `TFK_PC.exe --extract`), edits game/config.ini and starts the game.
   Plain Win32/GDI, system DLLs only; the backgrounds are bitmap resources (tools/make_launcher_assets.py). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>
#include "../extract.h"
#include "../remaster.h"
#include "../upscale2d.h"

enum { BMP_MAIN = 1, BMP_GRAPHICS, BMP_AUDIO, BMP_CONTROLS };
enum { ID_EXTRACT = 100, ID_LAUNCH, ID_SETTINGS, ID_QUIT, ID_TAB0, ID_TAB1, ID_TAB2, ID_DEFAULT = 110, ID_OK, ID_CANCEL, ID_SIZE };
enum { MODE_MAIN, MODE_SETTINGS };
#define WM_EXTRACT_PROGRESS (WM_APP + 1)
#define WM_EXTRACT_DONE (WM_APP + 2)
#define IMG_X 8 /* settings pages: 630x450 artwork at (8, 36) */
#define IMG_Y 36
#define CX (IMG_X - 46) /* the controls of the settings pages are centred on the artwork (they were laid out for a wider page) */

static HWND hwnd_main, h_size;
static HBITMAP bmp[5];
static HFONT f_btn, f_text, f_small;
static char game_dir[MAX_PATH], status[512] = "", extract_rom_path[MAX_PATH];
static int bake_only; /* the worker is the 2D bake of a changed resolution, not an extraction */
static int mode = MODE_MAIN, tab, have_data, extracting, progress_pct, hot_id, launch_after_extract;
static int fullscreen, smooth = 1, scale = 2, volume = 100, remaster = 1; /* values being edited */
static RECT r_full = {CX + 220, IMG_Y + 160, CX + 390, IMG_Y + 180}, r_smooth = {CX + 220, IMG_Y + 192, CX + 390, IMG_Y + 212};
static int aaon = 1, sunsh = 0, light = 1, aocc = 1, tex_hd = 1, gpu = 1, res3d = 2,
           screenmode = 1; /* screenmode: 0 classic stacked pair, 1 scene layouts at 4:3, 2 scene layouts at 16:9 */
static RECT r_wide = {CX + 162, IMG_Y + 288, CX + 560, IMG_Y + 312};
static RECT r_aa = {CX + 424, IMG_Y + 96, CX + 620, IMG_Y + 116};
static RECT r_sun = {CX + 424, IMG_Y + 128, CX + 620, IMG_Y + 148};
static RECT r_light = {CX + 424, IMG_Y + 160, CX + 600, IMG_Y + 180}, r_ao = {CX + 424, IMG_Y + 192, CX + 600, IMG_Y + 212};
static RECT r_gpu = {CX + 424, IMG_Y + 224, CX + 600, IMG_Y + 244};
static RECT r_tex = {CX + 220, IMG_Y + 224, CX + 390, IMG_Y + 244}, r_res = {CX + 220, IMG_Y + 256, CX + 520, IMG_Y + 276};
/* prince controls: SDL key / button names, written to config.ini [Controls] and read by the game */
enum { B_LEFT, B_RIGHT, B_WALK, B_ACTION, B_DROP, B_PADACT, B_PADWALK, B_PADDROP, NBIND };
static char bind[NBIND][32] = {"A", "D", "Left Shift", "Space", "S", "a", "leftshoulder", "b"};
static const char *bind_key[NBIND] = {"MoveLeft", "MoveRight", "Walk", "Action", "Drop", "PadAction", "PadWalk", "PadDrop"};
static const char *bind_def[NBIND] = {"A", "D", "Left Shift", "Space", "S", "a", "leftshoulder", "b"};
static const char *bind_label[NBIND] = {"Move left",         "Move right",      "Walk (hold)",   "Action",
                                        "Drop / slide down", "Gamepad: action", "Gamepad: walk", "Gamepad: drop"};
static const char *pad_names[] = {"a",         "b",         "x", "y", "leftshoulder", "rightshoulder", "lefttrigger", "righttrigger",
                                  "leftstick", "rightstick"};
static int bind_capture = -1; /* keyboard binding waiting for a key press */
static RECT r_bind[NBIND];
static int denoise = 50, bright = 100, width = 30, reverb = 60;
static RECT r_rem = {CX + 162, IMG_Y + 158, CX + 520, IMG_Y + 178};
#define SL_X0 (CX + 220)
#define SL_X1 (CX + 520)
#define SL_RECT(top) {SL_X0, IMG_Y + (top), SL_X1, IMG_Y + (top) + 24}
typedef struct {
    const char *label, *key;
    int def;
    int *val;
    RECT r;
} Slider; /* the Audio tab's sliders (value 0..100, stored in config.ini [Audio]) */
static Slider sl[] = {
    {"Master volume", "Volume", 100, &volume, SL_RECT(118)},
    {"Music noise reduction", "AudioDenoise", 50, &denoise, SL_RECT(222)},
    {"Music brightness (band extension)", "AudioBright", 100, &bright, SL_RECT(278)},
    {"Stereo width", "AudioWidth", 30, &width, SL_RECT(334)},
    {"Reverb", "AudioReverb", 60, &reverb, SL_RECT(390)},
};
#define NSL ((int)(sizeof sl / sizeof sl[0]))

/* ---- config.ini ---- */
static void cfg_path(char *out) {
    snprintf(out, MAX_PATH, "%s\\config.ini", game_dir);
}
static void cfg_load(void) {
    char p[MAX_PATH];
    cfg_path(p);
    fullscreen = GetPrivateProfileIntA("Display", "Fullscreen", 0, p);
    smooth = GetPrivateProfileIntA("Display", "SmoothScaling", 1, p);
    scale = GetPrivateProfileIntA("Display", "WindowScale", 2, p);
    volume = GetPrivateProfileIntA("Audio", "Volume", 100, p);
    remaster = GetPrivateProfileIntA("Audio", "RemasterAudio", 1, p) != 0;
    for (int i = 0; i < NBIND; i++) {
        char v[32];
        GetPrivateProfileStringA("Controls", bind_key[i], bind_def[i], v, sizeof v, p);
        snprintf(bind[i], sizeof bind[i], "%s", v);
    }
    screenmode = GetPrivateProfileIntA("Display", "ScreenMode", 1, p);
    if (screenmode < 0 || screenmode > 1)
        screenmode = 1; /* 2 (16:9) is parked, see docs/WIDESCREEN.md */
    aaon = GetPrivateProfileIntA("Display", "AntiAliasing", 1, p) != 0;
    sunsh = GetPrivateProfileIntA("Display", "SunShadows", 0, p) != 0;
    light = GetPrivateProfileIntA("Display", "Lighting", 1, p) != 0;
    aocc = GetPrivateProfileIntA("Display", "AmbientOcclusion", 1, p) != 0;
    gpu = GetPrivateProfileIntA("Display", "Renderer", 1, p) != 0;
    tex_hd = GetPrivateProfileIntA("Display", "RemasterTextures", 1, p) != 0;
    res3d = GetPrivateProfileIntA("Display", "Render3D", 2, p);
    if (res3d < 1 || res3d > 4)
        res3d = 2;
    if (scale < 1 || scale > 4)
        scale = 2;
    for (int i = 0; i < NSL; i++) {
        int v = GetPrivateProfileIntA("Audio", sl[i].key, sl[i].def, p);
        *sl[i].val = v < 0 ? 0 : v > 100 ? 100 : v;
    }
}
static void cfg_save(void) {
    char p[MAX_PATH], v[16];
    cfg_path(p);
    FILE *f = fopen(p, "r");
    if (f)
        fclose(f);
    else {
        f = fopen(p, "w");
        if (f) {
            fputs("; Prince of Persia: The Fallen King - PC port settings (edited by TFK_Launcher.exe)\n", f);
            fclose(f);
        }
    }
    snprintf(v, sizeof v, "%d", fullscreen);
    WritePrivateProfileStringA("Display", "Fullscreen", v, p);
    snprintf(v, sizeof v, "%d", smooth);
    WritePrivateProfileStringA("Display", "SmoothScaling", v, p);
    snprintf(v, sizeof v, "%d", scale);
    WritePrivateProfileStringA("Display", "WindowScale", v, p);
    for (int i = 0; i < NSL; i++) {
        snprintf(v, sizeof v, "%d", *sl[i].val);
        WritePrivateProfileStringA("Audio", sl[i].key, v, p);
    }
    snprintf(v, sizeof v, "%d", remaster);
    WritePrivateProfileStringA("Audio", "RemasterAudio", v, p);
    for (int i = 0; i < NBIND; i++)
        WritePrivateProfileStringA("Controls", bind_key[i], bind[i], p);
    snprintf(v, sizeof v, "%d", screenmode);
    WritePrivateProfileStringA("Display", "ScreenMode", v, p);
    snprintf(v, sizeof v, "%d", gpu);
    WritePrivateProfileStringA("Display", "Renderer", v, p);
    snprintf(v, sizeof v, "%d", aaon);
    WritePrivateProfileStringA("Display", "AntiAliasing", v, p);
    snprintf(v, sizeof v, "%d", sunsh);
    WritePrivateProfileStringA("Display", "SunShadows", v, p);
    snprintf(v, sizeof v, "%d", light);
    WritePrivateProfileStringA("Display", "Lighting", v, p);
    snprintf(v, sizeof v, "%d", aocc);
    WritePrivateProfileStringA("Display", "AmbientOcclusion", v, p);
    snprintf(v, sizeof v, "%d", tex_hd);
    WritePrivateProfileStringA("Display", "RemasterTextures", v, p);
    snprintf(v, sizeof v, "%d", res3d);
    WritePrivateProfileStringA("Display", "Render3D", v, p);
}

/* ---- state ---- */
static int file_exists(const char *rel) {
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s\\%s", game_dir, rel);
    return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}
static void layout_controls(void);
static void refresh_state(void) {
    have_data = file_exists("data\\manifest.txt") && file_exists("data\\arm9.bin");
    if (!extracting) {
        if (!file_exists("TFK_PC.exe"))
            snprintf(status, sizeof status, "TFK_PC.exe is missing from this folder.");
        else if (have_data)
            snprintf(status, sizeof status, "Game data found. Ready to play.");
        else
            snprintf(status, sizeof status, "Game data not found: use \"Extract Game Assets\" with your Nintendo DS ROM (USA).");
    }
    layout_controls();
    InvalidateRect(hwnd_main, 0, FALSE);
}

/* ---- extraction (worker thread) ---- */
static void on_progress(uint32_t done, uint32_t total) {
    PostMessage(hwnd_main, WM_EXTRACT_PROGRESS, total ? (WPARAM)(done * 60ull / total) : 0, 0);
} /* extraction: 0..60 % */
static void on_remaster_progress(int done, int total) {
    PostMessage(hwnd_main, WM_EXTRACT_PROGRESS, total > 0 ? (WPARAM)(60 + done * 10ll / total) : 60, 0);
} /* audio remaster: 60..70 % */
static void on_texture_progress(int done, int total) {
    PostMessage(hwnd_main, WM_EXTRACT_PROGRESS, total > 0 ? (WPARAM)(70 + done * 20ll / total) : 70, 0);
} /* texture remaster: 70..90 % */
static void on_2d_progress(int done, int total) {
    PostMessage(hwnd_main, WM_EXTRACT_PROGRESS, total > 0 ? (WPARAM)(90 + done * 10ll / total) : 90, 0);
} /* 2D remaster: 90..100 % */
static DWORD WINAPI extract_thread(LPVOID arg) {
    (void)arg;
    pc_extract_progress = on_progress;
    int rc = pc_extract_rom(extract_rom_path, game_dir);
    if (rc == 0) { /* remastered audio bank (the game rebuilds it itself if this fails) */
        char err[256] = "";
        if (pc_remaster_audio(game_dir, on_remaster_progress, err, sizeof err)) {
            OutputDebugStringA(err);
        }
        if (pc_remaster_textures(game_dir, on_texture_progress, err, sizeof err)) {
            OutputDebugStringA(err);
        }
        if (pc_remaster_2d(game_dir, res3d, on_2d_progress, err, sizeof err)) {
            OutputDebugStringA(err);
        }
    }
    PostMessage(hwnd_main, WM_EXTRACT_DONE, (WPARAM)rc, 0);
    return 0;
}
static void on_bake_progress(int done, int total) {
    PostMessage(hwnd_main, WM_EXTRACT_PROGRESS, total > 0 ? (WPARAM)(done * 100ll / total) : 0, 0);
}
static DWORD WINAPI bake_thread(LPVOID arg) {
    (void)arg;
    char err[256] = "";
    int rc = pc_remaster_2d(game_dir, res3d, on_bake_progress, err, sizeof err);
    if (rc)
        snprintf(pc_extract_error, sizeof pc_extract_error, "%s", err);
    PostMessage(hwnd_main, WM_EXTRACT_DONE, (WPARAM)rc, 0);
    return 0;
}
static void start_extract(const char *rom) {
    if (extracting)
        return;
    snprintf(extract_rom_path, sizeof extract_rom_path, "%s", rom);
    extracting = 1;
    progress_pct = 0;
    snprintf(status, sizeof status, "Extracting game assets and remastering audio and textures... please wait.");
    refresh_state();
    CreateThread(0, 0, extract_thread, 0, 0, 0);
}
static int pick_rom(char *out) {
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof ofn);
    out[0] = 0;
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = hwnd_main;
    ofn.lpstrFile = out;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = "Nintendo DS ROM (*.nds)\0*.nds\0All files\0*.*\0";
    ofn.lpstrTitle = "Select your Prince of Persia: The Fallen King ROM (USA)";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameA(&ofn);
}
static void launch_game(void) {
    char exe[MAX_PATH];
    snprintf(exe, sizeof exe, "%s\\TFK_PC.exe", game_dir);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    char cmd[MAX_PATH + 4];
    snprintf(cmd, sizeof cmd, "\"%s\"", exe);
    if (CreateProcessA(exe, cmd, 0, 0, FALSE, CREATE_NEW_PROCESS_GROUP, 0, game_dir, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        PostMessage(hwnd_main, WM_CLOSE, 0, 0);
    } else
        MessageBoxA(hwnd_main, "Could not start TFK_PC.exe.", "Launcher", MB_ICONERROR);
}
static void on_launch(void) {
    if (have_data) {
        launch_game();
        return;
    }
    if (MessageBoxA(hwnd_main,
                    "The game data has not been extracted yet.\n\nSelect your Prince of Persia: The Fallen King (USA) .nds ROM now?",
                    "Extract game assets", MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
        return;
    char rom[MAX_PATH];
    if (pick_rom(rom)) {
        launch_after_extract = 1;
        start_extract(rom);
    }
}

/* ---- drawing ---- */
static void shadow_text(HDC dc, const char *s, int x, int y, HFONT f, int flags, int w) {
    SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    RECT r = {x + 1, y + 1, x + w + 1, y + 40};
    SetTextColor(dc, RGB(0, 0, 0));
    DrawTextA(dc, s, -1, &r, flags | DT_NOPREFIX);
    RECT q = {x, y, x + w, y + 40};
    SetTextColor(dc, RGB(255, 255, 255));
    DrawTextA(dc, s, -1, &q, flags | DT_NOPREFIX);
}
static void draw_bg(HDC dc, int idx, int x, int y, int w, int h) {
    HDC m = CreateCompatibleDC(dc);
    SelectObject(m, bmp[idx]);
    BitBlt(dc, x, y, w, h, m, 0, 0, SRCCOPY);
    DeleteDC(m);
}
/* The settings artwork gets a translucent black layer (done once on the bitmap) so the controls stay readable; the logo (the bright pixels of the top left corner)
   is kept at full brightness, i.e. it lies on top of the layer. */
static void dim_art(HBITMAP hb, int logo_id, float base) {
    BITMAP bm;
    GetObject(hb, sizeof bm, &bm);
    int w = bm.bmWidth, h = bm.bmHeight;
    if (w <= 0 || h <= 0)
        return;
    const uint8_t *lg = 0;
    {
        HRSRC r = FindResourceA(GetModuleHandle(0), MAKEINTRESOURCE(logo_id), RT_RCDATA);
        if (r)
            lg = (const uint8_t *)LockResource(LoadResource(GetModuleHandle(0), r));
    }
    int lx = 0, ly = 0, lw = 0, lh = 0;
    if (lg) {
        lx = lg[0] | lg[1] << 8;
        ly = lg[2] | lg[3] << 8;
        lw = lg[4] | lg[5] << 8;
        lh = lg[6] | lg[7] << 8;
        lg += 8;
    }
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    uint8_t *px = (uint8_t *)malloc((size_t)w * h * 4);
    HDC dc = GetDC(0);
    if (px && GetDIBits(dc, hb, 0, h, px, &bi, DIB_RGB_COLORS) == h) {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                uint8_t *q = px + ((size_t)y * w + x) * 4;
                float keep = base; /* base 0.41 = black at 59 % (settings tabs), the main page is dimmed less */
                if (lg && x >= lx && x < lx + lw && y >= ly && y < ly + lh)
                    keep += (1 - keep) * lg[(y - ly) * lw + (x - lx)] / 255.0f; /* the logo (its alpha mask) lies on top of the layer */
                for (int k = 0; k < 3; k++)
                    q[k] = (uint8_t)(q[k] * keep + 0.5f);
            }
        SetDIBits(dc, hb, 0, h, px, &bi, DIB_RGB_COLORS);
    }
    ReleaseDC(0, dc);
    free(px);
}
static void check_box(HDC dc, RECT *r, int on, const char *label) {
    RECT b = {r->left, r->top + 2, r->left + 15, r->top + 17};
    HBRUSH w = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(dc, &b, w);
    DeleteObject(w);
    FrameRect(dc, &b, (HBRUSH)GetStockObject(BLACK_BRUSH));
    if (on) {
        HPEN pn = CreatePen(PS_SOLID, 2, RGB(0, 0, 0));
        HGDIOBJ op = SelectObject(dc, pn);
        MoveToEx(dc, b.left + 3, b.top + 7, 0);
        LineTo(dc, b.left + 6, b.top + 11);
        LineTo(dc, b.left + 12, b.top + 3);
        SelectObject(dc, op);
        DeleteObject(pn);
    }
    shadow_text(dc, label, r->left + 26, r->top, f_text, DT_LEFT | DT_SINGLELINE, 180);
}
static void paint(HDC dc, RECT *cr) {
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bm = CreateCompatibleBitmap(dc, cr->right, cr->bottom);
    SelectObject(mem, bm);
    HBRUSH black = (HBRUSH)GetStockObject(BLACK_BRUSH);
    FillRect(mem, cr, black);
    if (mode == MODE_MAIN) {
        draw_bg(mem, 0, 0, 0, 750, 510);
        shadow_text(mem, status, 25, 384, f_small, DT_CENTER | DT_SINGLELINE,
                    700); /* centred above the Extract button (its centre is x = 375) */
        if (extracting) {
            RECT pr = {170, 404, 577, 414};
            HBRUSH b = CreateSolidBrush(RGB(10, 10, 10));
            FillRect(mem, &pr, b);
            DeleteObject(b);
            FrameRect(mem, &pr, (HBRUSH)GetStockObject(GRAY_BRUSH));
            RECT pf = {171, 405, 171 + 405 * progress_pct / 100, 413};
            b = CreateSolidBrush(RGB(90, 170, 220));
            FillRect(mem, &pf, b);
            DeleteObject(b);
        }
    } else {
        draw_bg(mem, tab == 0 ? 1 : tab == 1 ? 2 : 3, IMG_X, IMG_Y, 630, 450);
        if (tab == 0) {
            shadow_text(mem, "Window Size", CX + 162, IMG_Y + 94, f_text, DT_LEFT | DT_SINGLELINE, 200);
            check_box(mem, &r_full, fullscreen, "Fullscreen");
            check_box(mem, &r_smooth, smooth, "Smooth scaling");
            check_box(mem, &r_tex, tex_hd, "HD textures");
            check_box(mem, &r_gpu, gpu, "GPU renderer");
            check_box(mem, &r_light, light, "Enhanced lighting");
            check_box(mem, &r_sun, sunsh, "Sun shadows");
            check_box(mem, &r_aa, aaon, "Anti-aliasing");
            check_box(mem, &r_ao, aocc, "Ambient occlusion");
            {
                static const char *nm[3] = {"Classic (both screens stacked)", "Standard 4:3 (a layout per scene)",
                                            "Widescreen 16:9 (a layout per scene)"};
                char v[96];
                snprintf(v, sizeof v, "Screen: %s", nm[screenmode]);
                shadow_text(mem, v, CX + 162, IMG_Y + 292, f_text, DT_LEFT | DT_SINGLELINE, 400);
            }
            {
                char v[96];
                snprintf(v, sizeof v, "Render resolution: %dx  (3D and 2D - click to change)", res3d);
                shadow_text(mem, v, CX + 162, IMG_Y + 258, f_text, DT_LEFT | DT_SINGLELINE, 360);
            }
            shadow_text(mem, "The window can also be resized freely; F11 or Alt+Enter toggles fullscreen in game.", CX + 162, IMG_Y + 330,
                        f_small, DT_LEFT | DT_WORDBREAK, 330);
        } else if (tab == 1) {
            check_box(mem, &r_rem, remaster, "Remastered audio (HD stereo)");
            shadow_text(mem, "Untick for the original DS sound.", CX + 162, IMG_Y + 182, f_small, DT_LEFT | DT_WORDBREAK, 360);
            for (int n = 0; n < NSL; n++) {
                char v[96];
                snprintf(v, sizeof v, "%s: %d%%", sl[n].label, *sl[n].val);
                shadow_text(mem, v, CX + 162, sl[n].r.top - 24, f_text, DT_LEFT | DT_SINGLELINE, 360);
                int x0 = sl[n].r.left, x1 = sl[n].r.right, ym = (sl[n].r.top + sl[n].r.bottom) / 2, kx = x0 + (x1 - x0) * *sl[n].val / 100;
                HPEN pn = CreatePen(PS_SOLID, 2, RGB(235, 235, 235));
                HGDIOBJ op = SelectObject(mem, pn);
                MoveToEx(mem, x0, ym, 0);
                LineTo(mem, x1, ym);
                SelectObject(mem, op);
                DeleteObject(pn);
                POINT k[5] = {{kx - 5, ym - 9}, {kx + 5, ym - 9}, {kx + 5, ym + 3}, {kx, ym + 9}, {kx - 5, ym + 3}};
                HBRUSH wb = CreateSolidBrush(RGB(245, 245, 245));
                HGDIOBJ ob = SelectObject(mem, wb);
                HPEN bp = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
                HGDIOBJ op2 = SelectObject(mem, bp);
                Polygon(mem, k, 5);
                SelectObject(mem, ob);
                SelectObject(mem, op2);
                DeleteObject(wb);
                DeleteObject(bp);
            }
        } else {
            shadow_text(mem, "Prince", CX + 162, IMG_Y + 82, f_text, DT_LEFT | DT_SINGLELINE, 300);
            for (int i = 0; i < NBIND; i++) {
                int y = IMG_Y + 100 + i * 27 + (i >= B_PADACT ? 6 : 0);
                r_bind[i].left = CX + 340;
                r_bind[i].top = y - 2;
                r_bind[i].right = CX + 520;
                r_bind[i].bottom = y + 22;
                shadow_text(mem, bind_label[i], CX + 175, y, f_text, DT_LEFT | DT_SINGLELINE, 160);
                HBRUSH bb = CreateSolidBrush(bind_capture == i ? RGB(70, 70, 20) : RGB(20, 20, 20));
                FillRect(mem, &r_bind[i], bb);
                DeleteObject(bb);
                FrameRect(mem, &r_bind[i], (HBRUSH)GetStockObject(GRAY_BRUSH));
                shadow_text(mem, bind_capture == i ? "press a key..." : bind[i], r_bind[i].left + 8, y, f_text, DT_LEFT | DT_SINGLELINE,
                            164);
            }
            shadow_text(mem,
                        "Left stick / D-pad also move. Click a key box, then press the new key (Esc cancels); click a gamepad box to "
                        "cycle. Action = double tap in front of the prince (roll, jump...)",
                        CX + 175, IMG_Y + 340, f_small, DT_LEFT | DT_WORDBREAK, 340);
        }
    }
    BitBlt(dc, 0, 0, cr->right, cr->bottom, mem, 0, 0, SRCCOPY);
    DeleteObject(bm);
    DeleteDC(mem);
}
static void draw_button(DRAWITEMSTRUCT *d) { /* flat dark button with a thin grey frame (tabs: white frame) */
    int id = (int)d->CtlID, dis = d->itemState & ODS_DISABLED, down = d->itemState & ODS_SELECTED, hot = hot_id == id,
        is_tab = id >= ID_TAB0 && id <= ID_TAB2;
    HDC dc = d->hDC;
    RECT r = d->rcItem;
    char s[64];
    GetWindowTextA(d->hwndItem, s, sizeof s);
    int active_tab = is_tab && id - ID_TAB0 == tab;
    COLORREF fillc = is_tab ? (active_tab ? RGB(18, 18, 18)
                               : hot      ? RGB(74, 74, 74)
                                          : RGB(62, 62, 62))
                     : down ? RGB(60, 60, 60)
                     : hot  ? RGB(45, 45, 45)
                            : RGB(24, 24, 24);
    HBRUSH b = CreateSolidBrush(fillc);
    FillRect(dc, &r, b);
    DeleteObject(b);
    b = CreateSolidBrush(is_tab ? (active_tab ? RGB(120, 120, 120) : RGB(92, 92, 92)) : RGB(80, 80, 80));
    FrameRect(dc, &r, b);
    DeleteObject(b); /* tabs: grey buttons, only the active one dark */
    SelectObject(dc, f_btn);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, dis ? RGB(110, 110, 110) : RGB(255, 255, 255));
    DrawTextA(dc, s, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

/* ---- controls ---- */
static HWND mkbtn(const char *t, int id, int x, int y, int w, int h) {
    return CreateWindowA("BUTTON", t, WS_CHILD | BS_OWNERDRAW | WS_TABSTOP, x, y, w, h, hwnd_main, (HMENU)(INT_PTR)id, GetModuleHandle(0),
                         0);
}
static void layout_controls(void) {
    int main_mode = mode == MODE_MAIN;
    for (int id = ID_EXTRACT; id <= ID_QUIT; id++)
        ShowWindow(GetDlgItem(hwnd_main, id), main_mode ? SW_SHOW : SW_HIDE);
    for (int id = ID_TAB0; id <= ID_CANCEL; id++) {
        HWND c = GetDlgItem(hwnd_main, id);
        if (c)
            ShowWindow(c, main_mode ? SW_HIDE : SW_SHOW);
    }
    ShowWindow(h_size, (!main_mode && tab == 0) ? SW_SHOW : SW_HIDE);
    EnableWindow(GetDlgItem(hwnd_main, ID_EXTRACT), !extracting);
    EnableWindow(GetDlgItem(hwnd_main, ID_LAUNCH), !extracting && file_exists("TFK_PC.exe"));
    EnableWindow(GetDlgItem(hwnd_main, ID_SETTINGS), !extracting);
}
static void fill_sizes(void) { /* window sizes of the chosen screen layout */
    static const char *w16[4] = {"1x  (640 x 360)", "2x  (1280 x 720)", "3x  (1920 x 1080)", "4x  (2560 x 1440)"};
    static const char *s43[4] = {"1x  (512 x 384)", "2x  (1024 x 768)", "3x  (1536 x 1152)", "4x  (2048 x 1536)"};
    static const char *ds[4] = {"1x  (256 x 384)", "2x  (512 x 768)", "3x  (768 x 1152)", "4x  (1024 x 1536)"};
    const char **t = screenmode == 2 ? w16 : screenmode == 1 ? s43 : ds;
    SendMessage(h_size, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < 4; i++)
        SendMessageA(h_size, CB_ADDSTRING, 0, (LPARAM)t[i]);
    SendMessage(h_size, CB_SETCURSEL, scale - 1, 0);
}
static void open_settings(void) {
    cfg_load();
    fill_sizes();
    mode = MODE_SETTINGS;
    tab = 0;
    SendMessage(h_size, CB_SETCURSEL, scale - 1, 0);
    layout_controls();
    InvalidateRect(hwnd_main, 0, FALSE);
}
static void close_settings(int save) {
    if (save) {
        cfg_save();
        if (have_data && res3d > 1 && !extracting &&
            !pc_upscale_prepared(
                ".",
                res3d)) { /* pre-bake the 2D graphics for the newly chosen resolution: minutes at 4x, so on a worker thread with the progress bar */
            bake_only = 1;
            extracting = 1;
            progress_pct = 0;
            snprintf(status, sizeof status, "Preparing the 2D graphics for %dx... please wait.", res3d);
            mode = MODE_MAIN;
            refresh_state();
            layout_controls();
            InvalidateRect(hwnd_main, 0, FALSE);
            CreateThread(0, 0, bake_thread, 0, 0, 0);
            return;
        }
    } else
        cfg_load();
    mode = MODE_MAIN;
    layout_controls();
    InvalidateRect(hwnd_main, 0, FALSE);
}
static void set_slider_from_x(int n, int x) {
    int v = (x - sl[n].r.left) * 100 / (sl[n].r.right - sl[n].r.left);
    *sl[n].val = v < 0 ? 0 : v > 100 ? 100 : v;
    RECT inv = {CX + 150, IMG_Y + 80, CX + 560, IMG_Y + 430};
    InvalidateRect(hwnd_main, &inv, FALSE);
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static int dragging;
    switch (m) {
        case WM_CREATE:
            hwnd_main = h;
            mkbtn("Extract Game Assets", ID_EXTRACT, 314, 427, 123, 22);
            mkbtn("Launch the game!", ID_LAUNCH, 170, 460, 125, 24);
            mkbtn("Settings", ID_SETTINGS, 314, 460, 123, 24);
            mkbtn("Quit", ID_QUIT, 456, 460, 121, 24);
            mkbtn("Graphics", ID_TAB0, 6, 6, 66, 24);
            mkbtn("Audio", ID_TAB1, 76, 6, 56, 24);
            mkbtn("Controls", ID_TAB2, 136, 6, 66, 24);
            mkbtn("Default", ID_DEFAULT, 650, 36, 92, 26);
            mkbtn("OK", ID_OK, 650, 68, 92, 26);
            mkbtn("Cancel", ID_CANCEL, 650, 100, 92, 26);
            h_size = CreateWindowA("COMBOBOX", "", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL, CX + 220, IMG_Y + 116, 190, 120, h,
                                   (HMENU)ID_SIZE, GetModuleHandle(0), 0);
            fill_sizes();
            SendMessage(h_size, WM_SETFONT, (WPARAM)f_text, TRUE);
            DragAcceptFiles(h, TRUE);
            SetTimer(h, 1, 40, 0);
            refresh_state();
            return 0;
        case WM_COMMAND:
            switch (LOWORD(w)) {
                case ID_LAUNCH:
                    cfg_load();
                    on_launch();
                    break;
                case ID_EXTRACT: {
                    char rom[MAX_PATH];
                    if (pick_rom(rom)) {
                        launch_after_extract = 0;
                        start_extract(rom);
                    }
                    break;
                }
                case ID_SETTINGS: open_settings(); break;
                case ID_QUIT: PostMessage(h, WM_CLOSE, 0, 0); break;
                case ID_TAB0:
                case ID_TAB1:
                case ID_TAB2:
                    tab = LOWORD(w) - ID_TAB0;
                    layout_controls();
                    InvalidateRect(h, 0, FALSE);
                    for (int t = ID_TAB0; t <= ID_TAB2; t++)
                        InvalidateRect(GetDlgItem(h, t), 0, FALSE);
                    break; /* repaint every tab button, not only the clicked one */
                case ID_DEFAULT:
                    screenmode = 1;
                    fill_sizes();
                    for (int i = 0; i < NBIND; i++)
                        snprintf(bind[i], sizeof bind[i], "%s", bind_def[i]);
                    bind_capture = -1;
                    tex_hd = 1;
                    gpu = 1;
                    light = 1;
                    aocc = 1;
                    sunsh = 0;
                    aaon = 1;
                    res3d = 2;
                    fullscreen = 0;
                    smooth = 1;
                    scale = 2;
                    remaster = 1;
                    for (int i = 0; i < NSL; i++)
                        *sl[i].val = sl[i].def;
                    SendMessage(h_size, CB_SETCURSEL, 1, 0);
                    InvalidateRect(h, 0, FALSE);
                    break;
                case ID_OK: close_settings(1); break;
                case ID_CANCEL: close_settings(0); break;
                case ID_SIZE:
                    if (HIWORD(w) == CBN_SELCHANGE)
                        scale = (int)SendMessage(h_size, CB_GETCURSEL, 0, 0) + 1;
                    break;
            }
            return 0;
        case WM_DROPFILES: {
            char p[MAX_PATH];
            if (DragQueryFileA((HDROP)w, 0, p, sizeof p) && mode == MODE_MAIN) {
                launch_after_extract = 0;
                start_extract(p);
            }
            DragFinish((HDROP)w);
            return 0;
        }
        case WM_DRAWITEM: draw_button((DRAWITEMSTRUCT *)l); return TRUE;
        case WM_LBUTTONDOWN: {
            if (mode != MODE_SETTINGS)
                return 0;
            POINT pt = {(short)LOWORD(l), (short)HIWORD(l)};
            if (tab == 0 && PtInRect(&r_full, pt)) {
                fullscreen = !fullscreen;
                InvalidateRect(h, &r_full, FALSE);
            } else if (tab == 0 && PtInRect(&r_wide, pt)) {
                screenmode = !screenmode;
                fill_sizes();
                InvalidateRect(h, 0, FALSE);
            } /* 16:9 -> 4:3 -> classic -> 16:9 */
            else if (tab == 0 && PtInRect(&r_aa, pt)) {
                aaon = !aaon;
                InvalidateRect(h, &r_aa, FALSE);
            } else if (tab == 0 && PtInRect(&r_sun, pt)) {
                sunsh = !sunsh;
                InvalidateRect(h, &r_sun, FALSE);
            } else if (tab == 0 && PtInRect(&r_light, pt)) {
                light = !light;
                InvalidateRect(h, &r_light, FALSE);
            } else if (tab == 0 && PtInRect(&r_ao, pt)) {
                aocc = !aocc;
                InvalidateRect(h, &r_ao, FALSE);
            } else if (tab == 0 && PtInRect(&r_gpu, pt)) {
                gpu = !gpu;
                InvalidateRect(h, &r_gpu, FALSE);
            } else if (tab == 0 && PtInRect(&r_tex, pt)) {
                tex_hd = !tex_hd;
                InvalidateRect(h, &r_tex, FALSE);
            } else if (tab == 0 && PtInRect(&r_res, pt)) {
                res3d = res3d % 4 + 1;
                InvalidateRect(h, 0, FALSE);
            } else if (tab == 0 && PtInRect(&r_smooth, pt)) {
                smooth = !smooth;
                InvalidateRect(h, &r_smooth, FALSE);
            } else if (tab == 2) {
                bind_capture = -1;
                for (int i = 0; i < NBIND; i++)
                    if (PtInRect(&r_bind[i], pt)) {
                        if (i >= B_PADACT) {
                            int n = (int)(sizeof pad_names / sizeof *pad_names), cur = 0;
                            for (int k = 0; k < n; k++)
                                if (!strcmp(bind[i], pad_names[k]))
                                    cur = k;
                            snprintf(bind[i], sizeof bind[i], "%s", pad_names[(cur + 1) % n]);
                        } else {
                            bind_capture = i;
                            SetFocus(h);
                        }
                    }
                InvalidateRect(h, 0, FALSE);
            } else if (tab == 1 && PtInRect(&r_rem, pt)) {
                remaster = !remaster;
                InvalidateRect(h, &r_rem, FALSE);
            } else if (tab == 1)
                for (int n = 0; n < NSL; n++) {
                    RECT vh = {sl[n].r.left - 8, sl[n].r.top, sl[n].r.right + 8, sl[n].r.bottom};
                    if (PtInRect(&vh, pt)) {
                        dragging = n + 1;
                        SetCapture(h);
                        set_slider_from_x(n, pt.x);
                        break;
                    }
                }
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (mode == MODE_SETTINGS && tab == 2 && bind_capture >= 0) {
                char nm[32] = "";
                int vk = (int)w, ext = (l >> 24) & 1, sc = (l >> 16) & 255;
                if (vk == VK_ESCAPE) {
                    bind_capture = -1;
                    InvalidateRect(h, 0, FALSE);
                    return 0;
                }
                if (vk >= 'A' && vk <= 'Z')
                    snprintf(nm, sizeof nm, "%c", vk);
                else if (vk >= '0' && vk <= '9')
                    snprintf(nm, sizeof nm, "%c", vk);
                else if (vk >= VK_F1 && vk <= VK_F12)
                    snprintf(nm, sizeof nm, "F%d", vk - VK_F1 + 1);
                else
                    switch (vk) {
                        case VK_SPACE: strcpy(nm, "Space"); break;
                        case VK_RETURN: strcpy(nm, "Return"); break;
                        case VK_TAB: strcpy(nm, "Tab"); break;
                        case VK_BACK: strcpy(nm, "Backspace"); break;
                        case VK_LEFT: strcpy(nm, "Left"); break;
                        case VK_RIGHT: strcpy(nm, "Right"); break;
                        case VK_UP: strcpy(nm, "Up"); break;
                        case VK_DOWN: strcpy(nm, "Down"); break;
                        case VK_SHIFT: strcpy(nm, MapVirtualKey(sc, MAPVK_VSC_TO_VK_EX) == VK_RSHIFT ? "Right Shift" : "Left Shift"); break;
                        case VK_CONTROL: strcpy(nm, ext ? "Right Ctrl" : "Left Ctrl"); break;
                        case VK_MENU: strcpy(nm, ext ? "Right Alt" : "Left Alt"); break;
                        case VK_OEM_COMMA: strcpy(nm, ","); break;
                        case VK_OEM_PERIOD: strcpy(nm, "."); break;
                        case VK_OEM_MINUS: strcpy(nm, "-"); break;
                        case VK_OEM_PLUS: strcpy(nm, "="); break;
                        case VK_OEM_1: strcpy(nm, ";"); break;
                        case VK_OEM_2: strcpy(nm, "/"); break;
                        case VK_OEM_4: strcpy(nm, "["); break;
                        case VK_OEM_6: strcpy(nm, "]"); break;
                        case VK_OEM_5: strcpy(nm, "\\"); break;
                    }
                if (nm[0]) {
                    snprintf(bind[bind_capture], sizeof bind[0], "%s", nm);
                    bind_capture = -1;
                    InvalidateRect(h, 0, FALSE);
                }
                return 0;
            }
            break;
        case WM_MOUSEMOVE:
            if (dragging)
                set_slider_from_x(dragging - 1, (short)LOWORD(l));
            return 0;
        case WM_LBUTTONUP:
            if (dragging) {
                dragging = 0;
                ReleaseCapture();
            }
            return 0;
        case WM_TIMER: { /* hover highlight for the flat buttons */
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            HWND c = ChildWindowFromPoint(h, pt);
            int id = (c && c != h) ? GetDlgCtrlID(c) : 0;
            if (id != hot_id) {
                HWND old = hot_id ? GetDlgItem(h, hot_id) : 0;
                hot_id = id;
                if (old)
                    InvalidateRect(old, 0, FALSE);
                if (c && c != h)
                    InvalidateRect(c, 0, FALSE);
            }
            return 0;
        }
        case WM_EXTRACT_PROGRESS: {
            if ((int)w == progress_pct)
                return 0;
            progress_pct = (int)w;
            RECT pr = {168, 402, 580, 416};
            InvalidateRect(h, &pr, FALSE);
            return 0;
        } /* only the bar: no flicker */
        case WM_EXTRACT_DONE:
            extracting = 0;
            progress_pct = 100;
            if (bake_only) {
                bake_only = 0;
                refresh_state();
                snprintf(status, sizeof status, w == 0 ? "2D graphics ready. Ready to play." : "2D graphics failed: %s", pc_extract_error);
                InvalidateRect(h, 0, FALSE);
                return 0;
            }
            if (w == 0) {
                refresh_state();
                snprintf(status, sizeof status, "Game assets extracted. Ready to play.");
                InvalidateRect(h, 0, FALSE);
                if (launch_after_extract)
                    launch_game();
            } else {
                refresh_state();
                snprintf(status, sizeof status, "Extraction failed: %s", pc_extract_error);
                MessageBoxA(h, pc_extract_error, "Extraction failed", MB_ICONERROR);
                InvalidateRect(h, 0, FALSE);
            }
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT cr;
            GetClientRect(h, &cr);
            paint(dc, &cr);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_CLOSE:
            if (extracting) {
                MessageBoxA(h, "Extraction is still running.", "Launcher", MB_ICONINFORMATION);
                return 0;
            }
            DestroyWindow(h);
            return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProc(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    (void)prev;
    (void)cmd;
    GetModuleFileNameA(0, game_dir, MAX_PATH);
    char *s = strrchr(game_dir, '\\');
    if (s)
        *s = 0;
    cfg_load();
    for (int i = 1; i <= 4; i++)
        bmp[i - 1] = LoadBitmapA(inst, MAKEINTRESOURCE(i));
    dim_art(bmp[0], 6, 0.72f);
    for (int i = 1; i <= 3; i++)
        dim_art(bmp[i], 5, 0.41f);
    f_btn = CreateFontA(15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Tahoma");
    f_text = CreateFontA(16, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Tahoma");
    f_small = CreateFontA(14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Tahoma");
    WNDCLASSA wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(0, IDC_ARROW);
    wc.lpszClassName = "TFKLauncher";
    RegisterClassA(&wc);
    RECT r = {0, 0, 750, 510};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRect(&r, style, FALSE);
    HWND w = CreateWindowA("TFKLauncher", "Prince of Persia: The Fallen King", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left,
                           r.bottom - r.top, 0, 0, inst, 0);
    ShowWindow(w, show);
    UpdateWindow(w);
    if (cmd && strstr(cmd, "--tab=")) {
        open_settings();
        tab = atoi(strstr(cmd, "--tab=") + 6);
        layout_controls();
        InvalidateRect(w, 0, FALSE);
    } /* test aid: start in the settings, on a tab */
    MSG msg;
    while (GetMessage(&msg, 0, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return 0;
}
