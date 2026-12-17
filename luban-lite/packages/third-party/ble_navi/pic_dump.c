/*
 * pic_dump.c - see pic_dump.h
 * SPDX-License-Identifier: Apache-2.0
 */
#include <string.h>
#include "pic_dump.h"

static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char hexd[] = "0123456789ABCDEF";

uint32_t pic_dump_lines(size_t len)
{
    return (uint32_t)((len + PIC_DUMP_BYTES_PER_LINE - 1) / PIC_DUMP_BYTES_PER_LINE);
}

uint16_t pic_dump_crc16(const uint8_t *p, size_t n)
{
    uint16_t crc = 0xFFFF;
    while (n--) {
        crc ^= (uint16_t)(*p++ << 8);
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

uint32_t pic_dump_crc32(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
    }
    return ~crc;
}

/* append helpers: o is the write position, e the end of the buffer (room for the NUL) */
static char *put_str(char *o, const char *e, const char *s)
{
    while (*s && o < e)
        *o++ = *s++;
    return o;
}
static char *put_hex(char *o, const char *e, uint32_t v, int digits)
{
    for (int i = digits - 1; i >= 0 && o < e; i--)
        *o++ = hexd[(v >> (4 * i)) & 15];
    return o;
}
static char *put_dec(char *o, const char *e, uint32_t v)
{
    char t[10];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n && o < e)
        *o++ = t[--n];
    return o;
}

int pic_dump_header(char *out, size_t cap, const uint8_t *p, size_t len, uint16_t w, uint16_t h)
{
    if (cap < 64)
        return -1;
    const char *e = out + cap - 1;
    char *o = put_str(out, e, "JPGDUMP lines=");
    o = put_dec(o, e, pic_dump_lines(len));
    o = put_str(o, e, " len=");
    o = put_dec(o, e, (uint32_t)len);
    o = put_str(o, e, " crc32=");
    o = put_hex(o, e, pic_dump_crc32(p, len), 8);
    o = put_str(o, e, " w=");
    o = put_dec(o, e, w);
    o = put_str(o, e, " h=");
    o = put_dec(o, e, h);
    *o = 0;
    return (int)(o - out);
}

int pic_dump_line(char *out, size_t cap, const uint8_t *p, size_t len, uint32_t idx)
{
    size_t off = (size_t)idx * PIC_DUMP_BYTES_PER_LINE;
    if (cap < PIC_DUMP_LINE_MAX || off >= len || idx > 0xFFFF)
        return -1;
    size_t n = len - off;
    if (n > PIC_DUMP_BYTES_PER_LINE)
        n = PIC_DUMP_BYTES_PER_LINE;
    const uint8_t *s = p + off;

    char *o = out;
    *o++ = 'J';
    char *body = o;                              /* the CRC covers "<idx>:<base64>" */
    o = put_hex(o, out + cap - 1, idx, 4);
    *o++ = ':';
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)s[i] << 16;
        if (i + 1 < n) v |= (uint32_t)s[i + 1] << 8;
        if (i + 2 < n) v |= s[i + 2];
        *o++ = b64[(v >> 18) & 63];
        *o++ = b64[(v >> 12) & 63];
        *o++ = (i + 1 < n) ? b64[(v >> 6) & 63] : '=';
        *o++ = (i + 2 < n) ? b64[v & 63] : '=';
    }
    uint16_t crc = pic_dump_crc16((const uint8_t *)body, (size_t)(o - body));
    *o++ = ':';
    o = put_hex(o, out + cap - 1, crc, 4);
    *o = 0;
    return (int)(o - out);
}
