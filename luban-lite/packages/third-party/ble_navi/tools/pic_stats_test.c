/*
 * pic_stats_test.c - host test of pic_stats.c (make -C tools pic)
 * The q=120 board log of 2026-12-01 (14:26:59) is replayed: 8 pictures of
 * 10126 bytes; the frame rate worked out by hand was 6.28 fps.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <string.h>
#include "pic_stats.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    struct pic_stats ps;
    struct pic_rate r;
    pic_stats_reset(&ps);
    CHECK(pic_stats_rate(&ps, 0, &r) == 0, "empty");

    /* complete time (ms of day) and "in N ms" from the log */
    static const uint32_t done[] = { 59060, 59199, 59362, 59514, 59708, 59844, 60035, 60175 };
    static const uint32_t xfer[] = { 135, 130, 153, 137, 184, 126, 180, 131 };
    for (unsigned i = 0; i < 8; i++)
        pic_stats_add(&ps, done[i] - xfer[i], done[i], 10126, 480, 288);
    CHECK(pic_stats_rate(&ps, 0, &r) == 8, "8 samples");
    CHECK(r.fps_x10 == 62 || r.fps_x10 == 63, "fps x10 %u (6.28 by hand)", r.fps_x10);
    CHECK(r.link_Bps > 65000 && r.link_Bps < 75000, "link %u B/s", r.link_Bps);
    CHECK(r.xfer_ms == 147, "xfer %u", r.xfer_ms);
    CHECK(r.bytes_per_kpx == 10126u * 1000u / (480u * 288u), "bpkpx %u", r.bytes_per_kpx);
    CHECK(r.gap_ms < 40, "gap %u", r.gap_ms);

    /* newest 3 only */
    CHECK(pic_stats_rate(&ps, 3, &r) == 3, "last 3");
    CHECK(r.fps_x10 == 2u * 10000u / (60175u - 59844u), "fps last 3 = %u", r.fps_x10);

    /* ring wrap + 32 bit time wrap */
    pic_stats_reset(&ps);
    uint32_t t = 0xFFFFF000u;
    for (unsigned i = 0; i < 40; i++, t += 100)
        pic_stats_add(&ps, t - 50, t, 5000, 0, 0);
    CHECK(pic_stats_rate(&ps, 0, &r) == PIC_STATS_N, "full ring");
    CHECK(r.fps_x10 == 100, "10 fps across the wrap: %u", r.fps_x10);
    CHECK(r.gap_ms == 50 && r.link_Bps == 100000, "gap %u link %u", r.gap_ms, r.link_Bps);
    CHECK(r.bytes_per_kpx == 0, "no size");

    /* JPEG SOF */
    uint8_t j[64] = { 0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x04, 0, 0,
                      0xFF, 0xC0, 0x00, 0x11, 0x08, 0x01, 0x20, 0x01, 0xE0 };
    uint16_t w = 0, h = 0;
    CHECK(pic_jpeg_size(j, sizeof(j), &w, &h) == 0 && w == 480 && h == 288, "sof %ux%u", w, h);
    j[1] = 0;
    CHECK(pic_jpeg_size(j, sizeof(j), &w, &h) == -1, "no SOI");
    uint8_t k[16] = { 0xFF, 0xD8, 0xFF, 0xDA, 0x00, 0x02 };
    CHECK(pic_jpeg_size(k, sizeof(k), &w, &h) == -1, "SOS first");

    if (fails) { printf("%d FAILED\n", fails); return 1; }
    printf("ALL PIC_STATS TESTS PASSED\n");
    return 0;
}
