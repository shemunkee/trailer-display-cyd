"""Turns a 320x240 24-bit BMP into include/sleep_photo.h (SPEC.md 6.10).

    sips -z 240 320 crop.bmp --out photo.bmp
    python3 tools/make_sleep_photo.py photo.bmp
"""
import struct
import sys
from pathlib import Path

W, H = 320, 240
data = Path(sys.argv[1]).read_bytes()
start, w, h, bits = *struct.unpack_from("<I", data, 10), *struct.unpack_from("<ii", data, 18), struct.unpack_from("<H", data, 28)[0]
if (w, abs(h)) != (W, H) or bits not in (24, 32):
    sys.exit(f"Need a {W}x{H} 24- or 32-bit BMP, got {w}x{abs(h)}, {bits}-bit")
size = bits // 8
stride = (w * size + 3) // 4 * 4
lines = []
for y in range(H):
    row = start + stride * (H - 1 - y if h > 0 else y)
    px = []
    for x in range(W):
        b, g, r = data[row + x * size : row + x * size + 3]
        px.append(f"0x{(r >> 3) << 11 | (g >> 2) << 5 | b >> 3:04x}")
    lines.append(",".join(px) + ",")
out = Path(__file__).parent.parent / "include" / "sleep_photo.h"
out.write_text(
    "// Made by tools/make_sleep_photo.py, RGB565. Shown on one display only (SPEC.md 6.10).\n"
    "#pragma once\n\n#include <stdint.h>\n\n"
    f"static constexpr int SLEEP_PHOTO_W = {W}, SLEEP_PHOTO_H = {H};\n"
    "static const uint16_t sleep_photo[SLEEP_PHOTO_W * SLEEP_PHOTO_H] = {\n" + "\n".join(lines) + "\n};\n"
)
print("Wrote", out)
