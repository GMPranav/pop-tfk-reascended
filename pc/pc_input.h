/* Input layer declarations (input.c): the DS buttons, the stylus and the prince controls as PcInput. Kept out of pc.h so that changing them
   does not rebuild every file. */
#ifndef PC_INPUT_H
#define PC_INPUT_H
#include <stdint.h>
enum {
    PC_KEY_A = 1,
    PC_KEY_B = 2,
    PC_KEY_SELECT = 4,
    PC_KEY_START = 8,
    PC_KEY_RIGHT = 16,
    PC_KEY_LEFT = 32,
    PC_KEY_UP = 64,
    PC_KEY_DOWN = 128,
    PC_KEY_R = 256,
    PC_KEY_L = 512,
    PC_KEY_X = 1024,
    PC_KEY_Y = 2048
};
typedef struct PcInput {
    uint32_t buttons;
    int touch_down;
    int touch_x, touch_y;
    int move, walk, action, drop, climb, attack, block;
} PcInput; /* move: -1 left, 0, +1 right; walk: slow modifier; action: the action key is held */
extern PcInput pc_input;
extern uint32_t pc_sync_base;     /* frame the level started at (PC_SYNC=hero), 0 = not yet */
PcInput pc_input_effective(void); /* pc_input plus scripted test input (PC_SCRIPT / PC_TOUCH) */
uint32_t pc_input_keyinput(void);
uint32_t pc_input_extkeyin(void);
#endif
/* touch */
/* touch */
