/*
 * pic_dump.h - a received picture as text lines for the console
 *
 * Used to get the real JPEG the phone sent off the board (offline study of
 * size / quality / post-filter choices, tools/jpeg_rd_study.py). Every line
 * carries its own index and CRC16, so a line that another thread interrupted
 * is detected and the whole dump simply repeated.
 *
 *   JPGDUMP lines=<n> len=<bytes> crc32=<8 hex> w=<w> h=<h>
 *   J<idx 4 hex>:<base64, 60 chars, 45 bytes>:<crc16 4 hex>      (n times)
 *   JPGEND
 *
 * crc16 = CRC-16/CCITT-FALSE over the ASCII bytes "<idx 4 hex>:<base64>".
 * crc32 = the usual zlib CRC-32 of the whole picture.
 * Decoded on the PC by tools/pic_dump_decode.py (any text before a line, such
 * as the terminal's time stamp, is ignored).
 *
 * No libc printf, no allocation: runs in the firmware and in the host test.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef PIC_DUMP_H
#define PIC_DUMP_H

#include <stddef.h>
#include <stdint.h>

#define PIC_DUMP_BYTES_PER_LINE 45u            /* 45 bytes -> 60 base64 characters */
#define PIC_DUMP_LINE_MAX       96u            /* buffer for one line with the NUL */

uint32_t pic_dump_lines(size_t len);           /* number of "J" lines for len bytes */
uint16_t pic_dump_crc16(const uint8_t *p, size_t n);
uint32_t pic_dump_crc32(const uint8_t *p, size_t n);

/* the JPGDUMP line (no newline); characters written, or -1 when cap is too small */
int pic_dump_header(char *out, size_t cap, const uint8_t *p, size_t len, uint16_t w, uint16_t h);
/* line number idx (0-based), no newline; characters written, or -1 */
int pic_dump_line(char *out, size_t cap, const uint8_t *p, size_t len, uint32_t idx);

#endif
