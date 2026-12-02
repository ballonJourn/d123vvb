/*
 * pic_tune.c - see pic_tune.h
 * SPDX-License-Identifier: Apache-2.0
 */
#include <string.h>
#include "pic_tune.h"

static uint32_t px(const struct pic_size *s) { return (uint32_t)s->w * s->h; }

void pic_tune_init(struct pic_tune *t, const struct pic_tune_cfg *cfg)
{
    memset(t, 0, sizeof(*t));
    t->cfg = *cfg;
    uint32_t W = cfg->max_w & ~15u, H = cfg->max_h & ~15u;
    uint32_t min_w = cfg->min_w < 16 ? 16 : cfg->min_w;
    if (W < 16 || H < 16) {
        W = 16; H = 16;
    }
    /* every multiple-of-16 size whose aspect is within PIC_TUNE_ASPECT_PCT of
     * W:H, one height per width (the closest), ascending */
    for (uint32_t w = (min_w + 15) & ~15u; w <= W && t->n_sizes < PIC_TUNE_MAX_SIZES; w += 16) {
        uint32_t best_h = 0, best_err = 0xFFFFFFFFu;
        for (uint32_t h = 16; h <= H; h += 16) {
            /* |w/h - W/H| / (W/H) = |w*H - W*h| / (W*h) */
            uint32_t a = w * H, b = W * h;
            uint32_t err = (a > b ? a - b : b - a) * 1000u / b;   /* per mille */
            if (err < best_err) { best_err = err; best_h = h; }
        }
        if (best_h && best_err <= PIC_TUNE_ASPECT_PCT * 10u) {
            t->sizes[t->n_sizes].w = (uint16_t)w;
            t->sizes[t->n_sizes].h = (uint16_t)best_h;
            t->n_sizes++;
        }
    }
    if (!t->n_sizes || t->sizes[t->n_sizes - 1].w != W || t->sizes[t->n_sizes - 1].h != H) {
        if (t->n_sizes == PIC_TUNE_MAX_SIZES)
            t->n_sizes--;
        t->sizes[t->n_sizes].w = (uint16_t)W;     /* the configured size is always there */
        t->sizes[t->n_sizes].h = (uint16_t)H;
        t->n_sizes++;
    }
    t->cur = (uint8_t)(t->n_sizes - 1);
}

uint16_t pic_tune_on_picture(struct pic_tune *t, uint16_t w, uint16_t h)
{
    const struct pic_size *c = &t->sizes[t->cur];
    if (w == c->w && h == c->h) {
        t->pending = 0;
        if (t->pics_at_cur < 0xFFFF)
            t->pics_at_cur++;
    }
    /* another size: the phone has not switched yet (or ignores AAA6) */
    return t->pics_at_cur;
}

uint32_t pic_tune_predict(const struct pic_tune *t, const struct pic_rate *r, unsigned i)
{
    if (!r->pics || !r->link_Bps || i >= t->n_sizes)
        return 0;
    uint32_t p_now = px(&t->sizes[t->cur]), p = px(&t->sizes[i]);
    uint32_t var = r->bytes > PIC_TUNE_JPEG_FIXED ? r->bytes - PIC_TUNE_JPEG_FIXED : 0;
    uint64_t bytes = PIC_TUNE_JPEG_FIXED + (uint64_t)var * p / p_now;
    /* time per picture in us: gap + bytes / link */
    uint64_t us = (uint64_t)r->gap_ms * 1000u + bytes * 1000000u / r->link_Bps;
    return us ? (uint32_t)(10000000ull / us) : 0;
}

int pic_tune_decide(struct pic_tune *t, const struct pic_rate *r, uint32_t now_ms,
                    uint16_t *w, uint16_t *h)
{
    uint32_t target = t->cfg.target_fps_x10;
    if (!target || t->n_sizes < 2)
        return 0;
    if (t->pending) {
        /* the phone has not sent the asked size for 3 hold times: count it,
         * stop waiting; with pics_at_cur 0 nothing more is decided until
         * pictures of the asked size arrive */
        if (now_ms - t->last_change_ms > 3u * t->cfg.hold_ms + 1000u) {
            t->pending = 0;
            t->not_taken++;
        }
        return 0;
    }
    if (t->pics_at_cur < PIC_TUNE_MIN_PICS || r->pics < PIC_TUNE_MIN_PICS)
        return 0;
    if (t->changes && now_ms - t->last_change_ms < t->cfg.hold_ms)
        return 0;

    /* the measured rate at the current size decides the direction:
     *   below 95 % of the target  -> largest smaller size predicted >= 105 %
     *   above 115 % of the target -> largest bigger size predicted  >= 110 % */
    uint32_t meas = r->fps_x10;
    int next = -1;
    if (meas * 100u < target * 95u) {
        for (int i = (int)t->cur - 1; i >= 0; i--) {
            if (pic_tune_predict(t, r, (unsigned)i) * 100u >= target * 105u) {
                next = i;
                break;
            }
        }
        if (next < 0 && t->cur > 0)
            next = 0;                       /* nothing reaches it: smallest */
    } else if (meas * 100u > target * 115u) {
        for (int i = (int)t->n_sizes - 1; i > (int)t->cur; i--) {
            if (pic_tune_predict(t, r, (unsigned)i) * 100u >= target * 110u) {
                next = i;
                break;
            }
        }
    }
    if (next < 0 || next == (int)t->cur)
        return 0;
    t->pred_fps_x10 = pic_tune_predict(t, r, (unsigned)next);
    t->cur = (uint8_t)next;
    t->pending = 1;
    t->pics_at_cur = 0;
    t->last_change_ms = now_ms;
    t->changes++;
    *w = t->sizes[next].w;
    *h = t->sizes[next].h;
    return 1;
}
