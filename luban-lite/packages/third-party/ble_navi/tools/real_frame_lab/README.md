# real_frame_lab: what can the board do to a real 尔雅 map picture?

Sample: `../samples/erya_map_640x384_q80.jpg`, dumped from the board (`ble_navi save` / `dump`,
2026-12-17, 49247 bytes, CRC32 C7090435). Calibrated with `jpeg_rd_study.py --calibrate`:
standard IJG tables, quality 80 (= board q 180), 4:2:0, baseline.

Reference = the sample upscaled to 800x480; the smaller pictures are Lanczos-downscaled from it and
re-encoded with the same tables (a real lower-resolution render by the phone may be sharper).
Needs python3, pillow, numpy, scipy, scikit-image.

| script | question |
|---|---|
| `error_split.py` | how much of the loss is resolution, how much is JPEG |
| `upscalers.py` | bilinear (what LVGL does now) vs Lanczos, clamped unsharp, iterative back-projection |
| `dct_restore.py` | quantisation-aware restoration (sigma filter + clamp every DCT coefficient into its quantisation cell) |
| `chroma_guided.py` | 4:2:0 chroma upsampled with the luma as guide (joint bilateral) |

## Result (SSIM against the reference, 800x480 on screen)

* Every board-side pixel algorithm above moves SSIM by -0.01 .. +0.01 (<= 0.3 dB). None is worth CPU time
  next to the Bluetooth receive path. `pic_enh` (earlier, synthetic map) gave the same answer.
* The loss is JPEG quantisation at low q, not resolution: at 480x288 q120 lossless resize alone gives SSIM 0.977,
  after the JPEG 0.806. Luma and chroma both contribute (true luma + JPEG chroma 0.918, JPEG luma + true chroma 0.846).
  Information the encoder threw away cannot be reconstructed from the decoded picture.
* What buys quality is bytes. Best SSIM for the bytes (60 KB/s link, 12 ms gap), post none/bilinear to lanczos:

  | bytes | fps | pick | SSIM |
  |---|---|---|---|
  | 5.2 KB | 10.3 | 320x192 q120 | 0.709 |
  | 6.7 KB | 8.3 | 320x192 q130 | 0.744 |
  | 9.5 KB | 6.0 | 400x240 q130 | 0.801 |
  | 13 KB | 4.5 | 480x288 q130 | 0.838 |
  | 24 KB | 2.5 | 480x288 q170 | 0.900 |

  640x384 q180 (49 KB) is 1.1 fps on this link.
* Lanczos instead of LVGL's bilinear stretch: +0.007 SSIM, not a reason to leave the hardware scaler.

So with the link at 55..65 KB/s, quality and fps trade one for one; the way to get both is a faster link
(`ble_navi conn 8 8`, `conn 6 6`, see ../../README.md).
