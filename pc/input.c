/* Input layer. The game reads the DS buttons from KEYINPUT (0x04000130, active low) and the X/Y/pen/hinge bits from EXTKEYIN
   (0x04000136, ARM7 side, active low). Everything the player does goes through PcInput; a front end (keyboard, gamepad, scripted)
   only fills that struct. Remapping or adding new controls means changing how PcInput is produced, not the game.
   Scripted input for tests: PC_SCRIPT="600-610:a,700-760:d" holds A during frames 600..610 and Down during 700..760
   (a b x y s=start e=select u d l r q=L w=R). */
#include "pc.h"
#include "pc_input.h"
#include <stdlib.h>
#include <string.h>

PcInput pc_input;
uint32_t
    pc_sync_base; /* test aid PC_SYNC=hero: the frame the level started at (first hero state change); script times written with a leading '+' count from it */
static uint32_t sframe(int rel) {
    return rel ? (pc_sync_base ? pc_frame - pc_sync_base : 0xffffffffu) : pc_frame;
}

static struct {
    uint32_t from, to, mask;
    int rel;
} script[512];
static int script_n = -1;

static void script_parse(void) {
    script_n = 0;
    const char *s = pc_env->script;
    while (s && *s && script_n < 512) {
        char *end;
        int rel = *s == '+';
        if (rel)
            s++;
        uint32_t from = (uint32_t)strtoul(s, &end, 10), to = from;
        if (*end == '-')
            to = (uint32_t)strtoul(end + 1, &end, 10);
        if (*end != ':')
            break;
        uint32_t mask = 0;
        for (s = end + 1; *s && *s != ','; s++) {
            switch (*s) {
                case 'a': mask |= PC_KEY_A; break;
                case 'b': mask |= PC_KEY_B; break;
                case 'x': mask |= PC_KEY_X; break;
                case 'y': mask |= PC_KEY_Y; break;
                case 's': mask |= PC_KEY_START; break;
                case 'e': mask |= PC_KEY_SELECT; break;
                case 'u': mask |= PC_KEY_UP; break;
                case 'd': mask |= PC_KEY_DOWN; break;
                case 'l': mask |= PC_KEY_LEFT; break;
                case 'r': mask |= PC_KEY_RIGHT; break;
                case 'q': mask |= PC_KEY_L; break;
                case 'w': mask |= PC_KEY_R; break;
            }
        }
        script[script_n].from = from;
        script[script_n].to = to;
        script[script_n].mask = mask;
        script[script_n].rel = rel;
        script_n++;
        if (*s == ',')
            s++;
    }
}
static uint32_t scripted(void) {
    if (script_n < 0)
        script_parse();
    uint32_t m = 0;
    for (int i = 0; i < script_n; i++) {
        uint32_t f = sframe(script[i].rel);
        if (f >= script[i].from && f <= script[i].to)
            m |= script[i].mask;
    }
    return m;
}

/* PC_TOUCH="500-520:128,70" holds the stylus at (128,70) during frames 500..520 (headless tests) */
static struct {
    uint32_t from, to;
    int x, y, rel;
} tscript[512];
static int tscript_n = -1;
static void tscript_parse(void) {
    tscript_n = 0;
    const char *s = pc_env->touch;
    while (s && *s && tscript_n < 512) {
        char *end;
        int rel = *s == '+';
        if (rel)
            s++;
        uint32_t from = (uint32_t)strtoul(s, &end, 10), to = from;
        if (*end == '-')
            to = (uint32_t)strtoul(end + 1, &end, 10);
        if (*end != ':')
            break;
        int x = (int)strtol(end + 1, &end, 10);
        if (*end != ',')
            break;
        int y = (int)strtol(end + 1, &end, 10);
        tscript[tscript_n].from = from;
        tscript[tscript_n].to = to;
        tscript[tscript_n].x = x;
        tscript[tscript_n].y = y;
        tscript[tscript_n].rel = rel;
        tscript_n++;
        s = *end == ',' ? end + 1 : end;
    }
}
/* PC_MOVE="7010-7060:r,7100-7110:la": scripted keyboard-style control (r / l = move, w = walk modifier, a = action key, d = drop key) for headless tests */
static struct {
    uint32_t from, to;
    int move, walk, action, drop, climb, attack, block, rel;
} mscript[512];
static int mscript_n = -1;
static void mscript_parse(void) {
    mscript_n = 0;
    const char *s = pc_env->move;
    while (s && *s && mscript_n < 512) {
        char *end;
        int rel = *s == '+';
        if (rel)
            s++;
        uint32_t from = (uint32_t)strtoul(s, &end, 10), to = from;
        if (*end == '-')
            to = (uint32_t)strtoul(end + 1, &end, 10);
        if (*end != ':')
            break;
        int m = 0, w = 0, a = 0, dr = 0, cl = 0, at = 0, bl = 0;
        for (s = end + 1; *s && *s != ','; s++) {
            if (*s == 'r')
                m = 1;
            else if (*s == 'l')
                m = -1;
            else if (*s == 'w')
                w = 1;
            else if (*s == 'a')
                a = 1;
            else if (*s == 'd')
                dr = 1;
            else if (*s == 'c')
                cl = 1;
            else if (*s == 'k')
                at = 1;
            else if (*s == 'b')
                bl = 1;
        }
        mscript[mscript_n].from = from;
        mscript[mscript_n].to = to;
        mscript[mscript_n].move = m;
        mscript[mscript_n].walk = w;
        mscript[mscript_n].action = a;
        mscript[mscript_n].drop = dr;
        mscript[mscript_n].climb = cl;
        mscript[mscript_n].attack = at;
        mscript[mscript_n].block = bl;
        mscript[mscript_n].rel = rel;
        mscript_n++;
        if (*s == ',')
            s++;
    }
}
static int mscripted(int *walk, int *action, int *drop, int *climb, int *attack, int *block) {
    if (mscript_n < 0)
        mscript_parse();
    int m = 0;
    for (int i = 0; i < mscript_n; i++)
        if (sframe(mscript[i].rel) >= mscript[i].from && sframe(mscript[i].rel) <= mscript[i].to) {
            m += mscript[i].move;
            if (mscript[i].walk)
                *walk = 1;
            if (mscript[i].action)
                *action = 1;
            if (mscript[i].drop)
                *drop = 1;
            if (mscript[i].climb)
                *climb = 1;
            if (mscript[i].attack)
                *attack = 1;
            if (mscript[i].block)
                *block = 1;
        }
    return m;
}
PcInput pc_input_effective(void) {
    PcInput in = pc_input;
    if (tscript_n < 0)
        tscript_parse();
    for (int i = 0; i < tscript_n; i++)
        if (sframe(tscript[i].rel) >= tscript[i].from && sframe(tscript[i].rel) <= tscript[i].to) {
            in.touch_down = 1;
            in.touch_x = tscript[i].x;
            in.touch_y = tscript[i].y;
        }
    in.buttons |= scripted();
    in.move += mscripted(&in.walk, &in.action, &in.drop, &in.climb, &in.attack, &in.block);
    if (in.move > 1)
        in.move = 1;
    if (in.move < -1)
        in.move = -1;
    return in;
}

static uint32_t buttons(void) {
    return pc_input.buttons | scripted();
}
uint32_t pc_input_keyinput(void) {
    return ~buttons() & 0x3ff;
} /* A B Select Start Right Left Up Down R L */
uint32_t pc_input_extkeyin(void) {
    uint32_t v = 0x7f; /* bit0 X, bit1 Y, bit6 pen: 1 = not pressed */
    if (buttons() & PC_KEY_X)
        v &= ~1u;
    if (buttons() & PC_KEY_Y)
        v &= ~2u;
    if (pc_input_effective().touch_down)
        v &= ~0x40u;
    return v; /* bit7 hinge: 0 = lid open */
}
