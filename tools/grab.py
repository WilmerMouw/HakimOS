"""Save what the tablet is showing right now as a PNG. usage: python tools/grab.py out.png"""
import pathlib, struct, subprocess, sys, zlib
adb = str(pathlib.Path(__file__).resolve().parents[1] / "build" / "platform-tools" / "adb.exe")
sh = lambda c: subprocess.check_output([adb, "shell", c], text=True)
pid = sh("pidof tabdeck").split()[0]
import os
W, H = int(os.environ.get("GRAB_W", 1280)), int(os.environ.get("GRAB_H", 800))
# LVGL's full-screen draw buffer lives in a large anonymous mapping. It is found by its
# first rows, which are always the background colour.
raw, size = None, W * H * 4
for l in sh(f"cat /proc/{pid}/maps").splitlines():
    f = l.split()
    lo, hi = (int(v, 16) for v in f[0].split("-"))
    if len(f) != 5 or f[1] != "rw-p" or hi - lo < size:
        continue
    mem = subprocess.check_output([adb, "exec-out", f"dd if=/proc/{pid}/mem bs=4096 skip={lo // 4096} count={(hi - lo) // 4096} 2>/dev/null"])
    for px in (b"\x0d\x0b\x0b\xff", b"\x0d\x0b\x0b\x00", b"\x03\x02\x02\xff", b"\x03\x02\x02\x00", b"\x02\x02\x02\xff", b"\x02\x02\x02\x00", b"\x78\x14\x1e\xff") + tuple(bytes((b, g, g, a)) for g in range(24, 32) for b in range(24, 34) for a in (255, 0)):
        at = mem.find(px * (W * 6))
        if at >= 0 and at + size <= len(mem):
            raw = mem[at:at + size]
            break
    for px in (b"\xf6\x82\x3b\xff", b"\xf6\x82\x3b\x00"):   # the blue edge while Hakim listens (5 rows)
        at = -1 if raw else mem.find(px * (W * 5))
        if at >= 0 and at + size <= len(mem):
            raw = mem[at:at + size]
    if not raw:   # gradient background: look for a uniform first row whose next row is uniform too and nearly the same colour
        for at in range(0, len(mem) - size, 4):
            px = mem[at:at + 4]
            if px[3] == 255 and px[0] < 80 and mem[at:at + 4 * W] == px * W and mem[at + 4 * W:at + 8 * W] == mem[at + 4 * W:at + 4 * W + 4] * W \
               and abs(mem[at + 4 * W] - px[0]) <= 2 and mem[at + 4 * W * 6:at + 4 * W * 6 + 4 * W] == mem[at + 4 * W * 6:at + 4 * W * 6 + 4] * W:
                raw = mem[at:at + size]
                break
    if raw:
        break
assert raw, "draw buffer not found"
out = bytearray()
for y in range(H):
    out.append(0)
    for x in range(W):
        o = (y * W + x) * 4
        out += bytes((raw[o + 2], raw[o + 1], raw[o]))
def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(out))) + chunk(b"IEND", b"")
open(sys.argv[1], "wb").write(png)
print("ok")
