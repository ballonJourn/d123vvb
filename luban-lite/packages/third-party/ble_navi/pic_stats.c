/*
 * pic_stats.c - see pic_stats.h
 * SPDX-License-Identifier: Apache-2.0
 */
#include <string.h>
#include "pic_stats.h"

void pic_stats_reset(struct pic_stats *ps)
{
    memset(ps, 0, sizeof(*ps));
}

void pic_stats_add(struct pic_stats *ps, uint32_t t_start, uint32_t t_done,
                   uint32_t bytes, uint16_t w, uint16_t h)
{
    struct pic_sample *s = &ps->s[ps->head];
    s->t_start = t_start;
    s->t_done = t_done;
    s->bytes = bytes;
    s->w = w;
    s->h = h;
    ps->head = (uint8_t)((ps->head + 1) % PIC_STATS_N);
    if (ps->n < PIC_STATS_N)
        ps->n++;
}

/* i = 0 oldest of the newest `cnt` samples */
static const struct pic_sample *nth(const struct pic_stats *ps, unsigned cnt, unsigned i)
{
    unsigned idx = (ps->head + PIC_STATS_N - cnt + i) % PIC_STATS_N;
    return &ps->s[idx];
}

int pic_stats_rate(const struct pic_stats *ps, unsigned last, struct pic_rate *r)
{
    memset(r, 0, sizeof(*r));
    unsigned cnt = (last == 0 || last > ps->n) ? ps->n : last;
    if (cnt < 2)
        return 0;
    const struct pic_sample *a = nth(ps, cnt, 0), *z = nth(ps, cnt, cnt - 1);
    uint32_t span = z->t_done - a->t_done;      /* unsigned: wraps correctly */
    uint64_t bytes = 0, xfer = 0, gap = 0, kpx_bytes = 0, kpx = 0;
    for (unsigned i = 0; i < cnt; i++) {
        const struct pic_sample *s = nth(ps, cnt, i);
        bytes += s->bytes;
        xfer += s->t_done - s->t_start;
        if (i)
            gap += s->t_start - nth(ps, cnt, i - 1)->t_done;
        if (s->w && s->h) {
            kpx_bytes += s->bytes;
            kpx += (uint32_t)s->w * s->h;
        }
    }
    r->pics = cnt;
    r->fps_x10 = span ? (uint32_t)((uint64_t)(cnt - 1) * 10000u / span) : 0;
    r->link_Bps = xfer ? (uint32_t)(bytes * 1000u / xfer) : 0;
    r->gap_ms = (uint32_t)(gap / (cnt - 1));
    r->xfer_ms = (uint32_t)(xfer / cnt);
    r->bytes = (uint32_t)(bytes / cnt);
    r->bytes_per_kpx = kpx ? (uint32_t)(kpx_bytes * 1000u / kpx) : 0;
    return (int)cnt;
}

int pic_jpeg_size(const uint8_t *p, uint32_t n, uint16_t *w, uint16_t *h)
{
    uint32_t i = 2;
    if (n < 4 || p[0] != 0xFF || p[1] != 0xD8)
        return -1;
    while (i + 9 < n) {
        if (p[i] != 0xFF) { i++; continue; }
        uint8_t m = p[i + 1];
        if (m == 0xFF) { i++; continue; }
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) { i += 2; continue; }
        uint32_t len = ((uint32_t)p[i + 2] << 8) | p[i + 3];
        if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            *h = (uint16_t)((p[i + 5] << 8) | p[i + 6]);
            *w = (uint16_t)((p[i + 7] << 8) | p[i + 8]);
            return (*w && *h) ? 0 : -1;
        }
        if (m == 0xDA)
            return -1;                  /* scan data before any SOF */
        i += 2 + len;
    }
    return -1;
}

/* IJG standard luminance table at quality 50, natural order */
static const uint8_t std_lum[64] = {
    16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55,
    14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62,
    18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92,
    49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99 };
/* zigzag position -> natural (row * 8 + column) index */
static const uint8_t zz[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };

int pic_jpeg_quality(const uint8_t *p, uint32_t n, int *exact)
{
    uint32_t i = 2;
    if (exact)
        *exact = 0;
    if (n < 4 || p[0] != 0xFF || p[1] != 0xD8)
        return 0;
    while (i + 4 < n) {
        if (p[i] != 0xFF) { i++; continue; }
        uint8_t m = p[i + 1];
        if (m == 0xFF) { i++; continue; }
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) { i += 2; continue; }
        if (m == 0xDA)
            return 0;                   /* scan data: no table found before it */
        uint32_t len = ((uint32_t)p[i + 2] << 8) | p[i + 3], j = i + 4, end = i + 2 + len;
        if (m == 0xDB && end <= n) {
            while (j < end) {
                uint8_t pq = p[j] >> 4, tq = p[j] & 15;
                uint32_t sz = pq ? 128u : 64u;
                if (j + 1 + sz > end)
                    break;
                if (tq == 0 && pq == 0) {
                    uint8_t t[64];
                    for (int k = 0; k < 64; k++)
                        t[zz[k]] = p[j + 1 + k];
                    int best = 1;
                    uint32_t best_d = 0xFFFFFFFFu;
                    for (int q = 1; q <= 100; q++) {
                        uint32_t s = q < 50 ? 5000u / (uint32_t)q : 200u - 2u * (uint32_t)q, d = 0;
                        for (int k = 0; k < 64; k++) {
                            uint32_t v = (std_lum[k] * s + 50u) / 100u;
                            v = v < 1 ? 1 : v > 255 ? 255 : v;
                            d += v > t[k] ? v - t[k] : t[k] - v;
                        }
                        if (d < best_d) { best_d = d; best = q; }
                    }
                    if (exact)
                        *exact = best_d == 0;
                    return best;
                }
                j += 1 + sz;
            }
        }
        i = end;
    }
    return 0;
}
