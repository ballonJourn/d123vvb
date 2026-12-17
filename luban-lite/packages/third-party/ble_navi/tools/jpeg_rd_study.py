#!/usr/bin/env python3
"""
jpeg_rd_study.py - which picture size / q / chroma format / post-filter is best
for the bytes the BLE link can carry

The 尔雅 phone app fixes the codec (baseline JPEG); the board only chooses
w, h, q and 420/422 in AAA6 and what it does with the decoded picture. This
tool answers, on real frames, what each choice costs and gives:

  bytes per picture -> estimated fps (fps = 1000 / (gap + bytes / link))
  PSNR / SSIM of what ends up on the screen against the full-size original

Usage
  # 1. real frames: "ble_navi save", "ble_navi dump", tools/pic_dump_decode.py
  #    gives pic_1_640x384.jpg. What quality did the phone really use?
  python3 jpeg_rd_study.py --calibrate pic_1_640x384.jpg
  # 2. a reference: a screenshot of the phone's navigation map at screen size
  #    (800x480) or any lossless frame; then the sweep
  python3 jpeg_rd_study.py map_800x480.png --link-kbps 70 --gap-ms 12
  # no real frame yet: try the tool on a synthetic map (NOT a result)
  python3 jpeg_rd_study.py --synthetic

What it models, and what it does not
  * The phone renders the map at w x h itself; here the reference is
    downscaled (Lanczos) to w x h instead. Real renderings may be sharper.
  * JPEG is encoded with Pillow (libjpeg standard tables, quality = q - 100,
    the board code's own conversion). --calibrate checks whether the phone's
    tables are those. If they are not, the byte counts here are only an
    approximation and the ranking of the choices matters more than the numbers.
  * The screen picture is the decoded one stretched to --screen (LVGL's
    bilinear stretch is "bilinear"; "lanczos" shows what a better scaler would
    give). "deblock" is a simple edge filter across the 8x8 block borders,
    a stand-in for what the knusperli / jpeg-quantsmooth projects do properly
    (used as well when their programs are on PATH: --post knusperli,jpegqs).
  * SSIM / PSNR rank pictures, they do not replace looking at them:
    --save-dir writes the best pick of each fps target as PNG.
SPDX-License-Identifier: Apache-2.0
"""
import argparse, csv, io, os, shutil, subprocess, sys, tempfile
import numpy as np
from PIL import Image, ImageDraw, ImageFont, JpegImagePlugin
from skimage.metrics import structural_similarity

# IJG standard luminance / chroma tables (natural order), quality 50
STD_LUM = [16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57,
           69, 56, 14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64,
           81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99]
STD_CHR = [17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99,
           99, 99, 47, 66, 99, 99, 99, 99, 99, 99] + [99] * 32


def ijg_table(std, quality):
    s = 5000 // quality if quality < 50 else 200 - 2 * quality
    return [min(255, max(1, (v * s + 50) // 100)) for v in std]


def estimate_quality(table, std):
    """IJG quality whose table matches best (order-agnostic) and the residual"""
    best = min(range(1, 101), key=lambda q: sum(abs(a - b) for a, b in
                                                zip(sorted(table), sorted(ijg_table(std, q)))))
    res = sum(abs(a - b) for a, b in zip(sorted(table), sorted(ijg_table(std, best))))
    return best, res


def calibrate(path):
    im = Image.open(path)
    n = os.path.getsize(path)
    sub = JpegImagePlugin.get_sampling(im)
    names = {0: "4:4:4", 1: "4:2:2", 2: "4:2:0", -1: "unknown"}
    print(f"{path}: {im.width}x{im.height}, {n} bytes, {n * 8 / (im.width * im.height):.2f} bits/pixel, "
          f"chroma {names.get(sub, sub)}, progressive={bool(im.info.get('progressive'))}")
    qt = getattr(im, "quantization", {})
    for i, std, what in ((0, STD_LUM, "luma"), (1, STD_CHR, "chroma")):
        if i in qt:
            q, res = estimate_quality(list(qt[i]), std)
            print(f"  {what} table: IJG quality {q}, "
                  f"{'identical to the standard table' if res == 0 else f'differs from it (sum of differences {res})'}")
            if i == 0:
                print(f"    -> board q = {q + 100} would ask for this under the \"q - 100\" rule")
    return 0


def synthetic(w=800, h=480, seed=7):
    """A map-like frame: flat areas, outlined roads, thin lines, small text, a route"""
    rng = np.random.default_rng(seed)
    im = Image.new("RGB", (w, h), (242, 239, 233))
    d = ImageDraw.Draw(im)
    for _ in range(40):                                   # blocks
        x, y = int(rng.integers(0, w)), int(rng.integers(0, h))
        d.rectangle([x, y, x + int(rng.integers(30, 120)), y + int(rng.integers(20, 90))],
                    fill=(233, 229, 220))
    d.polygon([(0, 330), (200, 300), (360, 360), (300, 480), (0, 480)], fill=(170, 211, 223))   # water
    d.ellipse([560, 40, 760, 170], fill=(200, 230, 190))                                        # park
    for _ in range(26):                                   # minor roads
        p = [(int(rng.integers(0, w)), int(rng.integers(0, h))) for _ in range(3)]
        d.line(p, fill=(200, 200, 200), width=int(rng.integers(8, 14)))
        d.line(p, fill=(255, 255, 255), width=int(rng.integers(5, 10)))
    for _ in range(6):                                    # main roads
        p = [(int(rng.integers(0, w)), int(rng.integers(0, h))) for _ in range(3)]
        d.line(p, fill=(220, 160, 60), width=24)
        d.line(p, fill=(252, 214, 164), width=18)
    for _ in range(60):                                   # thin lines
        x, y = int(rng.integers(0, w)), int(rng.integers(0, h))
        d.line([(x, y), (x + int(rng.integers(-90, 90)), y + int(rng.integers(-90, 90)))],
               fill=(150, 150, 150), width=1)
    route = [(60, 440), (200, 380), (330, 300), (450, 250), (620, 190), (760, 90)]
    d.line(route, fill=(255, 255, 255), width=22, joint="curve")
    d.line(route, fill=(30, 110, 240), width=14, joint="curve")
    try:
        font = ImageFont.load_default(size=15)
    except TypeError:
        font = ImageFont.load_default()
    for i, t in enumerate(["Nanshan Ave", "Keyuan Rd", "Shennan Blvd", "Haide 3rd Rd", "Bay Park", "No. 12"]):
        d.text((40 + 120 * i, 40 + 60 * (i % 4)), t, fill=(40, 40, 40), font=font)
    d.polygon([(450, 270), (470, 225), (490, 270), (470, 258)], fill=(255, 60, 60), outline="white")   # position arrow
    return im


# ------------------------------------------------------------------ post filters
def deblock(img, T):
    """H.263-style edge smoothing across the 8x8 block borders: where the step is
    small (a blocking step, not a real edge), pull the two sides together"""
    a = np.asarray(img).astype(np.int16)
    for axis in (1, 0):                                   # vertical borders, then horizontal
        v = np.moveaxis(a, axis, 0)
        for b in range(8, v.shape[0] - 1, 8):
            p1, p0, q0, q1 = v[b - 2].copy(), v[b - 1].copy(), v[b].copy(), v[b + 1].copy()
            step = q0 - p0
            m = np.abs(step) < T
            d = np.where(m, step // 4, 0)
            v[b - 1] = p0 + d
            v[b] = q0 - d
            v[b - 2] = p1 + d // 2
            v[b + 1] = q1 - d // 2
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))


def external(tool, jpeg_bytes):
    exe = shutil.which(tool)
    if not exe:
        return None
    with tempfile.TemporaryDirectory() as t:
        src, dst = os.path.join(t, "in.jpg"), os.path.join(t, "out.png" if tool == "knusperli" else "out.jpg")
        open(src, "wb").write(jpeg_bytes)
        if subprocess.run([exe, src, dst], capture_output=True).returncode:
            return None
        return Image.open(dst).convert("RGB")


UP = {"bilinear": Image.BILINEAR, "bicubic": Image.BICUBIC, "lanczos": Image.LANCZOS}


def metrics(a, b):
    x, y = np.asarray(a), np.asarray(b)
    mse = float(np.mean((x.astype(np.float64) - y) ** 2))
    psnr = 99.0 if mse == 0 else 10 * np.log10(255.0 ** 2 / mse)
    return psnr, structural_similarity(x, y, channel_axis=2, data_range=255)


def run(ref, a):
    sw, sh = a.screen
    ref_s = ref.resize((sw, sh), Image.LANCZOS) if ref.size != (sw, sh) else ref
    rows, imgs = [], {}
    for (w, h) in a.sizes:
        small = ref_s.resize((w, h), Image.LANCZOS)
        for q in a.q:
            for sub in a.subs:
                buf = io.BytesIO()
                small.save(buf, "JPEG", quality=q - 100, subsampling={"420": 2, "422": 1, "444": 0}[sub],
                           optimize=False, progressive=False)
                jb = buf.getvalue()
                dec = Image.open(io.BytesIO(jb)).convert("RGB")
                qt = Image.open(io.BytesIO(jb)).quantization[0]
                T = max(6, int(sum(list(qt)[:4]) / 2))
                for post in a.post:
                    if post == "none":
                        pic = dec
                    elif post == "deblock":
                        pic = deblock(dec, T)
                    else:
                        pic = external(post, jb)
                        if pic is None:
                            continue
                    for up in a.up:
                        scr = pic.resize((sw, sh), UP[up])
                        psnr, ssim = metrics(ref_s, scr)
                        fps = 1000.0 / (a.gap_ms + len(jb) * 1000.0 / (a.link_kbps * 1024))
                        key = (w, h, q, sub, post, up)
                        rows.append(dict(size=f"{w}x{h}", q=q, sub=sub, post=post, up=up, bytes=len(jb),
                                         fps=round(fps, 1), psnr=round(psnr, 2), ssim=round(ssim, 4)))
                        imgs[key] = scr
    return rows, imgs


def pareto(rows):
    """pictures nothing else beats in both bytes and SSIM"""
    out = []
    for r in sorted(rows, key=lambda r: (r["bytes"], -r["ssim"])):
        if not out or r["ssim"] > out[-1]["ssim"]:
            out.append(r)
    return out


def show(rows, title):
    print(f"\n{title}")
    print(f"  {'size':>8} {'q':>4} {'sub':>4} {'post':>9} {'upscale':>9} {'bytes':>7} {'fps':>5} {'PSNR':>6} {'SSIM':>7}")
    for r in rows:
        print(f"  {r['size']:>8} {r['q']:>4} {r['sub']:>4} {r['post']:>9} {r['up']:>9} {r['bytes']:>7} "
              f"{r['fps']:>5} {r['psnr']:>6} {r['ssim']:>7}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("ref", nargs="?", help="reference picture (lossless, screen size preferred)")
    ap.add_argument("--calibrate", metavar="JPG", help="what quality / chroma the phone's JPEG has")
    ap.add_argument("--synthetic", action="store_true", help="use a generated map-like frame")
    ap.add_argument("--screen", default="800x480", help="size on the screen (default 800x480)")
    ap.add_argument("--sizes", default="352x208,400x240,480x288,560x336,640x384")
    ap.add_argument("--q", default="120,140,160,180,200", help="board q values (JPEG quality = q - 100)")
    ap.add_argument("--subs", default="420", help="420,422,444")
    ap.add_argument("--post", default="none,deblock", help="none,deblock,knusperli,jpegqs")
    ap.add_argument("--up", default="bilinear,lanczos", help="bilinear,bicubic,lanczos")
    ap.add_argument("--link-kbps", type=float, default=70, help="link speed in KB/s (measured 53..81)")
    ap.add_argument("--gap-ms", type=float, default=12, help="phone's gap between two pictures")
    ap.add_argument("--targets", default="3,5,8,10", help="fps targets for the best-pick list")
    ap.add_argument("--csv", help="write every row here")
    ap.add_argument("--save-dir", help="write the best pick of each fps target as PNG")
    a = ap.parse_args()

    if a.calibrate:
        return calibrate(a.calibrate)
    if a.synthetic:
        ref = synthetic(*map(int, a.screen.split("x")))
        print("synthetic map frame: only shows that the tool works, not what the real map needs")
    elif a.ref:
        ref = Image.open(a.ref).convert("RGB")
    else:
        ap.error("give a reference picture, --synthetic or --calibrate")
    a.screen = tuple(map(int, a.screen.split("x")))
    a.sizes = [tuple(map(int, s.split("x"))) for s in a.sizes.split(",")]
    a.q, a.subs, a.post, a.up = ([int(x) for x in a.q.split(",")], a.subs.split(","),
                                 a.post.split(","), a.up.split(","))
    for s in a.sizes:
        if s[0] % 16 or s[1] % 16:
            print(f"note: {s[0]}x{s[1]} is not a multiple of 16, the board refuses it")
    for p in a.post:
        if p not in ("none", "deblock") and not shutil.which(p):
            print(f"note: {p} is not on PATH, skipped")

    rows, imgs = run(ref, a)
    if a.csv:
        with open(a.csv, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=list(rows[0]))
            w.writeheader()
            w.writerows(rows)
    show(pareto(rows), "best SSIM for the bytes (nothing else is both smaller and better):")
    print("\nbest pick for each fps target (link %.0f KB/s, gap %.0f ms):" % (a.link_kbps, a.gap_ms))
    for t in [float(x) for x in a.targets.split(",")]:
        ok = [r for r in rows if r["fps"] >= t]
        if not ok:
            print(f"  >= {t:g} fps: no choice reaches it")
            continue
        r = max(ok, key=lambda r: r["ssim"])
        base = max((x for x in ok if x["post"] == "none" and x["up"] == "bilinear"), key=lambda x: x["ssim"],
                   default=None)
        gain = f", plain decode + bilinear: SSIM {base['ssim']} at {base['size']} q{base['q']}" if base else ""
        print(f"  >= {t:g} fps: {r['size']} q{r['q']} {r['sub']} {r['post']}/{r['up']}: {r['bytes']} B, "
              f"{r['fps']} fps, SSIM {r['ssim']}{gain}")
        if a.save_dir:
            os.makedirs(a.save_dir, exist_ok=True)
            w, h = map(int, r["size"].split("x"))
            imgs[(w, h, r["q"], r["sub"], r["post"], r["up"])].save(os.path.join(a.save_dir, f"best_{t:g}fps.png"))
    if a.save_dir:
        ref.resize(a.screen, Image.LANCZOS).save(os.path.join(a.save_dir, "reference.png"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
