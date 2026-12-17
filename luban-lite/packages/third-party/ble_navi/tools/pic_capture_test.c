/*
 * pic_capture_test.c - host test of pic_capture.c (make -C tools capture)
 * The console output goes to stdout; the Makefile saves it and
 * pic_capture_selftest.py decodes it and compares with /tmp/pic_capture_test.bin.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdint.h>
#include "pic_capture.h"

int main(void)
{
    static uint8_t pic[17359];                 /* a 640x384 q=120 picture is about this big */
    uint32_t s = 99;
    for (unsigned i = 0; i < sizeof(pic); i++) { s = s * 1664525u + 1013904223u; pic[i] = (uint8_t)(s >> 24); }
    pic[0] = 0xFF; pic[1] = 0xD8;
    FILE *b = fopen("/tmp/pic_capture_test.bin", "wb");
    if (!b) return 2;
    fwrite(pic, 1, sizeof(pic), b);
    fclose(b);

    int bad = 0;
    bad += pic_capture_dump() == 0;            /* nothing kept yet: refused */
    pic_capture_take(pic, sizeof(pic), 640, 384);   /* not armed: ignored */
    bad += pic_capture_dump() == 0;
    bad += pic_capture_arm() != 0;
    bad += pic_capture_dump() == 0;            /* armed, no picture yet: refused */
    pic_capture_take(pic, sizeof(pic), 640, 384);
    pic_capture_take(pic, 100, 16, 16);        /* a second picture must not replace the first */
    bad += pic_capture_dump() != 0;
    bad += pic_capture_dump() != 0;            /* printing twice is fine */
    bad += pic_capture_arm() != 0;             /* re-arm frees the old copy */
    bad += pic_capture_dump() == 0;
    printf("CAPTURE_STATE_CHECKS %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}
