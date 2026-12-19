"""Make a boot image that starts tabdeck, from the mainline TWRP image for the SM-T560.

usage: python make_bootimg.py <twrp-recovery.img> <out.img>
Kernel, device tree and ramdisk come from TWRP; the app is added to the ramdisk and
the recovery service is pointed at it.
"""
import hashlib, lzma, pathlib, struct, sys

root = pathlib.Path(__file__).resolve().parent
d = open(sys.argv[1], "rb").read()
assert d[:8] == b"ANDROID!"
ks, _, rs, _, ss, _, _, pg, dts, _ = struct.unpack("<10I", d[8:48])
al = lambda n: (n + pg - 1) // pg * pg
ro = pg + al(ks)
kernel = d[pg:pg + ks]
raw = lzma.decompress(d[ro:ro + rs])
do = ro + al(rs) + al(ss)
dt = d[do:do + dts]

entries, i = [], 0
while True:
    assert raw[i:i + 6] == b"070701"
    v = [int(raw[i + 6 + 8 * k:i + 14 + 8 * k], 16) for k in range(13)]
    name = raw[i + 110:i + 110 + v[11] - 1].decode()
    i = (i + 110 + v[11] + 3) & ~3
    data = raw[i:i + v[6]]
    i = (i + v[6] + 3) & ~3
    if name == "TRAILER!!!":
        break
    entries.append([v, name, data])

rc = next(e for e in entries if e[1] == "init.recovery.service.rc")
old = b"service recovery /system/bin/recovery"
assert old in rc[2]
rc[2] = rc[2].replace(old, b"service recovery /system/bin/sh /tabdeck/init.sh")

def add(name, mode, data):
    entries.append([[900000 + len(entries), mode, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0], name, data])
add("tabdeck", 0o40755, b"")
add("tabdeck/tabdeck", 0o100755, (root / "build/tabdeck-shell-arm").read_bytes())
add("tabdeck/btaudiod", 0o100755, (root / "build/btaudiod").read_bytes())
add("tabdeck/profile.json", 0o100644, (root / "profiles/default.json").read_bytes())
add("tabdeck/init.sh", 0o100755, (root / "shell/tablet-init.sh").read_bytes().replace(b"\r", b""))

out = bytearray()
def put(v, name, data):
    n = name.encode() + b"\0"
    v = list(v); v[6] = len(data); v[11] = len(n); v[12] = 0
    out.extend(b"070701" + "".join("%08X" % x for x in v).encode() + n)
    out.extend(b"\0" * (-len(out) % 4)); out.extend(data); out.extend(b"\0" * (-len(out) % 4))
for e in entries:
    put(*e)
put([0] * 13, "TRAILER!!!", b"")

rd = lzma.compress(bytes(out), check=lzma.CHECK_CRC32,
                   filters=[{"id": lzma.FILTER_LZMA2, "preset": 9 | lzma.PRESET_EXTREME}])
pad = lambda b: b + b"\0" * (-len(b) % pg)
h = bytearray(d[:pg])
struct.pack_into("<I", h, 16, len(rd))
sha = hashlib.sha1()
for part in (kernel, rd, b"", dt):
    sha.update(part); sha.update(struct.pack("<I", len(part)))
h[576:608] = sha.digest().ljust(32, b"\0")
img = bytes(h) + pad(kernel) + pad(rd) + pad(dt)
print(f"image {len(img)} bytes, partition 16777216, free {16777216 - len(img)}")
assert len(img) <= 16777216, "does not fit"
open(sys.argv[2], "wb").write(img)
