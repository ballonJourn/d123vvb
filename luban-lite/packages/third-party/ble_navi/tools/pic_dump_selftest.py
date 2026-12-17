#!/usr/bin/env python3
"""Second half of "make dump": pic_dump_test.c wrote /tmp/pic_dump_test.txt
(one line interrupted by other text, one lost, one with a changed character) and the original bytes
/tmp/pic_dump_test.bin. SPDX-License-Identifier: Apache-2.0"""
import base64, binascii, sys
import pic_dump_decode as d

txt = open("/tmp/pic_dump_test.txt", encoding="utf-8").read()
orig = open("/tmp/pic_dump_test.bin", "rb").read()
fails = 0


def check(c, msg):
    global fails
    if not c:
        fails += 1
        print("FAIL", msg)


pics = d.decode_text(txt)
check(len(pics) == 1, f"one picture expected, found {len(pics)}")
p = pics[0]
check((p["w"], p["h"], p["len"], p["lines"]) == (480, 288, len(orig), 226), "header fields")
data, missing, ok = d.assemble(p)
check(data is None and missing == [100, 150, 200], f"the cut, the lost and the changed line must be missing, got {missing}")
check(p["bad"] == 1, f"one CRC-damaged line expected, got {p['bad']}")

# the second dump, made here by an independent encoder (also cross-checks the C format)
extra = [x for x in txt.splitlines() if x.startswith("JPGDUMP") or "JPGDUMP" in x][:1]
extra = [l[l.index("JPGDUMP"):] for l in extra]
for i in missing:
    chunk = orig[i * 45:(i + 1) * 45]
    body = f"{i:04X}:{base64.b64encode(chunk).decode()}"
    extra.append(f"[14:31:00.000]J{body}:{d.crc16_ccitt_false(body.encode()):04X}")
pics = d.decode_text(txt + "\n".join(extra) + "\n")
check(len(pics) == 1, "the second dump is the same picture")
data, missing, ok = d.assemble(pics[0])
check(data == orig and ok and not missing, "second dump completes the picture, CRC32 ok")
check(binascii.crc32(orig) & 0xFFFFFFFF == int(pics[0]["crc32"], 16), "crc32 field")

print("pic_dump decoder test:", "FAILED" if fails else "passed")
sys.exit(1 if fails else 0)
