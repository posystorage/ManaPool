"""Deterministic, pointer-free resource image from the checked-in font pixels.

No FreeType regeneration: every source glyph metric and bitmap byte is retained.
Additional opaque entries (e.g. future models) can be supplied with --entry name=path.
"""
import argparse
import hashlib
import json
import re
import struct
from pathlib import Path

CAPACITY = 0x700000
BASELINE = "aqm-s3-flex-v2"
LAYOUT = "aqm-app4x2-res7-cfgflex-v2"


def export_font(path):
    text = path.read_text(encoding="utf-8")
    def block(name):
        return re.search(r"\b" + name + r"\[\]\s*=\s*\{(.*?)\};", text, re.S).group(1)
    bitmap = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", block("bitmap")))
    glyphs = []
    for record in re.findall(r"\{([^{}]*)\}", block("glyphs")):
        fields = dict((k, int(v)) for k, v in re.findall(r"\.(\w+)\s*=\s*(-?\d+)", record))
        glyphs.append(tuple(fields.get(k, 0) for k in ("bitmap_index", "adv_w", "box_w", "box_h", "ofs_x", "ofs_y")))
    codes = [int(x) for x in re.findall(r"\d+", block("unicode_list"))]
    assert len(glyphs) == len(codes) + 1 and codes == sorted(set(codes))
    for index, advance, w, h, x, y in glyphs:
        assert index + (w * h + 7) // 8 <= len(bitmap)
        assert 0 <= advance <= 65535 and w <= 255 and h <= 255
    line = int(re.search(r"\.line_height=(\d+)", text).group(1))
    base = int(re.search(r"\.base_line=(\d+)", text).group(1))
    descriptors = b"".join(struct.pack("<IIHHhh", *g) for g in glyphs)
    unicode = struct.pack("<" + "H" * len(codes), *codes)
    glyph_offset = 40
    unicode_offset = glyph_offset + len(descriptors)
    bitmap_offset = (unicode_offset + len(unicode) + 3) & ~3
    header = struct.pack("<8s8I", b"AQMFNT1\0", len(codes), glyph_offset, unicode_offset,
                         bitmap_offset, len(bitmap), line, base, codes[-1] + 1)
    data = header + descriptors + unicode
    data += b"\0" * (bitmap_offset - len(data)) + bitmap
    return data, {"glyphs": len(codes), "bitmap_bytes": len(bitmap), "bytes": len(data),
                  "source_sha256": hashlib.sha256(path.read_bytes()).hexdigest()}


def build(root, output, extra=()):
    entries = []
    fonts = {}
    for size in (12, 14, 18, 24, 40):
        data, info = export_font(root / f"components/ui/ui_font_{size}.c")
        name = f"font/{size}"
        entries.append((name, data))
        fonts[name] = info
    for spec in extra:
        name, path = spec.split("=", 1)
        entries.append((name, Path(path).read_bytes()))
    assert 0 < len(entries) <= 64
    assert len(set(n for n, _ in entries)) == len(entries)
    index = bytearray()
    payload = bytearray()
    offset = 64 + 64 * len(entries)
    report = []
    for name, data in entries:
        encoded = name.encode("ascii")
        assert 0 < len(encoded) < 24 and re.fullmatch(r"[a-zA-Z0-9_./-]+", name)
        padding = (-offset) % 4
        payload += b"\0" * padding
        offset += padding
        digest = hashlib.sha256(data).digest()
        index += struct.pack("<24sII32s", encoded, offset, len(data), digest)
        payload += data
        report.append({"name": name, "offset": offset, "size": len(data), "sha256": digest.hex()})
        offset += len(data)
    body = bytes(index + payload)
    image = struct.pack("<8sIIII32s8s", b"AQMRES1\0", 1, len(entries), offset, len(index),
                        hashlib.sha256(body).digest(), b"\0" * 8) + body
    if len(image) > CAPACITY:
        raise ValueError(f"resource pool overflow: {len(image)} > {CAPACITY}")
    digest = hashlib.sha256(image).hexdigest()
    output.mkdir(parents=True, exist_ok=True)
    (output / "resources.bin").write_bytes(image)
    (output / "aqm_resource_build.h").write_text(
        f'#pragma once\n#define AQM_RESOURCE_SHA256 "{digest}"\n'
        f'#define AQM_RESOURCE_SIZE {len(image)}u\n'
        f'#define AQM_BASELINE_ID "{BASELINE}"\n#define AQM_LAYOUT_ID "{LAYOUT}"\n', encoding="ascii")
    metadata = {"schema": 1, "baseline_id": BASELINE, "layout_id": LAYOUT,
                "size": len(image), "capacity": CAPACITY, "free": CAPACITY-len(image),
                "sha256": digest, "entries": report, "fonts": fonts}
    (output / "resources.json").write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
    print(f"resources: {len(image)} / {CAPACITY} bytes; free {CAPACITY-len(image)}; sha256 {digest}")
    return metadata


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--entry", action="append", default=[])
    args = parser.parse_args()
    build(args.root, args.output, args.entry)
