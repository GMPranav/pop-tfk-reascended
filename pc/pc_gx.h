/* Between the 3D engine (gx*.c), the 2D compositor (gfx2d.c) and the modules around them. The calls the rest of the port makes
   are in pc.h. */
#ifndef PC_GX_H
#define PC_GX_H
#include <stdint.h>

/* The boss arena draws its two halves with two cameras in alternating frames. What the 3D engine saw in the latest frame, for the
   compositor's choice of screen layout (gfx2d.c) and its traces: */
extern volatile unsigned pc_gx_npolys, pc_gx_toptex;
extern volatile unsigned pc_gx_rig_frame, pc_gx_rig_matches; /* last frame whose two cameras matched the arena's rig, and how well */
extern volatile int pc_gx_cam, pc_gx_cam_ok;                 /* which of the two cameras (1 = the upper one) drew the latest 3D frame */
extern volatile unsigned pc_gx_topcam_frame;                 /* last frame drawn by the upper camera */
extern volatile float pc_gx_mean_vy;                         /* mean view-space height of the last 3D frame */

/* set by the compositor, read by the 3D engine */
extern volatile int pc_gx_narrow; /* the scenes swap screens every frame (boss arena): the 3D frame stays 4:3 */
extern volatile int pc_gx_arena;  /* the game's dual screen routine is on (the arena and the cutscenes of its fight): 4:3 as well */

const uint32_t *pc_gx_cam3d(int cam, unsigned *serial); /* the last frame of one arena camera, 0 if there is none */
void pc_gx_cam3d_reset(void);
const uint32_t *pc_gx_cut3d(void); /* the frame of the arena fight's end cutscene, 0 if there is none */

extern int pc_persp_patched;     /* the game's last perspective call was widened to 16:9 (widescreen.c) */
extern volatile int pc_dump_req; /* F9 in the window: write this frame's polygons to polydump.txt */
void pc_gx_tick(void);           /* once per VBlank, on the clock thread: show the next held frame */

#endif
