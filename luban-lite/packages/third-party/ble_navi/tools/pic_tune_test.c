/*
 * pic_tune_test.c - host test of pic_tune.c + pic_stats.c (make -C tools tune)
 *
 * A simulated phone: link L B/s while a picture is sent, a gap between
 * pictures, picture bytes = 600 + k * pixels (k fitted to the board log of
 * 2026-12-01: 480x288 q=120 -> 10126 bytes). It switches to the size asked
 * on AAA6 after `lag` pictures.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <string.h>
#include "pic_tune.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

struct phone { uint32_t link, gap_ms, lag; uint16_t w, h, ask_w, ask_h; uint32_t lag_left; int ignores; };

static uint32_t pic_bytes(uint16_t w, uint16_t h)
{
    /* 10126 = 600 + k * 138240 -> k = 0.06891 */
    return 600u + (uint32_t)((uint64_t)w * h * 6891u / 100000u);
}

/* run n pictures; returns delivered fps x10 over the last 16 */
static uint32_t run(struct pic_tune *t, struct pic_stats *ps, struct phone *ph, uint32_t *now,
                    unsigned n, int verbose)
{
    struct pic_rate r;
    for (unsigned i = 0; i < n; i++) {
        if ((ph->ask_w != ph->w || ph->ask_h != ph->h) && !ph->ignores) {
            if (ph->lag_left) ph->lag_left--;
            else { ph->w = ph->ask_w; ph->h = ph->ask_h; }
        }
        uint32_t b = pic_bytes(ph->w, ph->h);
        uint32_t t0 = *now + ph->gap_ms;
        uint32_t t1 = t0 + (uint32_t)((uint64_t)b * 1000u / ph->link);
        *now = t1;
        pic_stats_add(ps, t0, t1, b, ph->w, ph->h);
        uint16_t k = pic_tune_on_picture(t, ph->w, ph->h);
        pic_stats_rate(ps, k > PIC_STATS_N ? PIC_STATS_N : k, &r);
        uint16_t w, h;
        if (pic_tune_decide(t, &r, *now, &w, &h)) {
            if (verbose)
                printf("  t=%6u ms: %u.%u fps measured at %ux%u -> ask %ux%u (predicted %u.%u)\n",
                       *now, r.fps_x10 / 10, r.fps_x10 % 10, ph->w, ph->h, w, h,
                       t->pred_fps_x10 / 10, t->pred_fps_x10 % 10);
            ph->ask_w = w; ph->ask_h = h; ph->lag_left = ph->lag;
        }
    }
    pic_stats_rate(ps, 0, &r);
    return r.fps_x10;
}

static void setup(struct pic_tune *t, struct pic_stats *ps, struct phone *ph,
                  uint32_t link, uint32_t gap, uint16_t target)
{
    struct pic_tune_cfg c = { .target_fps_x10 = target, .max_w = 480, .max_h = 288,
                              .min_w = 160, .hold_ms = 3000 };
    pic_tune_init(t, &c);
    pic_stats_reset(ps);
    memset(ph, 0, sizeof(*ph));
    ph->link = link; ph->gap_ms = gap; ph->lag = 2;
    ph->w = ph->ask_w = 480; ph->h = ph->ask_h = 288;
}

int main(void)
{
    struct pic_tune t;
    struct pic_stats ps;
    struct phone ph;
    uint32_t now = 1000, fps;

    /* ladder */
    setup(&t, &ps, &ph, 70000, 12, 100);
    CHECK(t.n_sizes >= 8, "ladder %u", t.n_sizes);
    CHECK(t.sizes[t.n_sizes - 1].w == 480 && t.sizes[t.n_sizes - 1].h == 288, "top");
    for (unsigned i = 0; i < t.n_sizes; i++) {
        uint32_t w = t.sizes[i].w, h = t.sizes[i].h;
        CHECK(w % 16 == 0 && h % 16 == 0, "x16 %ux%u", w, h);
        uint32_t a = w * 288, b = 480 * h, e = (a > b ? a - b : b - a) * 1000 / b;
        CHECK(e <= 30, "aspect %ux%u %u permille", w, h, e);
        if (i) CHECK(w * h > (uint32_t)t.sizes[i - 1].w * t.sizes[i - 1].h, "ascending");
    }
    printf("ladder:");
    for (unsigned i = 0; i < t.n_sizes; i++) printf(" %ux%u", t.sizes[i].w, t.sizes[i].h);
    printf("\n");

    /* 1. today's link (~70 KB/s, 12 ms gap): 480x288 gives ~6 fps, target 10 */
    printf("70 KB/s, gap 12 ms, target 10 fps:\n");
    fps = run(&t, &ps, &ph, &now, 200, 1);
    CHECK(fps >= 100, "reached %u", fps);
    CHECK(t.changes <= 3, "changes %u", t.changes);
    unsigned c1 = t.changes;
    fps = run(&t, &ps, &ph, &now, 400, 1);
    CHECK(t.changes == c1, "stable: %u more changes", t.changes - c1);
    printf("  settled at %ux%u, %u.%u fps\n", ph.w, ph.h, fps / 10, fps % 10);
    uint16_t settled_w = ph.w;

    /* 2. link gets faster (e.g. 7.5 ms interval): tuner grows the picture */
    printf("link 70 -> 140 KB/s:\n");
    ph.link = 140000;
    fps = run(&t, &ps, &ph, &now, 300, 1);
    CHECK(ph.w > settled_w, "grew from %u to %u", settled_w, ph.w);
    CHECK(fps >= 100, "still >= 10 fps: %u", fps);
    printf("  settled at %ux%u, %u.%u fps\n", ph.w, ph.h, fps / 10, fps % 10);

    /* 3. fast link: stays at 480x288 */
    setup(&t, &ps, &ph, 200000, 10, 100);
    fps = run(&t, &ps, &ph, &now, 200, 0);
    CHECK(t.changes == 0 && ph.w == 480, "no change on a fast link (%u, %u)", t.changes, ph.w);

    /* 4. target off */
    setup(&t, &ps, &ph, 30000, 12, 0);
    run(&t, &ps, &ph, &now, 100, 0);
    CHECK(t.changes == 0, "off");

    /* 5. hopeless link: goes to the smallest size and stays */
    setup(&t, &ps, &ph, 8000, 50, 100);
    run(&t, &ps, &ph, &now, 300, 0);
    CHECK(ph.w == t.sizes[0].w, "smallest %u", ph.w);

    /* 6. phone ignores AAA6: one ask, then counted as not taken, no storm */
    setup(&t, &ps, &ph, 70000, 12, 100);
    ph.ignores = 1;
    run(&t, &ps, &ph, &now, 400, 0);
    CHECK(t.changes == 1 && t.not_taken == 1, "ignored: changes %u not_taken %u", t.changes, t.not_taken);

    if (fails) { printf("%d FAILED\n", fails); return 1; }
    printf("ALL PIC_TUNE TESTS PASSED\n");
    return 0;
}
