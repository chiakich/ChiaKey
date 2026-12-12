# Scripts/make-pbzx.py < cpio > Payload: the chunked xz ("pbzx") payload Installer reads since 10.10
import sys, struct, lzma
CHUNK = 16 << 20
src, out = sys.stdin.buffer, sys.stdout.buffer
out.write(b'pbzx' + struct.pack('>Q', CHUNK))
while True:
    raw = src.read(CHUNK)
    if not raw: break
    xz = lzma.compress(raw, format=lzma.FORMAT_XZ, check=lzma.CHECK_NONE, preset=6)
    # a chunk that does not shrink is stored as is, as pkgbuild does
    data = xz if len(xz) < len(raw) else raw
    out.write(struct.pack('>QQ', len(raw), len(data)) + data)
