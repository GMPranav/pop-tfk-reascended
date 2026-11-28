/* Neural super-resolution forward inference engine for TFK texture remaster.
   Loads compact trained weights (tfk_tex_model.bin) and runs forward inference
   in pure C/C++ without external libraries.
*/
#ifndef PC_TEXNEURAL_H
#define PC_TEXNEURAL_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Attempts to load the neural model from file. Returns 1 on success, 0 on failure. */
int pc_texneural_init(const char *model_path);

/* Returns 1 if a neural model is loaded and ready, 0 otherwise. */
int pc_texneural_available(void);

/* Returns the scale factor of the loaded model (e.g. 4 or 2). */
int pc_texneural_scale(void);

/* Enhances an RGB image using the neural model:
   rgb: w * h * 3 floats in [0, 255]
   alpha: w * h floats in [0, 1]
   w, h: native DS dimensions
   S: desired scale factor (4 or 2)
   periodic: 1 if tiling texture, 0 otherwise
   cutout: 1 if 1-bit alpha format (DS formats 2, 3, 4)
   has_alpha: output flag (1 if alpha is not fully opaque)
   Returns newly allocated (w*S)*(h*S)*4 RGBA8 buffer.
*/
uint8_t *pc_texneural_enhance(const float *rgb, const float *alpha, int w, int h, int S, int periodic, int cutout, int *has_alpha);

/* Frees loaded model memory. */
void pc_texneural_cleanup(void);

#ifdef __cplusplus
}
#endif

#endif /* PC_TEXNEURAL_H */
