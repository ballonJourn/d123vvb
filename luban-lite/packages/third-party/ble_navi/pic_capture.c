/*
 * pic_capture.c - see pic_capture.h
 * SPDX-License-Identifier: Apache-2.0
 */
#include <rtthread.h>
#include <string.h>
#include "pic_capture.h"
#include "pic_dump.h"

static uint8_t *s_buf;
static uint32_t s_len;
static uint16_t s_w, s_h;
static volatile uint8_t s_state;

void pic_capture_take(const uint8_t *buf, uint32_t len, uint16_t w, uint16_t h)
{
    if (s_state != 1)
        return;
    uint8_t *p = len ? rt_malloc(len) : NULL;
    if (!p) {
        s_state = 0;
        rt_kprintf("[save] no memory for %u bytes\n", (unsigned)len);
        return;
    }
    memcpy(p, buf, len);
    s_buf = p;
    s_len = len;
    s_w = w;
    s_h = h;
    s_state = 2;
    rt_kprintf("[save] kept a %ux%u picture of %u bytes, \"ble_navi dump\" prints it\n",
               (unsigned)w, (unsigned)h, (unsigned)len);
}

int pic_capture_arm(void)
{
    if (s_state == 3) {
        rt_kprintf("save: a dump is being printed\n");
        return -1;
    }
    s_state = 0;
    if (s_buf) {
        rt_free(s_buf);
        s_buf = NULL;
    }
    s_len = 0;
    s_state = 1;
    rt_kprintf("save: the next picture is kept (a phone has to be connected and sending)\n");
    return 0;
}

int pic_capture_dump(void)
{
    if (s_state == 1) {
        rt_kprintf("dump: still waiting for a picture\n");
        return -1;
    }
    if (s_state != 2) {
        rt_kprintf("dump: nothing kept, run \"ble_navi save\" first\n");
        return -1;
    }
    s_state = 3;
    char line[PIC_DUMP_LINE_MAX];
    uint32_t n = pic_dump_lines(s_len);
    if (pic_dump_header(line, sizeof(line), s_buf, s_len, s_w, s_h) > 0)
        rt_kprintf("%s\n", line);
    for (uint32_t i = 0; i < n; i++) {
        if (pic_dump_line(line, sizeof(line), s_buf, s_len, i) > 0)
            rt_kprintf("%s\n", line);
        rt_thread_mdelay(8);      /* the console (115200 baud) drains slower than we print */
    }
    rt_kprintf("JPGEND\n");
    s_state = 2;
    return 0;
}
