/* Keyboard / gamepad control of the prince at the level of the game's own hero code instead of the stylus.
   On the DS the lower screen is the controller: the distance between the touch point and the prince decides walk or run, a double tap
   performs an action. The hero object (this = r0 of the hero methods; gesture object at +0x110, move intent at +0x1ac (direction
   vector) and +0x1b8 (speed / distance of the touch target, 20.12 fixed point)) gets its intent from func_0203126c every frame; the
   ground locomotion (func_0203e260) walks or runs depending on that value (> 0x19000 .. 0x50000 walks, above runs).
   This module wraps those game functions: after the game computed the stylus intent, a held move key replaces it with the same kind of
   intent (direction + magnitude), so everything downstream (state machine, animation, camera) is the game's own code. */
#include "pc.h"
#include "pc_input.h"
#include "lifted_syms.h"
#include "game_structs.h" /* field offsets of the game objects: config/names/structs.txt */
#include <stdlib.h>

#define MAG_RUN 0x96000u  /* what the game itself uses for a touch far from the prince */
#define MAG_WALK 0x30000u /* between the walk and run thresholds */

#define ACTION_REACH 0x3000 /* how far ahead of the prince the "tap" is placed (20.12) */

static uint32_t cur_hero; /* last hero object seen by the intent function */
static int prev_action;
/* Combat. The stylus attack is a tap on an object: the touch picker (a manager at *0x02135190, its list of pickable objects at +0x10, count at +0xc; an object is
   pickable when byte +0xac & 1, its category is the halfword +0xd8, category 2 = something the prince can hit) names the object under the finger, the hero keeps
   it as the tap candidate (+0x1d4, set as candidate +0x3fc) and starts the gesture timer 3 (+0x3d0); then the game's own checks (func_020326f4: distance, no wall /
   gap in between) decide and func_02032a90 makes the prince run up and hit it. The attack key does the first part for the nearest such object. Blocking is a tap
   on the prince: func_02032fd4 (called every frame in the ground states) sees the touch is on him and enters the block state; the block key makes its two tests
   (touch just started, touch on the prince) true while it runs. */
/* game/combat_trace.txt: the attack and block keys; game/climb_trace.txt: the climb key and the game's ledge probe */
static PcTraceLog combat_log = {"combat_trace.txt", 4000, 0, 0}, climb_log = {"climb_trace.txt", 400, 0, 0};
#define HERO_TIMER1 (HERO_GESTURE_TIMER + 4 * 1)
#define HERO_TIMER3 (HERO_GESTURE_TIMER + 4 * 3)
static int prev_attack, prev_block, attack_frames, attack_state, attack_mode, block_inject, block_state_seen;
static uint32_t attack_obj, block_hero;
static int block_want;
static int actor_pos(Cpu *c, uint32_t obj,
                     int32_t v[3]) { /* func_0202c724 (out, actor): world position, with a scratch area above the callee's stack */
    uint32_t sp = c->r[13], out = sp - 0x80, r0 = c->r[0], r1 = c->r[1];
    c->r[13] = sp - 0x100;
    c->r[0] = out;
    c->r[1] = obj;
    rt_call_original(c, SYM_func_0202c724);
    c->r[13] = sp;
    c->r[0] = r0;
    c->r[1] = r1;
    for (int i = 0; i < 3; i++)
        v[i] = (int32_t)rt_rd32(out + 4 * i);
    return 1;
}
static uint32_t pick_attack_target(Cpu *c, uint32_t hero) {
    uint32_t mgr = rt_rd32(GLOBAL_PICKER);
    if (!mgr)
        return 0;
    uint32_t arr = rt_rd32(mgr + PICKER_OBJECTS), n = rt_rd32(mgr + PICKER_COUNT);
    if (!arr || n > 512)
        return 0;
    int32_t hp[3];
    actor_pos(c, hero, hp);
    uint32_t best = 0;
    int64_t bd = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t o = rt_rd32(arr + 4 * i);
        if (!o || o == hero)
            continue;
        uint32_t flags = rt_rd16(o + PICKABLE_FLAGS), cat = rt_rd16(o + PICKABLE_CATEGORY);
        int32_t op[3] = {0, 0, 0};
        if (flags & 1)
            actor_pos(c, o, op);
        int64_t d = llabs((int64_t)op[1] - hp[1]) + llabs((int64_t)op[2] - hp[2]);
        pc_trace_log(&combat_log, "[cand] %u obj %08x vt %08x flags %04x cat %04x state %u pos y %d z %d dist %lld\n", i, o, rt_rd32(o),
                     flags, cat, rt_rd16(o + HERO_STATE), op[1], op[2], (long long)d);
        if (!(flags & 1))
            continue;
        if ((cat & (2 | 0x20)) && (!best || d < bd)) {
            best = o;
            bd = d;
        } /* the nearest thing the prince can hit, an enemy (2) or a breakable (0x20) */
    }
    return best;
}
static int climb_wait; /* game frames left to look for a ledge after the climb key was pressed on the ground */

static int32_t sgn_dir(int move) {
    return move > 0 ? -0x1000 : 0x1000;
} /* world Y points to the left of the screen */

static int move_active(void) {
    PcInput in = pc_input_effective();
    return in.move != 0;
}

static void action_press(Cpu *c, uint32_t hero);

/* BOOL func_020368f8(Hero *this): looks for a ledge in front of the prince (2.0 ahead, 2.8 up) and starts the climb when there is one */
static void ledge_probe(Cpu *c) {
    uint32_t hero = c->r[0];
    rt_call_original(c, SYM_func_020368f8);
    pc_trace_log(&climb_log, "[probe] f%u state %u -> %u  fwd %d  ref y %d z %d\n", pc_frame, rt_rd16(hero + HERO_STATE), c->r[0],
                 (int)rt_rd32(hero + HERO_MOVE_DIR + 4), (int)rt_rd32(hero + HERO_TAP_REFERENCE + 4),
                 (int)rt_rd32(hero + HERO_TAP_REFERENCE + 8));
}

/* void func_0203126c(Hero *this): computes the intent from the touch target */
static void hero_intent(Cpu *c) {
    uint32_t hero = c->r[0];
    rt_call_original(c, SYM_func_0203126c);
    cur_hero = hero;
    if (pc_env->trace_heropos) {
        static unsigned n;
        if (n++ % 6 == 0)
            fprintf(stderr, "[hp] f%u y %d z %d state %u\n", pc_frame, (int)rt_rd32(hero + HERO_TAP_REFERENCE + 4),
                    (int)rt_rd32(hero + HERO_TAP_REFERENCE + 8), rt_rd16(hero + HERO_STATE));
    }
    action_press(c, hero);
    {
        PcInput gi = pc_input_effective();
        if (gi.touch_down || gi.attack) {
            static int n;
            if (n++ < 1500)
                pc_trace_log(&combat_log,
                             "[g] f%u %s state %u flags %08x timers %u %u %u %u %u %u %u hold %d b390 %u b391 %u cand %08x picked %08x\n",
                             pc_frame, gi.touch_down ? "stylus" : "key", rt_rd16(hero + HERO_STATE), rt_rd32(hero + HERO_GESTURE_FLAGS),
                             rt_rd32(hero + HERO_GESTURE_TIMER + 4 * 0), rt_rd32(hero + HERO_GESTURE_TIMER + 4 * 1),
                             rt_rd32(hero + HERO_GESTURE_TIMER + 4 * 2), rt_rd32(hero + HERO_GESTURE_TIMER + 4 * 3),
                             rt_rd32(hero + HERO_GESTURE_TIMER + 4 * 4), rt_rd32(hero + HERO_GESTURE_TIMER + 4 * 5),
                             rt_rd32(hero + HERO_GESTURE_TIMER + 4 * 6), (int)rt_rd32(hero + HERO_HOLD_TIME),
                             rt_rd16(hero + HERO_HOLD_FLAG0) & 255, rt_rd16(hero + HERO_HOLD_FLAG1) & 255, rt_rd32(hero + HERO_CANDIDATE),
                             rt_rd32(hero + HERO_PICKED));
        }
    }
    PcInput in = pc_input_effective();
    if (!in.move)
        return;
    rt_wr32(hero + HERO_MOVE_DIR, 0);
    rt_wr32(hero + HERO_MOVE_DIR + 4, (uint32_t)sgn_dir(in.move));
    rt_wr32(hero + HERO_MOVE_DIR + 8, 0);
    rt_wr32(hero + HERO_MOVE_DIST,
            (in.walk || climb_wait > 0)
                ? MAG_WALK
                : MAG_RUN); /* looking for a ledge: walk, a run would jump over the short stretch where the probe finds it */
}

/* The action key is a tap in front of the prince (a double tap on the ground: roll, ...), above him (climb a ledge, run up a wall) or in the
   direction of a held move key (jump off a wall); the drop key is a tap below him (let go of a ledge, slide down a wall). The game's own
   gesture handling decides what each tap means in the current state. The tap is kept for a few frames, like a buffered input, until the
   prince changes state, because the state handlers only look at the gesture at certain moments. */
#define ACTION_BUFFER 8 /* frames */
enum { TAP_NONE, TAP_ACTION, TAP_DROP, TAP_UP };
static int pending = TAP_NONE, pending_frames, pending_state;
static int32_t last_dir = -0x1000;
static int prev_drop, prev_climb;

static int on_ground(uint32_t state) {
    return state <= 5 || state == 28;
} /* idle, walk, run, turns, roll: the stylus double tap rolls here */

static void action_press(Cpu *c, uint32_t hero) {
    PcInput in = pc_input_effective();
    int a_edge = in.action && !prev_action, d_edge = in.drop && !prev_drop;
    prev_action = in.action;
    prev_drop = in.drop;
    uint32_t state = rt_rd16(hero + HERO_STATE);
    if (a_edge) {
        pending = TAP_ACTION;
        pending_frames = ACTION_BUFFER;
        pending_state = (int)state;
    }
    int c_edge = in.climb && !prev_climb;
    prev_climb = in.climb;
    if (c_edge)
        pc_trace_log(&climb_log, "[key] f%u state %u move %d fwd %d ref y %d z %d\n", pc_frame, state, in.move,
                     (int)rt_rd32(hero + HERO_MOVE_DIR + 4), (int)rt_rd32(hero + HERO_TAP_REFERENCE + 4),
                     (int)rt_rd32(hero + HERO_TAP_REFERENCE + 8));
    int k_edge = in.attack && !prev_attack;
    prev_attack = in.attack;
    int b_edge = in.block && !prev_block;
    prev_block = in.block;
    block_want = in.block;
    block_hero = hero;
    if (!in.block)
        block_state_seen =
            0; /* the block key held: the block starts when the game looks for it (the combat stance) and lasts as long as the key */
    if (b_edge)
        pc_trace_log(&combat_log, "[block] f%u state %u\n", pc_frame, state);
    if (k_edge) {
        uint32_t o = pick_attack_target(c, hero);
        pc_trace_log(&combat_log, "[attack] f%u state %u target %08x\n", pc_frame, state, o);
        if (o) {
            attack_obj = o;
            attack_frames = 8;
            attack_state = (int)state;
            attack_mode = in.walk ? 2 : 1;
        }
    }
    /* Tap or swipe: the gesture classifier leaves a tap on an object as gesture timer 1 (+ flag 4) and a swipe across it as timer 3 (+ flags 0x16); func_020326f4 accepts both but tells the
       attack code which it was (vt +0xa0 gets "timer 3 was recent"): a swipe is the charge attack (state 19), a tap runs up and slashes (states 8 / 9 / 10). The attack key is a tap,
       with the walk modifier (Shift) it is a swipe. */
    if (attack_frames > 0) {
        if ((int)state != attack_state)
            attack_frames = 0;
        else {
            rt_wr32(hero + HERO_PICKED, attack_obj);
            rt_wr32(hero + HERO_CANDIDATE, attack_obj);
            rt_wr32(hero + HERO_HOLD_TIME, 0);
            rt_wr8(hero + HERO_HOLD_FLAG0, 0);
            rt_wr8(hero + HERO_HOLD_FLAG1, 0);
            if (attack_mode == 2) {
                rt_wr32(hero + HERO_GESTURE_FLAGS, rt_rd32(hero + HERO_GESTURE_FLAGS) | 0x16);
                rt_wr32(hero + HERO_TIMER3, 0);
            } else {
                rt_wr32(hero + HERO_GESTURE_FLAGS, rt_rd32(hero + HERO_GESTURE_FLAGS) | 4);
                rt_wr32(hero + HERO_TIMER1, 0);
            }
            attack_frames--;
        }
    }
    if (c_edge && on_ground(state))
        climb_wait = 40;
    if (climb_wait > 0 && !on_ground(state))
        climb_wait = 0;
    if (climb_wait >
        0) { /* on the ground: ask the game's own ledge probe every frame for a while (it only finds a ledge in a short stretch ahead of the prince) */
        climb_wait--;
        c->r[0] = hero;
        rt_call_original(c, SYM_func_020368f8);
        uint32_t ok = c->r[0];
        if (ok) {
            pc_trace_log(&climb_log, "[direct] f%u state %u probe -> 1 (left %d)\n", pc_frame, state, climb_wait);
            climb_wait = 0;
            c->r[0] = hero;
            c->r[1] = 6;
            rt_call_original(c, SYM_func_0202c648);
            uint32_t vt = rt_rd32(hero), fn = rt_rd32(vt + HEROVTABLE_START_CLIMB);
            c->r[0] = hero;
            if (fn)
                rt_call(c, fn);
        } else if (climb_wait == 0)
            pc_trace_log(&climb_log, "[direct] f%u gave up\n", pc_frame);
        pending = TAP_NONE;
        return;
    }
    if (c_edge) {
        pending = TAP_UP;
        pending_frames = ACTION_BUFFER;
        pending_state = (int)state;
    } /* the climb key: a tap on the ledge above, on the ground as well */
    if (d_edge) {
        pending = TAP_DROP;
        pending_frames = ACTION_BUFFER;
        pending_state = (int)state;
    }
    if (in.drop && pending == TAP_DROP && !on_ground(state)) {
        pending_frames = ACTION_BUFFER;
        pending_state = (int)state;
    } /* held: keep sliding */
    if (pending == TAP_NONE)
        return;
    if (pending_frames <= 0 || (int)state != pending_state || (pending == TAP_DROP && on_ground(state))) {
        pending = TAP_NONE;
        return;
    } /* done, or the game acted on it */
    pending_frames--;
    int32_t facing = (int32_t)rt_rd32(hero + HERO_MOVE_DIR + 4);
    if (facing >= 0x400 || facing <= -0x400)
        last_dir = facing < 0 ? -0x1000 : 0x1000;
    int32_t dir = in.move ? sgn_dir(in.move) : last_dir; /* held direction, else the way the prince faces */
    uint32_t g = rt_rd32(hero + HERO_GESTURE), ref_y = rt_rd32(hero + HERO_TAP_REFERENCE + 4),
             ref_z = rt_rd32(hero + HERO_TAP_REFERENCE + 8);
    uint32_t ty = ref_y, tz = ref_z;
    const char *what;
    if (pending == TAP_DROP) {
        tz = ref_z - 0x3000;
        what = "down";
    } else if (pending == TAP_UP) {
        tz = ref_z + 0x3000;
        what = "climb";
    } else if (!on_ground(state) && !in.move) {
        tz = ref_z + 0x3000;
        what = "up";
    } /* off the ground and no direction held: up (climb, wall run) */
    else {
        ty = ref_y + (uint32_t)(dir < 0 ? -ACTION_REACH : ACTION_REACH);
        what = "ahead/held";
    }
    rt_wr32(hero + HERO_TAP_TARGET, 0);
    rt_wr32(hero + HERO_TAP_TARGET + 4, ty);
    rt_wr32(hero + HERO_TAP_TARGET + 8, tz);
    rt_wr8(g + GESTURE_TAP_FLAG, 1);
    if (pending == TAP_UP && on_ground(state))
        pending_frames = 0; /* ONE tap on the ground: taps on consecutive frames are a double tap, which is a roll */
    rt_wr32(hero + HERO_GESTURE_TIMER + 4 * 6, 0);
    if (pc_env->trace_action)
        fprintf(stderr, "[action] frame %u state %u tap %s dir %d left %d\n", pc_frame, state, what, dir, pending_frames);
    (void)c;
}

/* BOOL func_02032fd4(Hero *this): the block check of the ground states (a touch that starts on the prince); with the block key down its two tests pass */
static void block_check(Cpu *c) {
    uint32_t hero = c->r[0];
    int inject = block_want && hero == block_hero &&
                 (int)rt_rd16(hero + HERO_STATE) != block_state_seen; /* not again while he is already blocking */
    if (inject)
        block_inject = 1;
    uint32_t st0 = rt_rd16(hero + HERO_STATE);
    rt_call_original(c, SYM_func_02032fd4);
    block_inject = 0;
    if (inject) {
        uint32_t st1 = rt_rd16(hero + HERO_STATE);
        pc_trace_log(&combat_log, "[block check] f%u state %u -> %u ret %u\n", pc_frame, st0, st1, c->r[0]);
        if (st1 != st0)
            block_state_seen = (int)st1;
    }
}
/* BOOL func_020a1554(AnimPlayer *p): the animation has finished (bit 0 of +0x88). The block ends when its animation does (the game's own exit, unless the stylus is held on a few other states);
   while the block key is down the prince's animation is reported as not finished, so he keeps the pose */
static void anim_finished(Cpu *c) {
    if (block_want && block_hero && block_state_seen && (int)rt_rd16(block_hero + HERO_STATE) == block_state_seen &&
        c->r[0] == rt_rd32(block_hero + HERO_ANIM_PLAYER)) {
        c->r[0] = 0;
        return;
    }
    rt_call_original(c, SYM_func_020a1554);
}
/* BOOL func_02033298(Hero *this) (vtable +0x190): the prince is in a state that must not be interrupted (the locomotion and the input handlers then leave him alone). The block counts as such
   for the first part of its animation only; with the block key down it always does, so the block lasts as long as the key. */
static void state_locked(Cpu *c) {
    uint32_t hero = c->r[0];
    if (block_want && hero == block_hero && block_state_seen && (int)rt_rd16(hero + HERO_STATE) == block_state_seen) {
        c->r[0] = 1;
        return;
    }
    rt_call_original(c, SYM_func_02033298);
}
static void touch_started(Cpu *c) {
    if (block_inject) {
        c->r[0] = 1;
        return;
    }
    rt_call_original(c, SYM_func_0201dec0);
} /* BOOL func_0201dec0(Gesture *g): the touch began this frame */
static void touch_on_hero(Cpu *c) {
    if (block_inject) {
        c->r[0] = 1;
        return;
    }
    rt_call_original(c, SYM_func_0202ae24);
} /* BOOL func_0202ae24(Hero *this, vec3 *p): is the point (the touch, when it is the zero vector) on the prince */

/* BOOL func_0201e814(Gesture *g): is the touch screen pressed on one of the control regions; the locomotion needs it to continue */
static void gesture_pressed(Cpu *c) {
    uint32_t g = c->r[0];
    if (cur_hero && g == rt_rd32(cur_hero + HERO_GESTURE) &&
        (move_active() || (block_state_seen && pc_input_effective().block && (int)rt_rd16(cur_hero + HERO_STATE) == block_state_seen))) {
        c->r[0] = 1;
        return;
    } /* the block is held as long as the key is down */
    rt_call_original(c, SYM_func_0201e814);
}

/* The game's frame loop (func_0208a844) waits until the VBlank counter reaches the frame period (a halfword at 0x0212898a, set to 2 by every scene: 30 frames a second),
   runs its update lists with dt = counter / 60 s and starts over. A period of 1 gives 60 updates a second with half the time step. */
static void frame_loop(Cpu *c) {
    static int want = -1;
    if (want < 0) {
        const char *e = pc_env->period;
        want = e ? atoi(e) : 0;
    }
    if (want > 0)
        rt_wr16(GLOBAL_FRAME_PERIOD, (uint16_t)want);
    rt_call_original(c, SYM_func_0208a844);
}

void hle_init_control(void) {
    hle_register(SYM_func_0208a844, frame_loop);
    if (pc_env->nokeycontrol)
        return;
    hle_register(SYM_func_020368f8, ledge_probe);
    hle_register(SYM_func_02033298, state_locked);
    hle_register(SYM_func_020a1554, anim_finished);
    hle_register(SYM_func_02032fd4, block_check);
    hle_register(SYM_func_0201dec0, touch_started);
    hle_register(SYM_func_0202ae24, touch_on_hero);
    hle_register(SYM_func_0203126c, hero_intent);
    hle_register(SYM_func_0201e814, gesture_pressed);
}
