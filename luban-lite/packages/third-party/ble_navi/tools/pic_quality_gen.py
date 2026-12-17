#!/usr/bin/env python3
"""Writes the JPEGs pic_quality_test.c reads (make quality): <prefix>_<q>.jpg for
IJG qualities, a 4:2:2 and a gray one, and one with a non-IJG table.
SPDX-License-Identifier: Apache-2.0"""
import sys
import jpeg_rd_study as s

p = sys.argv[1] if len(sys.argv) > 1 else "/tmp/pq"
im = s.synthetic(320, 192)
for q in (1, 10, 20, 40, 50, 60, 80, 95, 100):
    im.save(f"{p}_{q}.jpg", "JPEG", quality=q)
im.save(f"{p}_422.jpg", "JPEG", quality=80, subsampling=1)
im.convert("L").save(f"{p}_gray.jpg", "JPEG", quality=60)
im.save(f"{p}_custom.jpg", "JPEG", qtables=[[7] * 64, [9] * 64])
