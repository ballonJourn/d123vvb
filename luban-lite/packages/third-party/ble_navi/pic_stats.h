/*
 * pic_stats.h - rate of the pictures the phone delivers, over the last
 * PIC_STATS_N pictures. Platform neutral (host test: tools/pic_stats_test.c).
 *
 * For each completed picture the receiver records:
 *   t_start  first packet (num 0) received, ms
 *   t_done   last packet received, ms
 *   bytes    JPEG size
 *   w, h     JPEG size from its SOF segment (0 when not found)
 * From these:
 *   fps      (pictures - 1) / (t_done[last] - t_done[first])   delivered rate
 *   link     sum(bytes) / sum(t_done - t_start)                 speed while sending
 *   gap      mean of t_start[i] - t_done[i-1]                   idle time between pictures
 *   bpp      bytes per 1000 pixels, the JPEG compression the phone achieves
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef PIC_STATS_H
#define PIC_STATS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PIC_STATS_N 16

struct pic_sample {
    uint32_t t_start, t_done, bytes;
    uint16_t w, h;
};

struct pic_stats {
    struct pic_sample s[PIC_STATS_N];
    uint8_t head, n;            /* s[head] is the next slot to write */
};

struct pic_rate {
    uint32_t pics;              /* samples used                         */
    uint32_t fps_x10;           /* delivered pictures per 10 s          */
    uint32_t link_Bps;          /* bytes/s while a picture is in flight */
    uint32_t gap_ms;            /* mean idle time between pictures      */
    uint32_t xfer_ms;           /* mean time to receive one picture     */
    uint32_t bytes;             /* mean picture size                    */
    uint32_t bytes_per_kpx;     /* bytes per 1000 pixels (0: no size)   */
};

void pic_stats_reset(struct pic_stats *ps);
void pic_stats_add(struct pic_stats *ps, uint32_t t_start, uint32_t t_done,
                   uint32_t bytes, uint16_t w, uint16_t h);
/* rate over the newest `last` samples (0 = all kept); 0 when fewer than 2 */
int pic_stats_rate(const struct pic_stats *ps, unsigned last, struct pic_rate *r);
/* width/height from the first SOFn of a JPEG; 0 ok, -1 not found */
int pic_jpeg_size(const uint8_t *p, uint32_t n, uint16_t *w, uint16_t *h);
/* The IJG (libjpeg) quality, 1..100, whose luminance quantisation table is closest
 * to the first DQT table 0 of the JPEG; *exact = 1 when it is identical. 0 when
 * there is no 8 bit table. The board's "q" is this quality + 100 (the phone may
 * not use IJG tables: then *exact is 0 and the number is only a guide). */
int pic_jpeg_quality(const uint8_t *p, uint32_t n, int *exact);

#ifdef __cplusplus
}
#endif
#endif
