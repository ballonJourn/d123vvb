#!/usr/bin/env python3
"""
pic_dump_decode.py - turn the "ble_navi dump" console text back into JPEG files

  ble_navi save          # board: keep the next picture the phone sends
  ble_navi dump          # board: print it (about 2 s for 17 KB at 115200 baud)
  python3 pic_dump_decode.py serial_log.txt [-o out_dir]

Reads any text (a terminal log with time stamps is fine), finds the JPGDUMP
header and the "J<idx>:<base64>:<crc16>" lines after it, checks every line's
CRC16 and the whole picture's CRC32, and writes <out_dir>/pic_<n>_<w>x<h>.jpg.
A dump that lost lines (another thread printed in the middle of one) is
reported with the missing line numbers: run "ble_navi dump" again and append
the new text. Lines of the same picture found anywhere in the file are merged.
Format: see pic_dump.h.   SPDX-License-Identifier: Apache-2.0
"""
import argparse, base64, binascii, os, re, sys

HEAD = re.compile(r"JPGDUMP lines=(\d+) len=(\d+) crc32=([0-9A-F]{8}) w=(\d+) h=(\d+)")
LINE = re.compile(r"(?<![A-Za-z0-9])J([0-9A-F]{4}):([A-Za-z0-9+/=]{4,80}):([0-9A-F]{4})")


def crc16_ccitt_false(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def decode_text(text: str):
    """-> list of dicts: lines, len, crc32, w, h, chunks{idx: bytes}, bad_lines"""
    heads = list(HEAD.finditer(text))
    pics = {}
    for i, m in enumerate(heads):
        n, ln, crc, w, h = int(m[1]), int(m[2]), m[3], int(m[4]), int(m[5])
        end = heads[i + 1].start() if i + 1 < len(heads) else len(text)
        key = (n, ln, crc, w, h)          # the same picture dumped twice is one picture
        p = pics.setdefault(key, {"lines": n, "len": ln, "crc32": crc, "w": w, "h": h,
                                  "chunks": {}, "bad": 0})
        for lm in LINE.finditer(text, m.end(), end):
            idx, b64, c16 = int(lm[1], 16), lm[2], int(lm[3], 16)
            if crc16_ccitt_false(f"{lm[1]}:{b64}".encode()) != c16:
                p["bad"] += 1
                continue
            try:
                p["chunks"].setdefault(idx, base64.b64decode(b64, validate=True))
            except binascii.Error:
                p["bad"] += 1
    return list(pics.values())


def assemble(p):
    """-> (jpeg bytes or None, [missing line numbers], crc ok)"""
    missing = [i for i in range(p["lines"]) if i not in p["chunks"]]
    if missing:
        return None, missing, False
    data = b"".join(p["chunks"][i] for i in range(p["lines"]))[: p["len"]]
    ok = len(data) == p["len"] and f"{binascii.crc32(data) & 0xFFFFFFFF:08X}" == p["crc32"]
    return data, [], ok


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("log", help="text with the dump ('-' = stdin)")
    ap.add_argument("-o", "--out", default=".", help="output directory")
    a = ap.parse_args()
    text = sys.stdin.read() if a.log == "-" else open(a.log, encoding="utf-8", errors="replace").read()
    pics = decode_text(text)
    if not pics:
        print("no JPGDUMP header found (did \"ble_navi dump\" print, was the log saved whole?)")
        return 2
    os.makedirs(a.out, exist_ok=True)
    rc = 0
    for n, p in enumerate(pics, 1):
        data, missing, ok = assemble(p)
        tag = f"picture {n}: {p['w']}x{p['h']}, {p['len']} bytes, {p['lines']} lines"
        if data is None:
            shown = ", ".join(map(str, missing[:12])) + (" ..." if len(missing) > 12 else "")
            print(f"{tag}: {len(missing)} lines missing ({shown}), {p['bad']} damaged lines -> "
                  f"run \"ble_navi dump\" again and append the output")
            rc = 1
        elif not ok:
            print(f"{tag}: all lines present but the CRC32 differs -> not written")
            rc = 1
        else:
            path = os.path.join(a.out, f"pic_{n}_{p['w']}x{p['h']}.jpg")
            open(path, "wb").write(data)
            print(f"{tag}: ok -> {path}")
    return rc


if __name__ == "__main__":
    sys.exit(main())
