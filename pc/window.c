/* SDL front end: window with both DS screens stacked, keyboard / gamepad / mouse -> PcInput.
   Default key map (the DS buttons): arrows = D-pad, X = A, Z = B, V = X, C = Y, Q = L, W = R, Enter = Start, Right Shift = Select.
   Mouse: left button on the lower screen = stylus. */
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include "pc.h"
#include "pc_gx.h"
#include <time.h>
#include "pc_input.h"
#include "pc_layout.h"
#include "upscale2d.h"
#include <stdlib.h>
#include <string.h>

void pc_snapshot_get(uint32_t *up, uint32_t *lo, PcFrameInfo *info);

static uint32_t key_buttons(const Uint8 *k) {
    uint32_t b = 0;
    if (k[SDL_SCANCODE_RIGHT])
        b |= PC_KEY_RIGHT;
    if (k[SDL_SCANCODE_LEFT])
        b |= PC_KEY_LEFT;
    if (k[SDL_SCANCODE_UP])
        b |= PC_KEY_UP;
    if (k[SDL_SCANCODE_DOWN])
        b |= PC_KEY_DOWN;
    if (k[SDL_SCANCODE_X])
        b |= PC_KEY_A;
    if (k[SDL_SCANCODE_Z])
        b |= PC_KEY_B;
    if (k[SDL_SCANCODE_V])
        b |= PC_KEY_X;
    if (k[SDL_SCANCODE_C])
        b |= PC_KEY_Y;
    if (k[SDL_SCANCODE_Q])
        b |= PC_KEY_L;
    if (k[SDL_SCANCODE_W])
        b |= PC_KEY_R;
    if (k[SDL_SCANCODE_RETURN])
        b |= PC_KEY_START;
    if (k[SDL_SCANCODE_RSHIFT] || k[SDL_SCANCODE_BACKSPACE])
        b |= PC_KEY_SELECT;
    return b;
}

static uint32_t pad_buttons(SDL_GameController *g) {
    uint32_t b = 0;
    if (!g)
        return 0;
    if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_DPAD_RIGHT))
        b |= PC_KEY_RIGHT;
    if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_DPAD_LEFT))
        b |= PC_KEY_LEFT;
    if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_DPAD_UP))
        b |= PC_KEY_UP;
    if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_DPAD_DOWN))
        b |= PC_KEY_DOWN;
    if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_B))
        b |= PC_KEY_A;
    if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_A))
        b |= PC_KEY_B;
    if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_Y))
        b |= PC_KEY_X;
    if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_X))
        b |= PC_KEY_Y;
    if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_LEFTSHOULDER))
        b |= PC_KEY_L;
    if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER))
        b |= PC_KEY_R;
    if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_START))
        b |= PC_KEY_START;
    if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_BACK))
        b |= PC_KEY_SELECT;
    int lx = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTX), ly = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTY);
    if (lx > 12000)
        b |= PC_KEY_RIGHT;
    else if (lx < -12000)
        b |= PC_KEY_LEFT;
    if (ly > 12000)
        b |= PC_KEY_DOWN;
    else if (ly < -12000)
        b |= PC_KEY_UP;
    return b;
}

/* Prince controls (config.ini [Controls], written by the launcher): SDL key / button names. A / D move, a modifier walks, one key acts. */
static SDL_Scancode sc_left = SDL_SCANCODE_A, sc_right = SDL_SCANCODE_D, sc_walk = SDL_SCANCODE_LSHIFT, sc_action = SDL_SCANCODE_SPACE,
                    sc_drop = SDL_SCANCODE_S, sc_climb = SDL_SCANCODE_W, sc_attack = SDL_SCANCODE_K, sc_block = SDL_SCANCODE_L;
static int pad_action_btn = SDL_CONTROLLER_BUTTON_A, pad_walk_btn = SDL_CONTROLLER_BUTTON_LEFTSHOULDER, pad_action_axis = -1,
           pad_walk_axis = -1, pad_drop_btn = SDL_CONTROLLER_BUTTON_B, pad_drop_axis = -1;
static void load_controls(void) {
    char v[64];
    pc_cfg_str("MoveLeft", v, sizeof v, "A");
    if (SDL_GetScancodeFromName(v))
        sc_left = SDL_GetScancodeFromName(v);
    pc_cfg_str("MoveRight", v, sizeof v, "D");
    if (SDL_GetScancodeFromName(v))
        sc_right = SDL_GetScancodeFromName(v);
    pc_cfg_str("Walk", v, sizeof v, "Left Shift");
    if (SDL_GetScancodeFromName(v))
        sc_walk = SDL_GetScancodeFromName(v);
    pc_cfg_str("Action", v, sizeof v, "Space");
    if (SDL_GetScancodeFromName(v))
        sc_action = SDL_GetScancodeFromName(v);
    pc_cfg_str("Drop", v, sizeof v, "S");
    if (SDL_GetScancodeFromName(v))
        sc_drop = SDL_GetScancodeFromName(v);
    pc_cfg_str("Climb", v, sizeof v, "W");
    if (SDL_GetScancodeFromName(v))
        sc_climb = SDL_GetScancodeFromName(v); /* tap on the ledge above: climb it */
    pc_cfg_str("Attack", v, sizeof v, "K");
    if (SDL_GetScancodeFromName(v))
        sc_attack = SDL_GetScancodeFromName(v); /* tap on something the prince can hit */
    pc_cfg_str("Block", v, sizeof v, "L");
    if (SDL_GetScancodeFromName(v))
        sc_block = SDL_GetScancodeFromName(v); /* tap on the prince himself */
    pc_cfg_str("PadDrop", v, sizeof v, "b");
    if (!strcmp(v, "lefttrigger")) {
        pad_drop_axis = SDL_CONTROLLER_AXIS_TRIGGERLEFT;
        pad_drop_btn = -1;
    } else if (!strcmp(v, "righttrigger")) {
        pad_drop_axis = SDL_CONTROLLER_AXIS_TRIGGERRIGHT;
        pad_drop_btn = -1;
    } else if (SDL_GameControllerGetButtonFromString(v) != SDL_CONTROLLER_BUTTON_INVALID)
        pad_drop_btn = SDL_GameControllerGetButtonFromString(v);
    pc_cfg_str("PadAction", v, sizeof v, "a");
    if (!strcmp(v, "lefttrigger")) {
        pad_action_axis = SDL_CONTROLLER_AXIS_TRIGGERLEFT;
        pad_action_btn = -1;
    } else if (!strcmp(v, "righttrigger")) {
        pad_action_axis = SDL_CONTROLLER_AXIS_TRIGGERRIGHT;
        pad_action_btn = -1;
    } else if (SDL_GameControllerGetButtonFromString(v) != SDL_CONTROLLER_BUTTON_INVALID)
        pad_action_btn = SDL_GameControllerGetButtonFromString(v);
    pc_cfg_str("PadWalk", v, sizeof v, "leftshoulder");
    if (!strcmp(v, "lefttrigger")) {
        pad_walk_axis = SDL_CONTROLLER_AXIS_TRIGGERLEFT;
        pad_walk_btn = -1;
    } else if (!strcmp(v, "righttrigger")) {
        pad_walk_axis = SDL_CONTROLLER_AXIS_TRIGGERRIGHT;
        pad_walk_btn = -1;
    } else if (SDL_GameControllerGetButtonFromString(v) != SDL_CONTROLLER_BUTTON_INVALID)
        pad_walk_btn = SDL_GameControllerGetButtonFromString(v);
}
static void prince_controls(const Uint8 *k, SDL_GameController *g) {
    int move = (k[sc_right] ? 1 : 0) - (k[sc_left] ? 1 : 0), walk = k[sc_walk] != 0, action = k[sc_action] != 0, drop = k[sc_drop] != 0,
        climb = k[sc_climb] != 0, attack = k[sc_attack] != 0, block = k[sc_block] != 0;
    if (g) {
        int lx = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTX);
        if (lx > 12000 || SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_DPAD_RIGHT))
            move += 1;
        if (lx < -12000 || SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_DPAD_LEFT))
            move -= 1;
        if (lx > -12000 && lx < 12000 && abs(lx) > 5000 && 0)
            walk = 1;
        if (pad_action_btn >= 0 && SDL_GameControllerGetButton(g, (SDL_GameControllerButton)pad_action_btn))
            action = 1;
        if (pad_action_axis >= 0 && SDL_GameControllerGetAxis(g, (SDL_GameControllerAxis)pad_action_axis) > 16000)
            action = 1;
        if (pad_drop_btn >= 0 && SDL_GameControllerGetButton(g, (SDL_GameControllerButton)pad_drop_btn))
            drop = 1;
        if (pad_drop_axis >= 0 && SDL_GameControllerGetAxis(g, (SDL_GameControllerAxis)pad_drop_axis) > 16000)
            drop = 1;
        if (SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTY) > 24000 ||
            SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_DPAD_DOWN))
            drop = 1;
        if (pad_walk_btn >= 0 && SDL_GameControllerGetButton(g, (SDL_GameControllerButton)pad_walk_btn))
            walk = 1;
        if (pad_walk_axis >= 0 && SDL_GameControllerGetAxis(g, (SDL_GameControllerAxis)pad_walk_axis) > 16000)
            walk = 1;
    }
    pc_input.move = move > 0 ? 1 : move < 0 ? -1 : 0;
    pc_input.walk = walk;
    pc_input.action = action;
    pc_input.drop = drop;
    pc_input.attack = attack;
    pc_input.block = block;
    pc_input.climb = climb || (g && SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_Y));
}

/* returns when the window is closed or `seconds` (> 0) elapsed */
static void audio_cb(void *ud, Uint8 *stream, int len) {
    (void)ud;
    pc_snd_audio((int16_t *)stream, len / 4);
}

int pc_window_run(int seconds) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "[window] SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    int scale = pc_cfg_int("WindowScale", 2);
    if (scale < 1)
        scale = 1;
    if (scale > 4)
        scale = 4; /* config.ini (written by the launcher) */
    int fullscreen = pc_cfg_int("Fullscreen", 0);
    pc_layout_init(); /* ScreenMode: 2 = 16:9, 1 = 4:3 (both with a layout per scene, pc_layout.h), 0 = the classic stacked pair */
    int smode = pc_screen_mode();
    int smooth = pc_cfg_int("SmoothScaling", 1);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, smooth ? "1" : "0");
    pc_snd_set_volume(pc_cfg_int("Volume", 100));
    SDL_Window *win =
        SDL_CreateWindow("Prince of Persia: The Fallen King (PC)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                         smode == 2   ? 640 * scale
                         : smode == 1 ? 512 * scale
                                      : 256 * scale,
                         smode == 2 ? 360 * scale : 384 * scale, SDL_WINDOW_RESIZABLE | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC) : 0;
    if (!win || !ren) {
        fprintf(stderr, "[window] cannot create window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_RenderSetLogicalSize(ren, pc_canvas_w, pc_canvas_h);
    SDL_RenderSetIntegerScale(ren, SDL_FALSE);
    int rn = pc_gx_scale();
    SDL_Texture *tex_up = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 342 * rn, 192 * rn);
    SDL_Texture *tex_lo = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 342 * rn, 192 * rn);
    int cur_w = 0, cur_h = 0;
    SDL_GetWindowSize(win, &cur_w, &cur_h);
    if (smooth || cur_w != pc_canvas_w || cur_h != pc_canvas_h) {
        SDL_SetTextureScaleMode(tex_up, SDL_ScaleModeLinear);
        SDL_SetTextureScaleMode(tex_lo, SDL_ScaleModeLinear);
    }
    static uint32_t up[PC_FRAME_MAX_W * 192 * 4], lo[PC_FRAME_MAX_W * 192 * 4];
    static PcFrameInfo fi;
    SDL_GameController *pad = 0;
    for (int i = 0; i < SDL_NumJoysticks() && !pad; i++)
        if (SDL_IsGameController(i))
            pad = SDL_GameControllerOpen(i);
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = pc_snd_rate();
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = audio_cb;
    SDL_AudioDeviceID adev = pc_env->noaudio ? 0 : SDL_OpenAudioDevice(0, 0, &want, &have, 0);
    if (adev) {
        pc_snd_set_audio(1);
        SDL_PauseAudioDevice(adev, 0);
        fprintf(stderr, "[audio] device open at %d Hz\n", have.freq);
    } else
        fprintf(stderr, "[audio] no audio device (%s)\n", SDL_GetError());
    pc_snap_enabled = 1;
    load_controls();
    int touching = 0, tx = 0, ty = 0;
    unsigned start = SDL_GetTicks();
    int quit = 0;
    while (!quit) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT)
                quit = 1;
            else if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE)
                quit = 1;
            else if (ev.type == SDL_KEYDOWN &&
                     (ev.key.keysym.sym == SDLK_F11 || (ev.key.keysym.sym == SDLK_RETURN && (ev.key.keysym.mod & KMOD_ALT)))) {
                fullscreen = !fullscreen;
                SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
            } else if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_F9) {
                pc_dump_req = 1;
            } /* debug: dump the polygons of the next 3D frame */
            else if (ev.type == SDL_CONTROLLERDEVICEADDED && !pad)
                pad = SDL_GameControllerOpen(ev.cdevice.which);
            else if (ev.type == SDL_CONTROLLERDEVICEREMOVED && pad &&
                     ev.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad))) {
                SDL_GameControllerClose(pad);
                pad = 0;
            } else if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT)
                touching = 1;
            else if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT)
                touching = 0;
            else if (ev.type == SDL_WINDOWEVENT &&
                     (ev.window.event == SDL_WINDOWEVENT_RESIZED || ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)) {
                int ww = ev.window.data1, wh = ev.window.data2;
                int is_scaled = (ww != pc_canvas_w || wh != pc_canvas_h);
                SDL_SetTextureScaleMode(tex_up, (smooth || is_scaled) ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
                SDL_SetTextureScaleMode(tex_lo, (smooth || is_scaled) ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
            }
        }
        int mx, my;
        SDL_GetMouseState(&mx, &my);
        float lx, ly;
        SDL_RenderWindowToLogical(ren, mx, my, &lx, &ly);
        {
            PcFrameInfo cur;
            pc_snapshot_get(up, lo, &cur);
            if (cur.h)
                fi = cur;
        }
        pc_input.touch_down =
            touching && fi.h && pc_layout_touch(&fi, (int)lx, (int)ly, &tx, &ty); /* the stylus follows the layout of the scene */
        pc_input.touch_x = tx; /* may lie beyond 0..255 in the wide side areas (widescreen.c hands it to the game) */
        pc_input.touch_y = ty < 0 ? 0 : ty > 191 ? 191 : ty;
        pc_input.buttons = key_buttons(SDL_GetKeyboardState(0)) | pad_buttons(pad);
        prince_controls(SDL_GetKeyboardState(0), pad);
        struct timespec wt0, wt1;
        clock_gettime(CLOCK_MONOTONIC, &wt0);
        SDL_RenderClear(ren);
        if (fi.h) {
            SDL_Rect ru = {0, 0, fi.up_w, fi.h}, rl = {0, 0, fi.lo_w, fi.h};
            SDL_UpdateTexture(tex_up, &ru, up, fi.up_w * 4);
            SDL_UpdateTexture(tex_lo, &rl, lo, fi.lo_w * 4);
            PcBlit bl[2];
            int nb = pc_layout_blits(&fi, bl);
            for (int i = 0; i < nb; i++) {
                SDL_Rect s2 = {bl[i].sx, bl[i].sy, bl[i].sw, bl[i].sh}, d2 = {bl[i].dx, bl[i].dy, bl[i].dw, bl[i].dh};
                SDL_RenderCopy(ren, bl[i].src ? tex_lo : tex_up, &s2, &d2);
            }
        }
        SDL_RenderPresent(ren);
        {
            clock_gettime(CLOCK_MONOTONIC, &wt1);
            double d = (wt1.tv_sec - wt0.tv_sec) * 1000.0 + (wt1.tv_nsec - wt0.tv_nsec) / 1e6;
            pc_perf_win_ms += d;
            if (d > pc_perf_win_max)
                pc_perf_win_max = d;
            pc_perf_win_n++;
        }
        if (seconds > 0 && SDL_GetTicks() - start > (unsigned)seconds * 1000u)
            quit = 1;
    }
    if (adev) {
        SDL_CloseAudioDevice(adev);
        pc_snd_set_audio(0);
    }
    pc_upscale_save();
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
