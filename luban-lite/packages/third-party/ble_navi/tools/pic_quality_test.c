/*
 * pic_quality_test.c - host test of pic_jpeg_quality() (make -C tools quality)
 * Arguments: <expected quality, 0 = none, -1 = not exact> <file> ...
 * The Makefile has Pillow (libjpeg) write the files.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include "pic_stats.h"

int main(int argc, char **argv)
{
    int fails = 0;
    for (int a = 1; a + 1 < argc; a += 2) {
        int want = atoi(argv[a]);
        FILE *f = fopen(argv[a + 1], "rb");
        if (!f) { printf("cannot open %s\n", argv[a + 1]); return 2; }
        static uint8_t buf[1 << 20];
        uint32_t n = (uint32_t)fread(buf, 1, sizeof(buf), f);
        fclose(f);
        int exact = 99, q = pic_jpeg_quality(buf, n, &exact);
        int ok = want > 0 ? (q == want && exact == 1) : want == 0 ? (q == 0 && exact == 0) : (q > 0 && exact == 0);
        if (!ok) {
            fails++;
            printf("FAIL %s: expected %d, got quality %d exact %d\n", argv[a + 1], want, q, exact);
        }
    }
    /* no pointer for exact, truncated input, not a JPEG */
    static const uint8_t junk[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    static const uint8_t soi[4] = { 0xFF, 0xD8, 0xFF, 0xDB };
    if (pic_jpeg_quality(junk, sizeof(junk), NULL) != 0 || pic_jpeg_quality(soi, sizeof(soi), NULL) != 0 ||
        pic_jpeg_quality(junk, 0, NULL) != 0) {
        fails++;
        printf("FAIL junk / truncated input must give 0\n");
    }
    printf("pic_jpeg_quality test: %s\n", fails ? "FAILED" : "passed");
    return fails ? 1 : 0;
}
