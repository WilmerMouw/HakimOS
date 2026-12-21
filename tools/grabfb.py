"""Save the tablet's framebuffer (fbdev tablets such as the Tab S2) as a PNG, half size. usage: python tools/grabfb.py out.png [W H]"""
import pathlib, struct, subprocess, sys, zlib
adb = str(pathlib.Path(__file__).resolve().parents[1] / "build" / "platform-tools" / "adb.exe")
W, H = (int(sys.argv[2]), int(sys.argv[3])) if len(sys.argv) > 3 else (2048, 1536)
raw = subprocess.check_output([adb, "exec-out", f"dd if=/dev/graphics/fb0 bs=65536 count={W * H * 4 // 65536 + 1} 2>/dev/null"])[:W * H * 4]
out = bytearray()
for y in range(0, H, 2):
    out.append(0)
    row = raw[y * W * 4:(y + 1) * W * 4]
    for x in range(0, W, 2):
        o = x * 4
        out += bytes((row[o], row[o + 1], row[o + 2]))
def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W // 2, H // 2, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(out))) + chunk(b"IEND", b"")
open(sys.argv[1], "wb").write(png); print("ok")
