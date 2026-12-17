/*
 * pic_enh_test.c - host test of pic_enh.c (make -C tools enh)
 * The firmware code works in place on three rows; here an independent, plain
 * implementation of the same arithmetic with whole-picture buffers must give
 * the same pixels, and the properties the design promises are checked.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pic_enh.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- the plain reference ---- */
typedef struct { int r, g, b, y; } P;
static P un(uint16_t v)
{
    int r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
    P p;
    p.r = (r << 3) | (r >> 2); p.g = (g << 2) | (g >> 4); p.b = (b << 3) | (b >> 2);
    p.y = (2 * p.r + 5 * p.g + p.b + 4) >> 3;
    return p;
}
static int cl(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static uint16_t pk(int r, int g, int b)
{
    return (uint16_t)((((cl(r, 0, 255) * 31 + 127) / 255) << 11) | (((cl(g, 0, 255) * 63 + 127) / 255) << 5) |
                      ((cl(b, 0, 255) * 31 + 127) / 255));
}
static void ref_enh(uint16_t *img, int w, int h, const struct pic_enh_cfg *c)
{
    uint16_t *src = malloc((size_t)w * h * 2);
    if (c->sigma_t) {
        memcpy(src, img, (size_t)w * h * 2);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                P ce = un(src[y * w + x]);
                int n = 0, sr = 0, sg = 0, sb = 0;
                for (int j = -1; j <= 1; j++)
                    for (int i = -1; i <= 1; i++) {
                        P q = un(src[cl(y + j, 0, h - 1) * w + cl(x + i, 0, w - 1)]);
                        if (abs(q.y - ce.y) <= c->sigma_t) { n++; sr += q.r; sg += q.g; sb += q.b; }
                    }
                static const int rc[10] = { 0, 65535, 32768, 21845, 16384, 13107, 10923, 9362, 8192, 7282 };
                img[y * w + x] = pk((sr * rc[n] + 32768) >> 16, (sg * rc[n] + 32768) >> 16, (sb * rc[n] + 32768) >> 16);
            }
    }
    if (c->gain) {
        memcpy(src, img, (size_t)w * h * 2);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                P ce = un(src[y * w + x]);
                int sum = 0, mn = 255, mx = 0;
                for (int j = -1; j <= 1; j++)
                    for (int i = -1; i <= 1; i++) {
                        int yy = un(src[cl(y + j, 0, h - 1) * w + cl(x + i, 0, w - 1)]).y;
                        sum += (j == 0 ? 2 : 1) * (i == 0 ? 2 : 1) * yy;
                        if (yy < mn) mn = yy;
                        if (yy > mx) mx = yy;
                    }
                int d = ce.y - ((sum + 8) >> 4);
                int e = d > c->core ? d - c->core : d < -c->core ? d + c->core : 0;
                int delta = cl((c->gain * e) / 16, mn - ce.y, mx - ce.y);
                img[y * w + x] = pk(ce.r + delta, ce.g + delta, ce.b + delta);
            }
    }
    free(src);
}

static uint16_t rgb(int r, int g, int b) { return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); }

int main(void)
{
    uint32_t s = 7;
#define RND() (s = s * 1664525u + 1013904223u, s >> 8)
    static uint32_t scratch[3 * 700 * 4 / 4 + 8];

    /* 1. bit-exact against the plain implementation: noise, and a map-like picture, odd sizes, strides */
    static const struct pic_enh_cfg cfgs[] = { {0, 0, 0}, {8, 0, 0}, {0, 20, 3}, {10, 24, 2}, {16, 32, 0}, {255, 255, 255} };
    for (unsigned k = 0; k < sizeof(cfgs) / sizeof(cfgs[0]); k++)
        for (int pass = 0; pass < 3; pass++) {
            int w = pass == 0 ? 64 : pass == 1 ? 37 : 352, h = pass == 0 ? 48 : pass == 1 ? 21 : 40, stride = w + (pass == 1 ? 11 : 0);
            uint16_t *a = malloc((size_t)stride * h * 2), *b = malloc((size_t)w * h * 2);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < stride; x++) {
                    uint16_t v;
                    if (pass == 0) v = (uint16_t)RND();                         /* white noise */
                    else {                                                       /* flat areas, lines, noise */
                        int base = ((x / 16 + y / 12) & 1) ? 200 : 90;
                        if (x % 23 == 0 || y % 17 == 0) base = 30;
                        int n = (int)(RND() % 9) - 4;
                        v = rgb(cl(base + n, 0, 255), cl(base + 10 + n, 0, 255), cl(base - 20 + n, 0, 255));
                    }
                    a[y * stride + x] = v;
                }
            for (int y = 0; y < h; y++)
                memcpy(b + y * w, a + y * stride, (size_t)w * 2);
            ref_enh(b, w, h, &cfgs[k]);
            CHECK(pic_enh_rgb565(a, w, h, stride, &cfgs[k], scratch) == 0, "call");
            int diff = 0;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                    diff += a[y * stride + x] != b[y * w + x];
            CHECK(diff == 0, "cfg %u pass %d (%dx%d stride %d): %d pixels differ from the plain version", k, pass, w, h, stride, diff);
            free(a); free(b);
        }

    /* 1b. unpack then pack is the identity for every RGB565 value, so "nothing to do" changes nothing */
    for (int i = 0; i < 65536; i++) {
        P p = un((uint16_t)i);
        if (pk(p.r, p.g, p.b) != (uint16_t)i) {
            CHECK(0, "pack(unpack(0x%04x)) = 0x%04x", i, pk(p.r, p.g, p.b));
            break;
        }
    }

    /* 2. flat stays flat, and no step with all zeros changes anything */
    {
        uint16_t img[32 * 32], ref[32 * 32];
        for (int i = 0; i < 32 * 32; i++) img[i] = ref[i] = rgb(120, 180, 90);
        struct pic_enh_cfg c = { 12, 32, 0 };
        pic_enh_rgb565(img, 32, 32, 32, &c, scratch);
        CHECK(!memcmp(img, ref, sizeof(img)), "a flat picture changed");
        for (int i = 0; i < 32 * 32; i++) img[i] = ref[i] = (uint16_t)RND();
        struct pic_enh_cfg z = { 0, 0, 0 };
        pic_enh_rgb565(img, 32, 32, 32, &z, scratch);
        CHECK(!memcmp(img, ref, sizeof(img)), "sigma_t 0 and gain 0 must leave the picture alone");
    }

    /* 3. sigma filter: noise below the threshold goes, an edge above it stays */
    {
        enum { W = 32, H = 32 };
        uint16_t img[W * H];
        int before = 0, after = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                int v = (x < 16 ? 60 : 200) + ((int)(RND() % 7) - 3);       /* an edge of 140 plus noise of +-3 */
                img[y * W + x] = rgb(v, v, v);
            }
        for (int y = 2; y < H - 2; y++)
            for (int x = 2; x < 14; x++) {
                int a = (img[y * W + x] >> 5) & 63, b = (img[y * W + x + 1] >> 5) & 63;
                before += abs(a - b);
            }
        struct pic_enh_cfg c = { 10, 0, 0 };
        pic_enh_rgb565(img, W, H, W, &c, scratch);
        for (int y = 2; y < H - 2; y++)
            for (int x = 2; x < 14; x++) {
                int a = (img[y * W + x] >> 5) & 63, b = (img[y * W + x + 1] >> 5) & 63;
                after += abs(a - b);
            }
        CHECK(after * 2 < before, "noise in a flat area not reduced (%d -> %d)", before, after);
        int l = (img[10 * W + 15] >> 5) & 63, r = (img[10 * W + 16] >> 5) & 63;
        CHECK(r - l > 30, "the edge was smeared: %d -> %d", l, r);
    }

    /* 4. sharpening: a soft edge gets steeper, nothing overshoots, noise under core is not boosted */
    {
        enum { W = 32, H = 16 };
        uint16_t img[W * H];
        int mn = 255, mx = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                /* a blurred step (S-shaped, as a stretch makes it): a straight ramp has nothing to boost */
                static const int s_curve[10] = { 64, 76, 100, 140, 172, 190, 196, 200, 200, 200 };
                int v = x < 10 ? 60 : x < 20 ? s_curve[x - 10] : 200;
                img[y * W + x] = rgb(v, v, v);
                if (v < mn) mn = v;
                if (v > mx) mx = v;
            }
        int slope0 = ((img[8 * W + 14] >> 5) & 63) - ((img[8 * W + 12] >> 5) & 63);
        struct pic_enh_cfg c = { 0, 32, 2 };
        pic_enh_rgb565(img, W, H, W, &c, scratch);
        int slope1 = ((img[8 * W + 14] >> 5) & 63) - ((img[8 * W + 12] >> 5) & 63);
        CHECK(slope1 > slope0, "the soft edge did not get steeper (%d -> %d)", slope0, slope1);
        int lo = 255, hi = 0;
        for (int i = 0; i < W * H; i++) {
            int v = ((img[i] >> 5) & 63) << 2;
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        CHECK(lo >= mn - 4 && hi <= mx + 4, "overshoot: %d..%d from %d..%d", lo, hi, mn, mx);
    }

    /* 5. bad arguments, and the per quality settings are sane */
    {
        uint16_t img[16 * 16] = { 0 };
        struct pic_enh_cfg c = { 8, 16, 2 };
        CHECK(pic_enh_rgb565(NULL, 16, 16, 16, &c, scratch) == -1, "null image");
        CHECK(pic_enh_rgb565(img, 1, 16, 16, &c, scratch) == -1, "too narrow");
        CHECK(pic_enh_rgb565(img, 16, 16, 8, &c, scratch) == -1, "stride below width");
        CHECK(pic_enh_rgb565(img, 16, 16, 16, &c, (char *)scratch + 1) == -1, "unaligned scratch");
        CHECK(pic_enh_scratch(352) == 352u * 12u, "scratch size");
        struct pic_enh_cfg a, b;
        pic_enh_cfg_for_quality(20, &a);
        pic_enh_cfg_for_quality(90, &b);
        CHECK(a.sigma_t > b.sigma_t, "lower quality, stronger filter");
    }
    printf("pic_enh host test: %s\n", fails ? "FAILED" : "passed");
    return fails ? 1 : 0;
}
