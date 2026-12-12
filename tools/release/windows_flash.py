"""Build an offline Windows initialization ZIP. Never connects to a device."""
import argparse
import hashlib
from io import BytesIO
from pathlib import Path
import re
import sys
from tempfile import NamedTemporaryFile
from urllib.request import urlopen
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/flash"))
from initialize import load_verified_images
from initialization_hex import build_hex

NAME = "ManaPool-initialization-windows-x64.zip"
IMAGE = "ManaPool-initialization.hex"
TOOL_PACKAGE = "esptool-v5.7.0-windows-amd64.zip"
TOOL_SHA256 = "a98579b64ff42147e43dabfdcdc17fe9ae697d78af0eed129cf8bc016ac31916"
# These are public upstream release files, never components of the source tree.
INPUTS = {
    TOOL_PACKAGE: (
        f"https://github.com/espressif/esptool/releases/download/v5.7.0/{TOOL_PACKAGE}",
        "c97911246149141eab535b3a6dd5367cd3c16ba17098bce27ac6af780708c9e9",
    ),
    "esptool-5.7.0.tar.gz": (
        "https://codeload.github.com/espressif/esptool/tar.gz/refs/tags/v5.7.0",
        "b7899f454d844a22d40488a6f91d6c862d471db2841502c818fb0ed59f6a217e",
    ),
    "esptool-legacy-flasher-stub-1.11.1.tar.gz": (
        "https://codeload.github.com/espressif/esptool-legacy-flasher-stub/tar.gz/refs/tags/v1.11.1",
        "f056a3f717178c6ec6f66a4560e32b23d180c67119dbb9d1da774845b49c2bfc",
    ),
    "esp-flasher-stub-2.0.0.tar.gz": (
        "https://codeload.github.com/espressif/esp-flasher-stub/tar.gz/refs/tags/v2.0.0",
        "a25044c6c7d6a78716c9867ec7233d90b8c2347568a3afd67b4de02c35ce0d75",
    ),
}

# The double-click entry exists only inside the generated release ZIP.
LAUNCHER = r"""@echo off
setlocal DisableDelayedExpansion
chcp 65001 >nul
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if not exist "%~dp0files\flash.ps1" (
  echo Please extract the entire ManaPool ZIP before running Flash-ManaPool.cmd.
  if "%~1"=="" pause
  exit /b 1
)
if /i "%~1"=="--check" goto check
if not "%~1"=="" exit /b 2
"%PS%" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0files\flash.ps1"
set "rc=%errorlevel%"
pause
exit /b %rc%
:check
"%PS%" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "%~dp0files\flash.ps1" -CheckOnly
exit /b %errorlevel%
"""

INSTRUCTIONS = """ManaPool  |  Windows x64  |  固件 {version}

仅用于首次初始化或整机恢复，会整片擦除账号、Wi-Fi 和配对密钥。
旧设备请先用上位机取回所有已移交的续期凭据，确认电脑已接管。
日常更新只需下载独立的 app.bin，在上位机「设备管理 → 设备维护」中升级。

1. 核对 ZIP 的 SHA-256 和主板型号（ESP32-S3，8 MiB PSRAM，16/32 MiB Flash，
   R21 已装 0 Ω 电阻）。右键 ZIP，选择「全部提取」，不要在压缩包里直接运行。
2. 只连接目标设备，使用 USB 数据线。保持 RIGHT 松开，按住 LEFT，
   短按复位键或重新上电，再松开 LEFT。
3. 双击 Flash-ManaPool.cmd。核对串口和容量，确认这是要擦除的设备，
   输入 Y 后回车。直接回车会取消。期间请勿拔线或关闭窗口。
4. 等待回读校验成功。如未自动进入 ManaPool 首页，松开 LEFT 后按复位键。

files 目录已包含合并固件 ManaPool-initialization.hex 和离线工具，请保留在原位。
无需安装 Python、ESP-IDF，也无需另外下载 HEX。
检查解压内容可在本目录执行 Flash-ManaPool.cmd --check，此模式不会访问串口。
找不到设备时请换用支持数据传输的线缆，关闭串口监视器，重新进入下载模式。
如检测到多个设备，拔掉其他 ESP 开发板后重试。

此包独立调用 Espressif esptool v5.7.0（GPL-2.0-or-later）。
工具原版许可、说明及对应源代码（含两版烧录 stub）见 third-party 目录。
"""


def sha(data):
    return hashlib.sha256(data).hexdigest()


def windows_text(text):
    return text.replace("\n", "\r\n").encode("utf-8-sig")


def read_input(name, offline):
    url, digest = INPUTS[name]
    path = ROOT / "workspace/downloads" / name
    if path.exists() or offline:
        data = path.read_bytes()
    else:
        print(f"Downloading {url}", flush=True)
        with urlopen(url, timeout=120) as response:
            data = response.read()
    if sha(data) != digest:
        raise ValueError(f"SHA-256 mismatch for {name}")
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    return data


def contents(image, version, offline):
    files = {"files/" + IMAGE: image}
    with ZipFile(BytesIO(read_input(TOOL_PACKAGE, offline))) as tool:
        prefix = "esptool-windows-amd64/"
        exe = tool.read(prefix + "esptool.exe")
        if sha(exe) != TOOL_SHA256:
            raise ValueError("Unexpected esptool.exe")
        files["files/esptool.exe"] = exe
        for name in ("LICENSE", "README.md"):
            files["third-party/esptool/" + name] = tool.read(prefix + name)
    for name in INPUTS:
        if name != TOOL_PACKAGE:
            files["third-party/" + name] = read_input(name, offline)
    files["third-party/sources.txt"] = "".join(
        f"{digest}  {name}\n{url}\n\n" for name, (url, digest) in INPUTS.items()
    ).encode("ascii")
    script = (ROOT / "tools/flash/flash-windows.ps1").read_text(encoding="utf-8-sig")
    script = script.replace("@HEX_SHA256@", sha(image)).replace(
        "@ESPTOOL_SHA256@", TOOL_SHA256).replace("@FIRMWARE_VERSION@", version)
    files["files/flash.ps1"] = windows_text(script)
    files["Flash-ManaPool.cmd"] = LAUNCHER.replace("\n", "\r\n").encode("ascii")
    files["README.txt"] = windows_text(INSTRUCTIONS.format(version=version))
    return files


def build_release(directory, public_key_file, output_dir, offline=False):
    plan, _ = load_verified_images(directory, public_key_file)
    version = plan["firmware_version"]
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        raise ValueError("Expected a numeric firmware version")
    output_dir.mkdir(parents=True, exist_ok=True)
    output = output_dir / NAME
    image = output_dir / IMAGE
    # Verify all five absolute ranges before pinning the exact same HEX in the ZIP.
    build_hex(directory, image)
    data = image.read_bytes()
    if not data.startswith(b":"):
        raise ValueError("Expected Intel HEX without a BOM")
    files = contents(data, version, offline)
    with NamedTemporaryFile(dir=output.parent, delete=False, suffix=".tmp") as temp:
        staging = Path(temp.name)
    try:
        with ZipFile(staging, "w") as archive:
            for name, data in sorted(files.items()):
                entry = ZipInfo(name)
                entry.create_system = 0
                entry.external_attr = 0x20
                archive.writestr(entry, data, compress_type=ZIP_DEFLATED)
        with ZipFile(staging) as archive:
            if set(archive.namelist()) != set(files) or archive.testzip() is not None:
                raise ValueError("Initialization ZIP validation failed")
        staging.replace(output)
    finally:
        staging.unlink(missing_ok=True)
    print(f"{output}  SHA-256 {sha(output.read_bytes())}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="Verified first-initialization directory")
    parser.add_argument("--output-dir", type=Path, default=ROOT / "workspace/release")
    parser.add_argument("--public-key", type=Path, default=ROOT / "firmware/keys/ota-release-p256.hex")
    parser.add_argument("--offline", action="store_true", help="Use only pinned files in workspace/downloads")
    args = parser.parse_args()
    build_release(args.directory, args.public_key, args.output_dir, args.offline)
