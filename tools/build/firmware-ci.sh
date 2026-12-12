#!/usr/bin/env bash
# Run from the repository root inside the pinned ESP-IDF image.
set -eo pipefail
source "${IDF_PATH:?Set IDF_PATH}/export.sh"
set -u

mkdir -p workspace/{tmp,build/source,release}
export TMPDIR="$PWD/workspace/tmp"
export TMP="$TMPDIR" TEMP="$TMPDIR"
export IDF_TARGET=esp32s3 IDF_PY_BUILD_JOBS=2 CMAKE_BUILD_PARALLEL_LEVEL=2
export PYTHONDONTWRITEBYTECODE=1
build="$PWD/workspace/build/idf"
key_file="$TMPDIR/manapool-public.hex"

case "${1:-}" in
  build)
    [[ "${OTA_PUBLIC:-}" =~ ^04[[:xdigit:]]{128}$ ]] || { echo "Expected an uncompressed P-256 public key" >&2; exit 1; }
    printf '%s\n' "$OTA_PUBLIC" > "$key_file"
    cp -R firmware shared workspace/build/source/
    mkdir -p workspace/build/source/desktop/providers
    cp desktop/providers/{copilot,kiro,grok,codebuddy,zcode,trae}.lua workspace/build/source/desktop/providers/
    idf.py -C workspace/build/source/firmware -B "$build" \
      -D "SDKCONFIG=$build/sdkconfig" -D "MANAPOOL_OTA_PUBLIC_KEY_FILE=$key_file" build size
    ;;
  package)
    test -f "${2:?Specify the private key file}"
    version="$(python -c "import json;print(json.load(open('workspace/build/idf/project_description.json'))['project_version'])")"
    python firmware/tools/package_baseline.py --build "$build" --version "$version" \
      --public-key "$key_file" --signing-key "$2" --output workspace/build/package
    cp workspace/build/package/ota/app.bin workspace/release/app.bin
    python - <<'PY'
import json
import os
from pathlib import Path

package = Path('workspace/build/package/first-initialization')
plan = json.loads((package / 'initialization.json').read_text())
components = Path('workspace/build/source/firmware/managed_components')
notices = {
    'Lua.txt': Path('shared/vendor/LUA-SOURCE-LICENSE'),
    'Source-Han-Sans-OFL.txt': Path('firmware/components/ui/fonts/OFL.txt'),
    'LVGL.txt': components / 'lvgl__lvgl/LICENCE.txt',
    'cJSON.txt': components / 'espressif__cjson/cJSON/LICENSE',
    'Espressif-cJSON.txt': components / 'espressif__cjson/LICENSE',
    'TinyUSB.txt': components / 'espressif__tinyusb/LICENSE',
    'ESP-TinyUSB.txt': components / 'espressif__esp_tinyusb/LICENSE',
    'ESP-IDF.txt': Path(os.environ['IDF_PATH']) / 'LICENSE',
}
notes = [
    f"Windows x64 Desktop {json.loads(Path('desktop/package.json').read_text())['version']} · "
    f"ESP32-S3 firmware {plan['firmware_version']} · commit {os.environ['GITHUB_SHA']}",
]
changelog = Path('docs/releases') / f"v{plan['firmware_version']}.md"
if changelog.is_file():
    notes.append(changelog.read_text(encoding='utf-8').strip())
notes.extend([
    "Windows x64 首次烧录请下载 `ManaPool-initialization-windows-x64.zip`，完整解压后进入 USB BOOT，双击 `Flash-ManaPool.cmd`。核对设备后输入 Y 确认。**整片擦除会清空设备，旧设备请先取回续期凭据。**",
    "一键包已含离线工具和合并固件，无需另装 Python 或下载 HEX。手动烧录可单独下载相同的 `ManaPool-initialization.hex`。",
    "装配 0 Ω 的 R21 后，GPIO41 可在开机时复位深度休眠的 CST836U。升级前请核对 R21。",
    "常规升级使用 app.bin，由上位机与设备校验签名。",
    "<details><summary>Native dependency notices</summary>",
])
for name, path in notices.items():
    notes.append(f"### {name}\n\n```text\n{path.read_text(encoding='utf-8')}\n```")
notes.append("</details>")
Path('workspace/release/release-notes.md').write_text('\n\n'.join(notes) + '\n')

PY
    ;;
  flash)
    # This step runs after the signing key has been removed.
    python tools/release/windows_flash.py workspace/build/package/first-initialization \
      --public-key "$key_file" --output-dir workspace/release
    ;;
  *) echo "Usage: bash tools/build/firmware-ci.sh build | package PRIVATE_KEY_FILE | flash" >&2; exit 2 ;;
esac
