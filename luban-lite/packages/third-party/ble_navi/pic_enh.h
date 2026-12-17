/*
 * pic_enh.h - sharpen and clean a decoded navigation picture (RGB565, in place)
 *
 * A map is flat areas, thin lines and small text. Low-q JPEG leaves noise next
 * to every line and edge, and the 1.7x stretch to the screen blurs the rest.
 * Two steps, integer only, working on a 3x3 window of the luminance:
 *
 *  1. sigma filter: a pixel is replaced by the mean of the neighbours whose
 *     luminance is within sigma_t of its own. Noise below sigma_t goes, an edge
 *     higher than sigma_t is not touched (a line is not smeared).
 *  2. edge sharpening: detail = luminance - 3x3 blur; only the part above
 *     `core` is boosted by gain/16, so flat areas stay flat; the result never
 *     leaves the range of the 3x3 neighbourhood, which makes halos impossible.
 *     The same change is added to R, G and B (the hue stays).
 *
 * The image is rewritten row by row; the unmodified rows the window needs are
 * kept in a scratch buffer of pic_enh_scratch(w) bytes (12 bytes per column).
 * Platform neutral: no allocation, no libc besides nothing. Host-tested in
 * tools/pic_enh_test.c, tuned on real frames with tools/enh_tune.py.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef PIC_ENH_H
#define PIC_ENH_H

#include <stddef.h>
#include <stdint.h>

struct pic_enh_cfg {
    uint8_t sigma_t;   /* sigma filter threshold on the 8 bit luminance, 0 = step 1 off */
    uint8_t gain;      /* sharpening in 1/16 (16 = detail x2 ... 0 = step 2 off) */
    uint8_t core;      /* detail below this is left alone (noise), 8 bit luminance */
};

/* bytes of scratch pic_enh_rgb565() needs for a picture w pixels wide */
size_t pic_enh_scratch(int w);

/* enhance img (w x h RGB565, rows stride_px pixels apart) in place.
 * scratch: pic_enh_scratch(w) bytes, 4-byte aligned. 0 when done, -1 on bad arguments. */
int pic_enh_rgb565(uint16_t *img, int w, int h, int stride_px, const struct pic_enh_cfg *c,
                   void *scratch);

/* settings for a JPEG of this IJG quality (pic_jpeg_quality(); 0 = unknown):
 * the lower the quality, the stronger the noise filter */
void pic_enh_cfg_for_quality(int jpeg_quality, struct pic_enh_cfg *c);

#endif
