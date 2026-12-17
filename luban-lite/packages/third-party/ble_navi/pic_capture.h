/*
 * pic_capture.h - keep one received picture and print it (pic_dump.h format)
 *
 * "ble_navi save" arms it, the next picture the phone sends is copied, and
 * "ble_navi dump" prints it as text. Nothing is held while it is not armed.
 * States: 0 empty, 1 armed, 2 kept, 3 printing.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef PIC_CAPTURE_H
#define PIC_CAPTURE_H

#include <stdint.h>

/* BLE host thread, for every picture: copies it when armed (system heap) */
void pic_capture_take(const uint8_t *buf, uint32_t len, uint16_t w, uint16_t h);
/* "ble_navi save": drop the kept picture and keep the next one. 0, or -1 while printing */
int pic_capture_arm(void);
/* "ble_navi dump": print the kept picture. 0, or -1 when there is none yet */
int pic_capture_dump(void);

#endif
