#ifndef PC_IMGPROC_H
#define PC_IMGPROC_H
/* separable Lanczos-3 upsampling of a w x h plane with ch interleaved channels by an integer factor S (<= 8); returns w*S x h*S (malloc) */
float *img_upsample(const float *src, int w, int h, int ch, int S, int periodic);
/* 3x3 edge-preserving smoothing of an interleaved RGB plane (removes palette dithering / quantisation noise) */
void img_bilateral(float *c, int w, int h, int periodic, float sigma, float *out);
void img_blur_planes(const float *src, float *dst, int w, int h, int ch, float sigma, int periodic);
/* smooths along the local edge direction (structure tensor) so the staircase of 1 pixel art becomes a clean line; gain scales values to 0..255, S = upscale factor */
void img_dir_smooth(float *img, int w, int h, int ch, float gain, int S, int periodic);
#endif
