/*
 * pic_enh.c - see pic_enh.h
 * SPDX-License-Identifier: Apache-2.0
 */
#include "pic_enh.h"

/* one scratch pixel: R, G, B as 8 bit and the luminance */
struct px { uint8_t r, g, b, y; };

size_t pic_enh_scratch(int w)
{
    return w > 0 ? (size_t)3 * (size_t)w * sizeof(struct px) : 0;
}

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static inline struct px unpack(uint16_t v)
{
    struct px p;
    unsigned r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
    p.r = (uint8_t)((r << 3) | (r >> 2));
    p.g = (uint8_t)((g << 2) | (g >> 4));
    p.b = (uint8_t)((b << 3) | (b >> 2));
    p.y = (uint8_t)((2 * p.r + 5 * p.g + p.b + 4) >> 3);
    return p;
}

static inline uint16_t pack(int r, int g, int b)
{
    /* nearest 5 / 6 bit level; exact inverse of unpack() (a bare shift would raise bright levels) */
    r = (clampi(r, 0, 255) * 31 + 127) / 255;
    g = (clampi(g, 0, 255) * 63 + 127) / 255;
    b = (clampi(b, 0, 255) * 31 + 127) / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void load_row(struct px *dst, const uint16_t *src, int w)
{
    for (int x = 0; x < w; x++)
        dst[x] = unpack(src[x]);
}

/* 65536 / n for the sigma filter's mean over n = 1..9 pixels */
static const uint16_t recip[10] = { 0, 65535, 32768, 21845, 16384, 13107, 10923, 9362, 8192, 7282 };

/* the rows above, at and below y, edges replicated: ring slots a, b, c */
static void sigma_row(uint16_t *out, const struct px *a, const struct px *b, const struct px *c,
                      int w, int T)
{
    for (int x = 0; x < w; x++) {
        int xl = x > 0 ? x - 1 : 0, xr = x < w - 1 ? x + 1 : w - 1;
        const struct px *rows[3] = { a, b, c };
        int yc = b[x].y, n = 0, sr = 0, sg = 0, sb = 0;
        for (int r = 0; r < 3; r++) {
            const int xs[3] = { xl, x, xr };
            for (int k = 0; k < 3; k++) {
                const struct px *p = &rows[r][xs[k]];
                int d = p->y - yc;
                if (d < 0) d = -d;
                if (d <= T) {
                    n++; sr += p->r; sg += p->g; sb += p->b;
                }
            }
        }
        /* the centre always counts (d = 0), so n >= 1 */
        out[x] = pack((sr * recip[n] + 32768) >> 16, (sg * recip[n] + 32768) >> 16,
                      (sb * recip[n] + 32768) >> 16);
    }
}

static void sharpen_row(uint16_t *out, const struct px *a, const struct px *b, const struct px *c,
                        int w, int gain, int core)
{
    for (int x = 0; x < w; x++) {
        int xl = x > 0 ? x - 1 : 0, xr = x < w - 1 ? x + 1 : w - 1;
        const struct px *rows[3] = { a, b, c };
        const int xs[3] = { xl, x, xr };
        int sum = 0, mn = 255, mx = 0;
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 3; k++) {
                int y = rows[r][xs[k]].y;
                int wgt = (r == 1 ? 2 : 1) * (k == 1 ? 2 : 1);        /* binomial 1 2 1 */
                sum += wgt * y;
                if (y < mn) mn = y;
                if (y > mx) mx = y;
            }
        int yc = b[x].y, d = yc - ((sum + 8) >> 4), e;
        e = d > core ? d - core : d < -core ? d + core : 0;
        int delta = (gain * e) / 16;                                  /* rounds toward zero */
        /* no halo: the new luminance stays inside what the neighbourhood already has */
        delta = clampi(delta, mn - yc, mx - yc);
        out[x] = pack(b[x].r + delta, b[x].g + delta, b[x].b + delta);
    }
}

/* one pass over the image: fn builds output row y from the original rows y-1, y, y+1 */
typedef void (*row_fn)(uint16_t *out, const struct px *a, const struct px *b, const struct px *c,
                       int w, int p1, int p2);

static void sigma_adapter(uint16_t *o, const struct px *a, const struct px *b, const struct px *c,
                          int w, int p1, int p2)
{
    (void)p2;
    sigma_row(o, a, b, c, w, p1);
}

static void pass(uint16_t *img, int w, int h, int stride, struct px *ring, row_fn fn, int p1, int p2)
{
    struct px *slot[3] = { ring, ring + w, ring + 2 * w };
    /* slot[0] = row y-1, slot[1] = row y, slot[2] = row y+1; at the edges the row repeats */
    load_row(slot[1], img, w);
    for (int x = 0; x < w; x++)
        slot[0][x] = slot[1][x];
    if (h > 1)
        load_row(slot[2], img + stride, w);
    else
        for (int x = 0; x < w; x++)
            slot[2][x] = slot[1][x];
    for (int y = 0; y < h; y++) {
        fn(img + (size_t)y * stride, slot[0], slot[1], slot[2], w, p1, p2);
        struct px *t = slot[0];                       /* rotate; the old top row is refilled */
        slot[0] = slot[1];
        slot[1] = slot[2];
        slot[2] = t;
        if (y + 2 < h)
            load_row(slot[2], img + (size_t)(y + 2) * stride, w);
        else
            for (int x = 0; x < w; x++)
                slot[2][x] = slot[1][x];
    }
}

int pic_enh_rgb565(uint16_t *img, int w, int h, int stride_px, const struct pic_enh_cfg *c, void *scratch)
{
    if (!img || !c || !scratch || w < 2 || h < 2 || stride_px < w || ((uintptr_t)scratch & 3))
        return -1;
    struct px *ring = (struct px *)scratch;
    if (c->sigma_t)
        pass(img, w, h, stride_px, ring, sigma_adapter, c->sigma_t, 0);
    if (c->gain)
        pass(img, w, h, stride_px, ring, sharpen_row, c->gain, c->core);
    return 0;
}

void pic_enh_cfg_for_quality(int q, struct pic_enh_cfg *c)
{
    /* defaults from tools/enh_tune.py on synthetic maps; re-tune on real frames */
    c->gain = 20;
    c->core = 3;
    c->sigma_t = q <= 0 ? 8 : q < 30 ? 12 : q < 50 ? 10 : q < 70 ? 8 : 6;
}
