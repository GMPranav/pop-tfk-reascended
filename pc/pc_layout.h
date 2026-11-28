/* Per-scene screen layout (16:9 window). gfx2d.c classifies every frame; layout.c turns the class into rectangles for the window / screenshots. */
#ifndef PC_LAYOUT_H
#define PC_LAYOUT_H
#include <stdint.h>

enum { PC_LAYOUT_BOTH, PC_LAYOUT_TOP, PC_LAYOUT_BOTTOM, PC_LAYOUT_WIDE };
/* mode: BOTH = both screens stacked in the centre (menus, story), TOP = only the top screen (Ubisoft logo), BOTTOM = only the bottom screen
   (loading), WIDE = only the bottom screen with the 3D scene rendered 16:9 (levels, the map). scale = output pixels per DS pixel. */
typedef struct {
    int mode, scale, up_w, lo_w, h, wide_upper;
} PcFrameInfo;
typedef struct {
    int src, sx, sy, sw, sh, dx, dy, dw, dh;
} PcBlit; /* src 0 = upper buffer, 1 = lower buffer */

extern int pc_canvas_w, pc_canvas_h; /* the window's logical canvas: 1280x720 (16:9), or 256x384 with Widescreen=0 */
#define PC_LOGICAL_W pc_canvas_w
#define PC_LOGICAL_H pc_canvas_h
#define PC_FRAME_MAX_W (342 * 4) /* widest buffer: widescreen at the highest render scale */

int pc_screen_mode(
    void); /* 0 classic stacked pair, 1 scene layouts at 4:3, 2 scene layouts at 16:9 (config ScreenMode, env PC_SCREENMODE) */
void pc_layout_init(void); /* sets the canvas size for the screen mode */
void pc_gfx_render_frame(uint32_t *upper, uint32_t *lower,
                         PcFrameInfo *info);               /* gfx2d.c: both screens (+ the layout class) at pc_gx_scale() */
int pc_layout_blits(const PcFrameInfo *fi, PcBlit out[2]); /* rectangles on the PC_LOGICAL canvas; returns how many */
int pc_layout_touch(const PcFrameInfo *fi, int lx, int ly, int *tx,
                    int *ty); /* canvas point -> DS stylus position; 0 when outside the touch screen */
void pc_layout_compose(const PcFrameInfo *fi, const uint32_t *upper, const uint32_t *lower, uint32_t *dst, int dw,
                       int dh); /* software version of the above (screenshots) */
#endif
