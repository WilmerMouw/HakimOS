"""Save what the tablet is showing right now as a PNG. usage: python tools/grab.py out.png"""
import pathlib, struct, subprocess, sys, zlib
adb = str(pathlib.Path(__file__).resolve().parents[1] / "build" / "platform-tools" / "adb.exe")
sh = lambda c: subprocess.check_output([adb, "shell", c], text=True)
pid = sh("pidof tabdeck").split()[0]
W, H = 1280, 800
# LVGL's full-screen draw buffer: an anonymous mapping of just over W*H*4 bytes.
start = None
for l in sh(f"cat /proc/{pid}/maps").splitlines():
    f = l.split()
    lo, hi = (int(v, 16) for v in f[0].split("-"))
    # first large allocation of the process, so it sits at the top of this mapping
    if len(f) == 5 and f[1] == "rw-p" and W * H * 4 <= hi - lo:
        start = hi - (W * H * 4 // 4096 + 113) * 4096; break
assert start, "draw buffer not found"
raw = subprocess.check_output([adb, "exec-out", f"dd if=/proc/{pid}/mem bs=4096 skip={start // 4096} count={W * H // 1024 + 1} 2>/dev/null"])
raw = raw[16:]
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
