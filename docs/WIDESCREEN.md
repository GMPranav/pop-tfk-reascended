# Widescreen (16:9): status and what a real implementation needs

**Status: parked.** The game's logic is rooted in 256x192 at too many levels for the recompilation layer to widen it
cleanly. The code is still in the tree behind `PC_WIDE_EXPERIMENTAL=1` (with `PC_SCREENMODE=2`); the launcher offers only
*Standard 4:3 (a layout per scene)* and *Classic (both screens stacked)*. A saved `ScreenMode=2` is treated as 4:3.

The 4:3 layouts (logo = top only, menus = both screens pillarboxed, loading / map / level = bottom only) work and stay.

## What the experiment does (all still in the code)

| Part | Where | Notes |
|---|---|---|
| Per-scene layout classes (BOTH / TOP / BOTTOM / WIDE) | `pc/gfx2d.c` `pc_gfx_render_frame`, `pc/layout.c` | blank-screen rule + 3D layer presence, hysteresis |
| Wide 3D render target (342 DS px) | `pc/gx.c` (`fw`, `wide_now`, `emit_poly` offset 43 px) | same pixel scale, more world to both sides |
| 2D layers centred, backdrop layers mirror-extended | `pc/gfx2d.c` `widen()` | HUD and text boxes stay in the 4:3 area |
| Sprites in the side areas | `pc/gfx2d.c` `spr_xlimit`, `layer_wide` | OAM x is 9 bit: only up to 256 + side width |
| Camera aspect patch | `pc/widescreen.c`: `persp_widen` (`MTX_PerspectiveW` aspect), `camera_ctor` (`func_02099124`, `+0xbc`), `camera_project` (`func_020b07a4`, `+0xf4`) | 0x1555 -> 0x1c71 |
| Stylus mapping | `pc/layout.c` `pc_layout_touch`, `pc/widescreen.c` `tp_result` (hooks `TP_GetCalibratedResult`), `pc/gfx2d.c` `pc_ui_mask` | see below |

## What does not work, and why

1. **Stylus picks on the far side areas.** The touch panel reports 0..255; the hook can hand the game an x beyond that
   (it reaches the point the game's rectangle tests read), but the map's node picking never accepts a tap on a node drawn
   beyond the 4:3 area (the green node at the right edge of the world map). Measured on the map with the camera at rest:
   a node drawn at DS x = 237 accepts taps in about 210..245 (centre ~227), the left node accepts 15..45 and rejects 60; so the
   pick frame is neither the 4:3 frame (1.0) nor the compressed one (0.75), roughly 0.9 of the offset from the centre, and
   nodes past x = 255 are not reachable by any tap. The picking is CPU-side math (no `POS_TEST`; `BOX_TEST` is used once or
   twice per frame) that has not been found.
2. **Culling at the 4:3 boundary.** Level geometry pops in at the 4:3 distance. Patching the camera aspect only adds ~10-15
   polygons per frame; the submitted polygon count does not react to large fov / aspect changes, so the main cull is
   something else (per-object bounding tests, area / room activation).
3. **Objects and UI anchored in DS coordinates.** HUD sprites (arrows, buttons, the stylus tutorial marker), text boxes and
   the tutorial indicator sit at fixed OAM coordinates; hit rectangles (e.g. the map's scroll arrows, `func_0201dcac`
   = point-in-rect with the rect at `+4..+0x10`) are in 256x192 too. Anything the game places at x >= 299 cannot be
   represented in the 9-bit OAM x.
4. **Camera follow / scroll limits** are tuned for the 4:3 view (the map camera scrolls back to centre on its own; the
   node set shown depends on it).

## What a proper implementation would need (for the decompilation stage)

Work through these once the relevant game code is understood as source rather than as lifted C:

1. **One screen-size constant set.** Find every use of 256 / 192 / 128 / 96 as a *screen* size (viewport commands, NDC ->
   pixel conversions, clamps of the touch position, OAM position wrapping, sprite visibility tests), and replace them with
   a screen-description struct (`width`, `height`, `left margin`). The recompilation could not do this: those constants are
   immediates inside hundreds of lifted functions.
2. **Camera and projection.** One place builds the projection (`func_020b07a4` -> `func_020c3b78` -> `G3i_PerspectiveW_` ->
   `MTX_PerspectiveW`); the camera object keeps the aspect at `+0xf4` and `+0xbc`. A decompiled camera should take the
   aspect from the screen struct and widen the frustum from the same value for rendering, picking, and culling.
3. **Culling / activation.** Find where objects are activated or skipped by distance or frustum (search for readers of the
   camera's planes, the per-object visibility flag, and the level's area/room tables) and drive them from the wide frustum.
   Needed so nothing pops at the 4:3 edge. Useful starting points: `BOX_TEST` users, `PC_POLYLOG=1`, the ring dump
   (`PC_DUMPRING=file`, entry order of the last 65,536 guest function calls) compared between scenes.
4. **Picking.** The map node pick and the hero gesture code convert the stylus to the world in the game's own frame. After
   (2) the touch position should be converted with the same projection (ray from the wide camera), not by a fixed
   remap; the touch panel result type must carry x beyond 255 (u16 in the game's stylus struct, already so).
5. **HUD anchoring.** Give each HUD element an anchor (left / right / centre) so arrows, the pause button and the
   tutorial marker sit at the real edges; their hit rectangles move with them. Text boxes and menus stay centred.
6. **Sprites.** Widen the OAM positions handling: either a shadow OAM with 16-bit x, or draw sprites from game object
   data directly instead of through the 9-bit hardware format.
7. **2D layers.** Backdrop layers (sky, far hills) need either wider source maps or the mirror extension used here.

## Debug switches that were used

`PC_TRACE_PERSP`, `PC_POLYLOG`, `PC_NOPERSP`, `PC_TESTASPECT=n`, `PC_TESTFOV=n`, `PC_TRACE_TOUCH`, `PC_TRACE_RECT`
(point-in-rect tests: rect and point), `PC_TRACE_POS` (`POS_TEST` results), `PC_DUMPRING=file`, `PC_TRACE_FN=addr,...`,
`PC_WATCHR=addr,len`. Test recipe for the map: `tools/playtest.py` style run with the user save, taps `800-840:128,22`,
`1200-1240:128,23`, `1600-1640:128,78` get to the world map; a tap at `191,100` around frame 2320 moves the prince to
the second node; the arrow hold at `34,156` scrolls the camera. The detailed measurements are in `DECOMP.md`
("Widescreen" sections).
