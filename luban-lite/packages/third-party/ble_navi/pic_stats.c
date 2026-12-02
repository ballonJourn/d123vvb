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
