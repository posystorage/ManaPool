"""Developer CLI for a locally built ManaPool first-initialization directory."""
import argparse
from importlib.metadata import version as installed_version
import json
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "firmware/tools"))
import package_baseline as fw

OFFSETS = {
    "bootloader.bin": 0,
    "partition-table.bin": 0x8000,
    "ota_data_initial.bin": 0x11000,
    "app.bin": 0x20000,
    "resources.bin": fw.RESOURCES_OFFSET,
}


def default_package():
    cmake = (ROOT / "firmware/CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(r'^set\(PROJECT_VER\s+"(\d+\.\d+\.\d+)"\)', cmake, re.M)
    if not match:
        raise ValueError("无法确定项目固件版本，请用 --package 指定首次初始化目录。")
    return ROOT / "workspace/release" / match[1] / "first-initialization"


def load_verified_images(directory, public_key_file):
    plan = json.loads((directory / "initialization.json").read_text(encoding="utf-8"))
    required = {
        "schema": 2, "product": "manapool", "target": "esp32s3",
        "baseline_id": fw.BASELINE, "layout_id": fw.LAYOUT,
        "flash_header_mib": fw.FLASH_HEADER_MIB,
        "flash_header_args": list(fw.KEEP_FLASH_HEADER),
        "supported_flash_mib": list(fw.SUPPORTED_FLASH_MIB),
    }
    if (any(plan.get(k) != v for k, v in required.items())
            or plan.get("requires_full_erase") is not True
            or plan.get("preserves_configuration") is not False):
        raise ValueError("初始化清单与 ManaPool 板型或分区布局不匹配。")
    parts = plan["parts"]
    if len(parts) != len(OFFSETS) or {p["file"] for p in parts} != set(OFFSETS):
        raise ValueError("初始化包必须包含指定的五个镜像。")
    images = {}
    for part in parts:
        name = part["file"]
        data = (directory / name).read_bytes()
        if (int(part["offset"], 16) != OFFSETS[name] or len(data) != part["size"]
                or fw.sha(data) != part["sha256"]):
            raise ValueError(f"{name} 地址、大小或 SHA-256 不匹配。")
        images[name] = data

    fw.validate_partition_table(images["partition-table.bin"])
    fw.validate_esp_image(images["bootloader.bin"], 56, 0x8000, "bootloader")
    app = images["app.bin"]
    fw.validate_esp_image(app, 288, fw.APP_SLOT_SIZE, "app")
    public_hex = public_key_file.read_text(encoding="ascii").strip().lower()
    resources = images["resources.bin"]
    if (not re.fullmatch(r"04[0-9a-f]{128}", public_hex)
            or fw.OTA_KEY_MARKER + public_hex.encode() + b"\0" not in app
            or app[32:36] != b"\x32\x54\xcd\xab"
            or app[48:80].split(b"\0", 1)[0].decode() != plan["firmware_version"]
            or app[80:112].split(b"\0", 1)[0] != fw.OTA_PRODUCT
            or not 0 < len(resources) <= fw.CAPACITY or fw.sha(resources).encode() not in app
            or fw.BASELINE.encode() not in app or fw.LAYOUT.encode() not in app
            or images["ota_data_initial.bin"] != fw.EMPTY_OTADATA):
        raise ValueError("镜像版本、项目、发行公钥、资源绑定或初始 OTA 数据不匹配。")

    return plan, images


def validated_images(directory, staging):
    plan, images = load_verified_images(directory, ROOT / "firmware/keys/ota-release-p256.hex")
    print(f"初始化包：{directory}\n固件版本：{plan['firmware_version']}", flush=True)
    args = []
    for name, address in OFFSETS.items():
        path = staging / name
        path.write_bytes(images[name])
        print(f"  {address:#08x}  {name}  {len(images[name]):,} B")
        args.extend([hex(address), str(path)])
    return args


def select_port(requested):
    from serial.tools.list_ports import comports
    ports = list(comports())
    if requested:
        for item in ports:
            if item.device.casefold() == requested.casefold():
                return item.device
        raise ValueError(f"串口 {requested} 未连接。")
    targets = [p.device for p in ports if (p.vid, p.pid) == (0x303A, 0x1001)]
    if len(targets) != 1:
        raise ValueError(f"检测到 {len(targets)} 个 ESP 原生 USB 串口 {targets}。请进入 USB BOOT 模式，或用 --port COM号 指定。")
    return targets[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="离线校验，不打开串口")
    parser.add_argument("--port", help="指定串口，例如 COM7")
    parser.add_argument("--package", type=Path, help="含 initialization.json 的目录")
    args = parser.parse_args()
    tmp = ROOT / "workspace/tmp"
    tmp.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix="initial-flash-", dir=tmp) as temp:
        images = validated_images((args.package or default_package()).resolve(), Path(temp))
        if installed_version("esptool").split(".")[0] != "5":
            raise ValueError("需要 esptool 5.x，请使用 ESP-IDF Python 环境。")
        if args.check:
            print("离线预检通过，未访问串口。")
            return
        port = select_port(args.port)
        cmd = [sys.executable, "-B", "-m", "esptool", "--chip", "esp32s3",
               "--port", port, "--baud", "460800", "--before", "no-reset"]
        stay = [*cmd, "--after", "no-reset"]
        probe = subprocess.run([*stay, "--no-stub", "flash-id"], capture_output=True,
                               text=True, errors="replace")
        print(probe.stdout, probe.stderr, flush=True)
        probe.check_returncode()
        capacity = re.search(r"(?m)^\s*Detected flash size:\s*(\d+)MB\s*$", probe.stdout)
        if not capacity or int(capacity[1]) not in fw.SUPPORTED_FLASH_MIB:
            raise ValueError("未确认设备的 Flash 为支持的 16/32 MiB，已停止。")
        answer = input(f"即将整片擦除 {port}，设备账号、Wi-Fi 和配对配置会丢失。已确认凭证取回电脑？输入 Y 继续：")
        if answer.strip().upper() != "Y":
            print("已取消，未擦写。")
            return
        subprocess.run([*stay, "write-flash", "--erase-all", *fw.KEEP_FLASH_HEADER, *images], check=True)
        subprocess.run([*cmd, "--after", "watchdog-reset", "verify-flash", *fw.KEEP_FLASH_HEADER, *images], check=True)
        print("五个镜像回读校验通过，已请求复位。若设备仍在 BOOT 模式，请松开 BOOT 后按 RESET。")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, KeyError, TypeError, EOFError, ImportError, subprocess.CalledProcessError) as error:
        sys.exit(f"初始化未完成：{error}")
