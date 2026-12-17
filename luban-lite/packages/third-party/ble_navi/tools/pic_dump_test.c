/*
 * pic_dump_test.c - host test of pic_dump.c (make -C tools dump)
 * Writes a dump the way a terminal log would hold it (time stamps in front,
 * another thread's text in the middle of one line, one line lost, one line
 * with a changed character) to /tmp/pic_dump_test.txt
 * and the original bytes to /tmp/pic_dump_test.bin; the Makefile target then
 * runs pic_dump_decode.py on it and compares.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <string.h>
#include "pic_dump.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    /* known answers */
    CHECK(pic_dump_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u, "crc32 check value");
    CHECK(pic_dump_crc16((const uint8_t *)"123456789", 9) == 0x29B1u, "crc16 CCITT-FALSE check value");
    CHECK(pic_dump_lines(0) == 0 && pic_dump_lines(1) == 1 && pic_dump_lines(45) == 1 &&
          pic_dump_lines(46) == 2 && pic_dump_lines(10126) == 226, "line count");

    char l[PIC_DUMP_LINE_MAX];
    const uint8_t t3[3] = { 'M', 'a', 'n' };               /* RFC 4648: "Man" -> TWFu */
    CHECK(pic_dump_line(l, sizeof(l), t3, 3, 0) > 0 && !strncmp(l, "J0000:TWFu:", 11), "base64 Man: %s", l);
    const uint8_t t2[2] = { 'M', 'a' };                    /* "Ma" -> TWE= */
    CHECK(pic_dump_line(l, sizeof(l), t2, 2, 0) > 0 && !strncmp(l, "J0000:TWE=:", 11), "base64 Ma: %s", l);
    const uint8_t t1[1] = { 'M' };                         /* "M" -> TQ== */
    CHECK(pic_dump_line(l, sizeof(l), t1, 1, 0) > 0 && !strncmp(l, "J0000:TQ==:", 11), "base64 M: %s", l);
    CHECK(pic_dump_line(l, sizeof(l), t1, 1, 1) < 0, "line past the end");
    CHECK(pic_dump_line(l, 20, t1, 1, 0) < 0, "buffer too small");
    CHECK(pic_dump_header(l, 10, t1, 1, 1, 1) < 0, "header buffer too small");

    /* a JPEG-looking buffer of a size that ends in a short line */
    static uint8_t pic[10126];
    uint32_t s = 12345;
    for (unsigned i = 0; i < sizeof(pic); i++) { s = s * 1664525u + 1013904223u; pic[i] = (uint8_t)(s >> 24); }
    pic[0] = 0xFF; pic[1] = 0xD8;

    FILE *f = fopen("/tmp/pic_dump_test.txt", "w");
    FILE *b = fopen("/tmp/pic_dump_test.bin", "wb");
    if (!f || !b) { printf("cannot write /tmp\n"); return 2; }
    fwrite(pic, 1, sizeof(pic), b);
    fclose(b);
    char line[PIC_DUMP_LINE_MAX];
    CHECK(pic_dump_header(line, sizeof(line), pic, sizeof(pic), 480, 288) > 0, "header");
    fprintf(f, "[14:30:00.100]\xe6\x94\xb6\xe2\x86\x90\xe2\x97\x86[erya] some other log line\n");
    fprintf(f, "[14:30:00.200]\xe6\x94\xb6\xe2\x86\x90\xe2\x97\x86%s\n", line);
    unsigned n = pic_dump_lines(sizeof(pic));
    for (unsigned i = 0; i < n; i++) {
        CHECK(pic_dump_line(line, sizeof(line), pic, sizeof(pic), i) > 0, "line %u", i);
        if (i == 100)       /* another thread's text lands inside the line: the CRC must catch it */
            fprintf(f, "[14:30:01.000]%.30s[disp] JPEG 480x288%s\n", line, line + 30);
        else if (i == 150)  /* a line the terminal dropped entirely */
            continue;
        else if (i == 200) {  /* one character changed on the way: still looks like a line, CRC differs */
            line[20] = line[20] == 'A' ? 'B' : 'A';
            fprintf(f, "[14:30:01.200]%s\n", line);
        }
        else
            fprintf(f, "[14:30:01.%03u]%s\n", i % 1000, line);
    }
    fprintf(f, "JPGEND\n");
    fclose(f);
    printf("pic_dump host test: %s\n", fails ? "FAILED" : "unit checks passed");
    return fails ? 1 : 0;
}
