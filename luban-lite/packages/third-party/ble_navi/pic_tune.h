/*
 * pic_tune.h - choose the picture size asked from the phone (AAA6) so that
 * the delivered frame rate reaches a target. Platform neutral (host test:
 * tools/pic_tune_test.c).
 *
 * Model, from the measured pictures at the current size (pic_stats):
 *   time per picture = gap + bytes / link
 *   bytes(size)      = JPEG_FIXED + (bytes_now - JPEG_FIXED) * pixels / pixels_now
 * gap and link are what the phone and the radio give us and do not depend on
 * the size; JPEG_FIXED is the header/table part that does not shrink. The
 * tuner keeps q and picks the largest size (multiples of 16, aspect within
 * PIC_TUNE_ASPECT_PCT of the configured one) whose predicted rate reaches
 * the target, with hysteresis and a hold time so it does not oscillate.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef PIC_TUNE_H
#define PIC_TUNE_H

#include <stdint.h>
#include "pic_stats.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PIC_TUNE_JPEG_FIXED   600u  /* bytes of a JPEG that do not scale with pixels */
#define PIC_TUNE_ASPECT_PCT   3u    /* candidate w/h within 3 % of the configured w/h */
#define PIC_TUNE_MIN_PICS     5u    /* pictures at the current size before deciding */
#define PIC_TUNE_MAX_SIZES    48

struct pic_tune_cfg {
    uint16_t target_fps_x10;    /* 0 = tuner off                        */
    uint16_t max_w, max_h;      /* largest size (the configured one)    */
    uint16_t min_w;             /* smallest width it may go to          */
    uint32_t hold_ms;           /* at least this long between changes   */
};

struct pic_size { uint16_t w, h; };

struct pic_tune {
    struct pic_tune_cfg cfg;
    struct pic_size sizes[PIC_TUNE_MAX_SIZES];  /* ascending by pixels */
    uint8_t  n_sizes;
    uint8_t  cur;               /* index of the size asked for          */
    uint8_t  pending;           /* asked, phone not yet sending it      */
    uint16_t pics_at_cur;       /* pictures received at sizes[cur]      */
    uint32_t last_change_ms;
    uint32_t changes;
    uint32_t not_taken;         /* asked sizes the phone never sent     */
    /* last prediction, for the log */
    uint32_t pred_fps_x10;
};

/* build the size ladder; the start size is the largest (cfg max_w x max_h) */
void pic_tune_init(struct pic_tune *t, const struct pic_tune_cfg *cfg);
/* a picture of w x h arrived; returns the number of pictures at the current size */
uint16_t pic_tune_on_picture(struct pic_tune *t, uint16_t w, uint16_t h);
/*
 * Decide after a picture. r = rate over the pictures at the current size
 * (pic_stats_rate(ps, pics_at_cur)). Returns 1 and fills *w and *h when a new
 * size should be asked from the phone, 0 otherwise.
 */
int pic_tune_decide(struct pic_tune *t, const struct pic_rate *r, uint32_t now_ms,
                    uint16_t *w, uint16_t *h);
/* predicted fps x10 for size index i with the rate measured at the current size */
uint32_t pic_tune_predict(const struct pic_tune *t, const struct pic_rate *r, unsigned i);

#ifdef __cplusplus
}
#endif
#endif
