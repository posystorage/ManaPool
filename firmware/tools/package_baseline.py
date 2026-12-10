"""Validate and package app-only OTA plus explicit, offline first-initialization files.

This tool NEVER opens a serial port or invokes erase/write/eFuse commands.
"""
import argparse
import hashlib
import json
import re
import struct
from pathlib import Path
from tempfile import NamedTemporaryFile
from build_resources import BASELINE, LAYOUT, CAPACITY

OTA_MAGIC = b"MNPOTA2\0"
OTA_PRODUCT = b"manapool"
OTA_PROTOCOL = 2
OTA_CONFIG_SCHEMA = 1
OTA_KEY_MARKER = b"MANAPOOL_OTA_P256_KEY:"
OTA_MIN_APP_SIZE = 4096
# Magic, image length, version, image SHA-256, resource SHA-256, board, target,
# baseline, layout, config schema and OTA protocol. The uncompressed SEC1
# public key (65 bytes), raw ECDSA r||s (64 bytes) and ESP app follow.
OTA_HEADER = struct.Struct("<8sI32s32s32s16s8s16s32sHH")
FLASH_HEADER_MIB = 16
SUPPORTED_FLASH_MIB = (16, 32)
KEEP_FLASH_HEADER = ("--flash-mode", "keep", "--flash-freq", "keep", "--flash-size", "keep")
APP_SLOT_SIZE = 0x400000
RESOURCES_OFFSET = 0x820000
CONFIG_OFFSET = RESOURCES_OFFSET + CAPACITY
BOOTLOADER_PATH = "bootloader/bootloader.bin"
PARTITION_PATH = "partition_table/partition-table.bin"
OTADATA_PATH = "ota_data_initial.bin"
APP_PATH = "manapool.bin"
EMPTY_OTADATA = b"\xff" * 0x2000


def sha(data):
    return hashlib.sha256(data).hexdigest()


def validate_partition_table(partition):
    entries = (
        (1, 2, 0x9000, 0x8000, b"nvs"),
        (1, 0, 0x11000, len(EMPTY_OTADATA), b"otadata"),
        (1, 1, 0x13000, 0x1000, b"phy_init"),
        (0, 16, 0x20000, APP_SLOT_SIZE, b"ota_0"),
        (0, 17, 0x420000, APP_SLOT_SIZE, b"ota_1"),
        (1, 64, RESOURCES_OFFSET, CAPACITY, b"resources"),
    )
    expected = b"".join(struct.pack("<HBBII16sI", 0x50AA, *entry, 0) for entry in entries)
    expected += b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(expected, usedforsecurity=False).digest()
    if partition != expected.ljust(0xC00, b"\xff"):
        raise ValueError(f"Invalid partition table for {LAYOUT}; expected the fixed table with no storage entry")


def validate_build_settings(build, app_path=APP_PATH):
    flash = json.loads((build / "flasher_args.json").read_text(encoding="utf-8"))
    if (flash["extra_esptool_args"]["chip"] != "esp32s3"
            or flash["flash_settings"]["flash_size"] != f"{FLASH_HEADER_MIB}MB"):
        raise ValueError(f"Expected an ESP32-S3 build with a fixed {FLASH_HEADER_MIB} MiB image header")
    expected = {
        "bootloader": ("0x0", BOOTLOADER_PATH),
        "partition-table": ("0x8000", PARTITION_PATH),
        "otadata": ("0x11000", OTADATA_PATH),
        "app": ("0x20000", app_path),
    }
    for name, (offset, path) in expected.items():
        component = flash[name]
        if (component["offset"] != offset or component["file"] != path
                or component["encrypted"] != "false" or flash["flash_files"].get(offset) != path):
            raise ValueError(f"Invalid {name} flash settings for {LAYOUT}")


def validate_esp_image(image, minimum, maximum, name):
    if (not minimum <= len(image) <= maximum
            or image[0] != 0xE9 or image[12:14] != b"\x09\x00"
            or image[3] >> 4 != 4  # ESP32-S3 image header code for 16 MiB
            or image[23] != 1 or hashlib.sha256(image[:-32]).digest() != image[-32:]):
        raise ValueError(f"Invalid {name} size, ESP32-S3 header, or SHA-256")


def load_build(build, version):
    validate_build_settings(build)
    partition = (build / PARTITION_PATH).read_bytes()
    validate_partition_table(partition)
    metadata = json.loads((build / "resources/resources.json").read_text(encoding="utf-8"))
    resources = (build / "resources/resources.bin").read_bytes()
    if (not 0 < len(resources) <= CAPACITY or len(resources) != metadata["size"]
            or sha(resources) != metadata["sha256"]
            or metadata["baseline_id"] != BASELINE or metadata["layout_id"] != LAYOUT):
        raise ValueError("Invalid resource size, SHA-256, or baseline/layout")
    app = (build / APP_PATH).read_bytes()
    validate_esp_image(app, OTA_MIN_APP_SIZE, APP_SLOT_SIZE, "app image")
    if struct.unpack_from("<I", app, 32)[0] != 0xABCD5432:
        raise ValueError("Image is not an ESP32-S3 app with a valid application descriptor")
    image_version = app[48:80].split(b"\0", 1)[0].decode("utf-8")
    if image_version != version:
        raise ValueError(f"Build version {version} differs from embedded version {image_version}")
    if app[80:112].split(b"\0", 1)[0] != OTA_PRODUCT:
        raise ValueError("App descriptor has a different project name from ManaPool")
    # The ESP image descriptor and resource binding must both be in this app.
    if metadata["sha256"].encode() not in app or BASELINE.encode() not in app or LAYOUT.encode() not in app:
        raise ValueError("App does not bind this resource image and baseline/layout")
    return app, resources, partition


def sign_ota_header(header, app, signing_key_file, public_key_file):
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec, utils

    public_hex = public_key_file.read_text(encoding="ascii").strip().lower()
    if not re.fullmatch(r"04[0-9a-f]{128}", public_hex):
        raise ValueError("Expected a 65-byte uncompressed P-256 public key in hex")
    public_key = bytes.fromhex(public_hex)
    if (OTA_KEY_MARKER + public_hex.encode("ascii") + b"\0") not in app:
        raise ValueError("App has a different OTA publisher key; rebuild with MANAPOOL_OTA_PUBLIC_KEY_FILE")

    try:
        signing_key = serialization.load_pem_private_key(signing_key_file.read_bytes(), password=None)
    except (TypeError, ValueError):
        raise ValueError("Expected an unencrypted P-256 private key in PEM format") from None
    if (not isinstance(signing_key, ec.EllipticCurvePrivateKey)
            or not isinstance(signing_key.curve, ec.SECP256R1)):
        raise ValueError("OTA signing key must use P-256")
    derived = signing_key.public_key().public_bytes(
        serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
    if derived != public_key:
        raise ValueError("The OTA private key does not match the firmware publisher key")
    r, s = utils.decode_dss_signature(signing_key.sign(header, ec.ECDSA(hashes.SHA256())))
    return public_key, r.to_bytes(32, "big") + s.to_bytes(32, "big")


def write_ota(build, path, version, app, resources, signing_key_file, public_key_file):
    encoded_version = version.encode("ascii")
    if not 1 <= len(encoded_version) <= 31 or any(not 0x21 <= byte <= 0x7e for byte in encoded_version):
        raise ValueError("OTA image version must be 1 to 31 visible ASCII bytes")
    header = OTA_HEADER.pack(
        OTA_MAGIC, len(app), encoded_version, hashlib.sha256(app).digest(),
        hashlib.sha256(resources).digest(), b"esp32s3-monitor", b"esp32s3",
        BASELINE.encode("ascii"), LAYOUT.encode("ascii"), OTA_CONFIG_SCHEMA, OTA_PROTOCOL,
    )
    public_key, signature = sign_ota_header(header, app, signing_key_file, public_key_file)
    path.parent.mkdir(parents=True, exist_ok=True)
    # Keep staging in the build workspace. Replace the previous release only
    # after the new package is complete.
    with NamedTemporaryFile(dir=build, prefix="manapool-ota-", suffix=".tmp", delete=False) as file:
        staged = Path(file.name)
        try:
            file.write(header)
            file.write(public_key)
            file.write(signature)
            file.write(app)
            file.close()
            staged.replace(path)
        finally:
            staged.unlink(missing_ok=True)
    print(f"Published OTA package: {path}")


def package(build, out, version, signing_key_file=None, public_key_file=None):
    app, resources, partition = load_build(build, version)
    bootloader = (build / BOOTLOADER_PATH).read_bytes()
    validate_esp_image(bootloader, 56, 0x8000, "bootloader")
    otadata = (build / OTADATA_PATH).read_bytes()
    if otadata != EMPTY_OTADATA:
        raise ValueError("Invalid initial OTA data; expected 0x2000 erased bytes to select ota_0")

    ota_file = out / "ota/app.bin"
    if signing_key_file is not None:
        write_ota(build, ota_file, version, app, resources, signing_key_file, public_key_file)
    elif ota_file.exists():
        raise ValueError("Choose an initialization-only output directory without an existing OTA package")
    init = out / "first-initialization"
    init.mkdir(parents=True, exist_ok=True)
    parts = []
    # Deliberately one initialized app slot. otadata_initial selects initial boot;
    # subsequent app-only OTA writes the other slot and uses rollback validation.
    for offset, name, data in (
        (0x0, "bootloader.bin", bootloader),
        (0x8000, "partition-table.bin", partition),
        (0x11000, OTADATA_PATH, otadata),
        (0x20000, "app.bin", app),
        (RESOURCES_OFFSET, "resources.bin", resources),
    ):
        (init / name).write_bytes(data)
        parts.append({"offset": hex(offset), "file": name, "size": len(data), "sha256": sha(data)})

    plan = {
        "schema": 2,
        "product": OTA_PRODUCT.decode("ascii"),
        "target": "esp32s3",
        "firmware_version": version,
        "baseline_id": BASELINE,
        "layout_id": LAYOUT,
        "supported_flash_mib": SUPPORTED_FLASH_MIB,
        "flash_header_mib": FLASH_HEADER_MIB,
        "flash_header_args": KEEP_FLASH_HEADER,
        "requires_full_erase": True,
        "preserves_configuration": False,
        "parts": parts,
        "note": "Offline artifacts. Initialization requires explicit operator authorization and whole-chip erase.",
    }
    (init / "initialization.json").write_text(json.dumps(plan, indent=2) + "\n", encoding="utf-8")
    sizes = {
        "app_size": len(app),
        "app_slot": APP_SLOT_SIZE,
        "app_free": APP_SLOT_SIZE - len(app),
        "resource_size": len(resources),
        "resource_free": CAPACITY - len(resources),
        "config_offset": CONFIG_OFFSET,
        "config_raw_by_flash_mib": {
            size_mib: (size_mib << 20) - CONFIG_OFFSET for size_mib in SUPPORTED_FLASH_MIB
        },
        "config_warning": "Raw capacity before FAT and wear-leveling overhead; runtime free-space admission still applies.",
    }
    (out / "size-report.json").write_text(json.dumps(sizes, indent=2) + "\n", encoding="utf-8")
    print(f"Packaged app {len(app)}/{APP_SLOT_SIZE} bytes, resources {len(resources)}/{CAPACITY}; no device operations")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    output = parser.add_mutually_exclusive_group(required=True)
    output.add_argument("--output", type=Path, help="Package signed OTA and first initialization")
    output.add_argument("--ota-file", type=Path, help="Publish only the signed single-file OTA image")
    parser.add_argument("--version", required=True)
    parser.add_argument("--signing-key", type=Path, help="P-256 private key PEM file supplied by the publisher")
    parser.add_argument("--public-key", type=Path, help="The same SEC1 hex public key used for the firmware build")
    parser.add_argument("--initialization-only", action="store_true", help="Generate first-initialization files only")
    args = parser.parse_args()
    if args.initialization_only:
        if args.output is None or args.signing_key is not None or args.public_key is not None:
            parser.error("--initialization-only requires --output and does not accept signing keys")
    elif args.signing_key is None or args.public_key is None:
        parser.error("signed OTA packaging requires --signing-key and --public-key")
    try:
        if args.ota_file is not None:
            app, resources, _ = load_build(args.build, args.version)
            write_ota(args.build, args.ota_file, args.version, app, resources, args.signing_key, args.public_key)
        else:
            package(args.build, args.output, args.version, args.signing_key, args.public_key)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
