#!/usr/bin/env python3
"""
enh_tune.py - tune and judge the board's picture enhancer (pic_enh.c) on pictures

Runs the firmware C code itself (compiled to a shared library, called with
ctypes), so what is measured is what the board will do, down to the RGB565
rounding the video engine's output has.

  python3 enh_tune.py --synthetic                   # grid search on generated maps
  python3 enh_tune.py map_800x480.png --seeds 0     # on a real frame (screen size, lossless)
  python3 enh_tune.py map.png --sigma 8 --gain 20 --core 3 --save-dir out   # one setting, writes PNGs

Per picture: reference at screen size -> downscaled to w x h -> JPEG (board q - 100)
-> RGB565 -> pic_enh -> stretched to the screen (bilinear, as LVGL) -> SSIM / PSNR
against the reference, and sharpness = mean edge strength / the reference's
(1.0 = as sharp as the original; below 1 blurry; far above 1 harsh).
SPDX-License-Identifier: Apache-2.0
"""
import argparse, ctypes, io, itertools, os, subprocess, sys, tempfile
import numpy as np
from PIL import Image
from skimage.metrics import structural_similarity
import jpeg_rd_study as study

HERE = os.path.dirname(os.path.abspath(__file__))


def load_lib():
    so = os.path.join(tempfile.gettempdir(), "libpic_enh_study.so")
    subprocess.check_call(["gcc", "-O2", "-shared", "-fPIC", "-I" + os.path.join(HERE, ".."),
                           os.path.join(HERE, "..", "pic_enh.c"), "-o", so])
    lib = ctypes.CDLL(so)

    class Cfg(ctypes.Structure):
        _fields_ = [("sigma_t", ctypes.c_uint8), ("gain", ctypes.c_uint8), ("core", ctypes.c_uint8)]

    lib.pic_enh_rgb565.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                   ctypes.POINTER(Cfg), ctypes.c_void_p]
    lib.pic_enh_rgb565.restype = ctypes.c_int
    lib.pic_enh_scratch.argtypes = [ctypes.c_int]
    lib.pic_enh_scratch.restype = ctypes.c_size_t
    lib.pic_enh_cfg_for_quality.argtypes = [ctypes.c_int, ctypes.POINTER(Cfg)]
    return lib, Cfg


def to565(img):
    a = np.asarray(img.convert("RGB")).astype(np.uint16)
    return (((a[..., 0] >> 3) << 11) | ((a[..., 1] >> 2) << 5) | (a[..., 2] >> 3)).astype(np.uint16)


def from565(v):
    r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
    out = np.stack([(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)], -1).astype(np.uint8)
    return Image.fromarray(out)


def enhance(lib, Cfg, img, sigma, gain, core):
    v = np.ascontiguousarray(to565(img))
    h, w = v.shape
    if sigma or gain:
        scratch = ctypes.create_string_buffer(lib.pic_enh_scratch(w) + 4)
        base = (ctypes.addressof(scratch) + 3) & ~3
        c = Cfg(sigma, gain, core)
        assert lib.pic_enh_rgb565(v.ctypes.data, w, h, w, ctypes.byref(c), base) == 0
    return from565(v)


def edge_strength(img):
    y = np.asarray(img.convert("L")).astype(np.float64)
    gx, gy = np.abs(np.diff(y, axis=1))[:-1, :], np.abs(np.diff(y, axis=0))[:, :-1]
    return float(np.mean(gx + gy))


def judge(ref_s, scr):
    x, y = np.asarray(ref_s), np.asarray(scr)
    mse = float(np.mean((x.astype(np.float64) - y) ** 2))
    return (structural_similarity(x, y, channel_axis=2, data_range=255),
            10 * np.log10(255.0 ** 2 / mse) if mse else 99.0,
            edge_strength(scr) / max(edge_strength(ref_s), 1e-9))


def decoded(ref_s, w, h, q, sub=2):
    small = ref_s.resize((w, h), Image.LANCZOS)
    b = io.BytesIO()
    small.save(b, "JPEG", quality=q - 100, subsampling=sub, optimize=False)
    return Image.open(io.BytesIO(b.getvalue())).convert("RGB")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("ref", nargs="?")
    ap.add_argument("--synthetic", action="store_true")
    ap.add_argument("--seeds", type=int, default=3, help="number of generated maps")
    ap.add_argument("--screen", default="800x480")
    ap.add_argument("--cases", default="352x208:120,480x288:120,480x288:160",
                    help="size:q list (board q, JPEG quality = q - 100)")
    ap.add_argument("--sigma", type=int), ap.add_argument("--gain", type=int), ap.add_argument("--core", type=int)
    ap.add_argument("--save-dir")
    a = ap.parse_args()
    sw, sh = map(int, a.screen.split("x"))
    lib, Cfg = load_lib()
    if a.synthetic:
        refs = [study.synthetic(sw, sh, seed=s) for s in range(a.seeds)]
    elif a.ref:
        refs = [Image.open(a.ref).convert("RGB").resize((sw, sh), Image.LANCZOS)]
    else:
        ap.error("give a picture or --synthetic")
    cases = [(tuple(map(int, c.split(":")[0].split("x"))), int(c.split(":")[1])) for c in a.cases.split(",")]
    jobs = [(ref, size, q, decoded(ref, size[0], size[1], q)) for ref in refs for size, q in cases]

    def score(sigma, gain, core):
        r = np.array([judge(ref, enhance(lib, Cfg, dec, sigma, gain, core).resize((sw, sh), Image.BILINEAR))
                      for ref, size, q, dec in jobs])
        return r.mean(0)

    if a.sigma is not None or a.gain is not None or a.core is not None:
        s, g, c = a.sigma or 0, a.gain or 0, a.core or 0
        base, mine = score(0, 0, 0), score(s, g, c)
        print(f"plain decode + stretch : SSIM {base[0]:.4f}  PSNR {base[1]:.2f}  sharpness {base[2]:.3f}")
        print(f"sigma {s} gain {g} core {c}: SSIM {mine[0]:.4f}  PSNR {mine[1]:.2f}  sharpness {mine[2]:.3f}")
        if a.save_dir:
            os.makedirs(a.save_dir, exist_ok=True)
            ref, size, q, dec = jobs[0]
            ref.save(os.path.join(a.save_dir, "reference.png"))
            dec.resize((sw, sh), Image.BILINEAR).save(os.path.join(a.save_dir, "plain.png"))
            enhance(lib, Cfg, dec, s, g, c).resize((sw, sh), Image.BILINEAR).save(os.path.join(a.save_dir, "enhanced.png"))
            print("wrote reference.png / plain.png / enhanced.png for", size, "q", q)
        return 0

    base = score(0, 0, 0)
    print(f"{len(jobs)} pictures; plain decode + stretch: SSIM {base[0]:.4f}  PSNR {base[1]:.2f}  sharpness {base[2]:.3f}")
    rows = []
    for s, g, c in itertools.product((0, 4, 8, 12, 16), (0, 12, 20, 28, 40), (0, 3, 6)):
        if g == 0 and c:
            continue
        rows.append((s, g, c) + tuple(score(s, g, c)))
    print(f"{'sigma':>5} {'gain':>4} {'core':>4}  {'SSIM':>7} {'dSSIM':>7} {'PSNR':>6} {'sharp':>6}")
    for r in sorted(rows, key=lambda r: -r[3])[:12]:
        print(f"{r[0]:>5} {r[1]:>4} {r[2]:>4}  {r[3]:.4f} {r[3] - base[0]:+.4f} {r[4]:>6.2f} {r[5]:>6.3f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
