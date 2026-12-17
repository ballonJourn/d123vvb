#!/usr/bin/env python3
"""Second half of "make capture": decode the console text pic_capture_test
printed and compare with the bytes it was given. SPDX-License-Identifier: Apache-2.0"""
import sys
import pic_dump_decode as d

txt = open("/tmp/pic_capture_test.out", encoding="utf-8").read()
orig = open("/tmp/pic_capture_test.bin", "rb").read()
fails = 0
def check(c, m):
    global fails
    if not c:
        fails += 1
        print("FAIL", m)

check("CAPTURE_STATE_CHECKS ok" in txt, "state machine checks in the C test")
check("[save] kept a 640x384 picture of 17359 bytes" in txt, "capture message")
check("kept a 16x16" not in txt, "the second picture must not replace the first")
pics = d.decode_text(txt)
check(len(pics) == 1, f"the two dumps are one picture, found {len(pics)}")
data, missing, ok = d.assemble(pics[0])
check(data == orig and ok and not missing, "dumped picture equals the captured one, CRC32 ok")
check((pics[0]["w"], pics[0]["h"]) == (640, 384), "size in the header")
print("pic_capture test:", "FAILED" if fails else "passed")
sys.exit(1 if fails else 0)
