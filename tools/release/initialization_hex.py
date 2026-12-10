"""Generate the full sparse Intel HEX and verify it against the release manifest."""
import argparse
import hashlib
import json
import subprocess
import sys
from pathlib import Path

from intelhex import IntelHex


def build_hex(package, output):
    plan = json.loads((package / "initialization.json").read_text(encoding="utf-8"))
    offsets = {"bootloader.bin": 0, "partition-table.bin": 0x8000,
               "ota_data_initial.bin": 0x11000, "app.bin": 0x20000, "resources.bin": 0x820000}
    parts = plan["parts"]
    if len(parts) != len(offsets) or {p["file"]: int(p["offset"], 16) for p in parts} != offsets:
        raise ValueError("Incomplete or unexpected initialization layout")
    args = []
    for part in parts:
        args.extend((part["offset"], str(package / part["file"])))
    subprocess.run([sys.executable, "-m", "esptool", "--chip", "esp32s3", "merge-bin",
                    "--format", "hex", "--output", str(output), *args], check=True)
    image = IntelHex(str(output))
    segments = sorted((offsets[p["file"]], offsets[p["file"]] + p["size"]) for p in parts)
    if image.segments() != segments:
        raise ValueError("Intel HEX addresses differ from the initialization manifest")
    for part in parts:
        start = offsets[part["file"]]
        data = image.tobinstr(start=start, size=part["size"])
        if hashlib.sha256(data).hexdigest() != part["sha256"]:
            raise ValueError(f'Intel HEX data mismatch: {part["file"]}')


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    build_hex(args.package, args.output)
