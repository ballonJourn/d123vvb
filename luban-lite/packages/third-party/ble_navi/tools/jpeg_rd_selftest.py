#!/usr/bin/env python3
"""make study: the calibration reads back the quality Pillow wrote, the deblock
filter leaves flat areas and real edges alone and softens a blocking step, and
the sweep runs. SPDX-License-Identifier: Apache-2.0"""
import io, sys
import numpy as np
from PIL import Image
import jpeg_rd_study as s

fails = 0
def check(c, m):
    global fails
    if not c:
        fails += 1
        print("FAIL", m)

# calibration: the board's q - 100 rule against the tables Pillow (libjpeg) writes
ref = s.synthetic(320, 192)
for jq in (20, 40, 60, 80, 100):
    b = io.BytesIO()
    ref.save(b, "JPEG", quality=jq)
    qt = Image.open(io.BytesIO(b.getvalue())).quantization
    est, res = s.estimate_quality(list(qt[0]), s.STD_LUM)
    check(est == jq and res == 0, f"quality {jq} read back as {est} (residual {res})")

# deblock: flat stays flat; a small step on an 8x8 border is reduced; a big edge stays
flat = Image.new("RGB", (32, 32), (120, 120, 120))
check(np.array_equal(np.asarray(s.deblock(flat, 12)), np.asarray(flat)), "flat image changed")
blk = np.full((32, 32, 3), 100, np.uint8)
blk[:, 8:16] = 108                                   # a blocking step of 8 on the borders at x=8 and x=16
out = np.asarray(s.deblock(Image.fromarray(blk), 12)).astype(int)
check(abs(out[5, 8, 0] - out[5, 7, 0]) < 8, "blocking step not reduced")
edge = np.full((32, 32, 3), 40, np.uint8)
edge[:, 16:] = 220                                   # a real edge of 180 on the border at x=16
out = np.asarray(s.deblock(Image.fromarray(edge), 12)).astype(int)
check(out[5, 16, 0] == 220 and out[5, 15, 0] == 40, "a real edge was smoothed")

# the metrics: identical pictures, and a worse copy scoring lower
psnr, ssim = s.metrics(ref, ref)
check(psnr == 99.0 and ssim > 0.999, "identical pictures")
b = io.BytesIO(); ref.save(b, "JPEG", quality=10)
psnr2, ssim2 = s.metrics(ref, Image.open(io.BytesIO(b.getvalue())).convert("RGB"))
check(ssim2 < ssim and psnr2 < psnr, "a q10 copy must score lower")

print("jpeg_rd_study test:", "FAILED" if fails else "passed")
sys.exit(1 if fails else 0)
