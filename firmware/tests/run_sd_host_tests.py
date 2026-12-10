"""Compile the SD implementation and device storage request handlers with host adapters."""
import os
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
workspace = root.parent / "workspace"
out = workspace / "test-results/sd-host"
temp = workspace / "tmp"
out.mkdir(parents=True, exist_ok=True)
temp.mkdir(parents=True, exist_ok=True)
temp_env = {key: str(temp) for key in ("TEMP", "TMP", "TMPDIR")}
os.environ.update(temp_env)


def strip_directives(path):
    return "\n".join(
        line for line in path.read_text(encoding="utf-8").splitlines()
        if not line.startswith(("#include", "#pragma once"))
    )


def extract_function(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}\n", start) + 3]


sd_dir = root / "components/sdcard"
storage_dir = root / "components/device_storage"
sd = strip_directives(sd_dir / "sdcard.c")
sd_header = strip_directives(sd_dir / "include/sdcard.h")
storage_header = strip_directives(storage_dir / "include/device_storage.h")
usb = (storage_dir / "device_storage.c").read_text(encoding="utf-8")
handlers = usb[usb.index("typedef enum\n{\n    SD_REQUEST_NONE"):usb.index("static void sd_worker(")]
handlers += extract_function(usb, "static void request_boot_sd_probe(")
handlers += extract_function(usb, "static esp_err_t cleanup_storage(")
handlers += usb[usb.index("static portMUX_TYPE s_repair_lock"):usb.index("typedef enum\n{\n    SD_REQUEST_NONE")]
for signature in (
    "static esp_err_t open_config_volume(",
    "static void init_storage(",
    "device_config_state_t device_storage_config_state(",
    "bool device_storage_config_select_boot_geometry(",
    "static esp_err_t request_config_volume(",
    "device_config_repair_t device_storage_config_repair_status(",
    "static void config_repair_worker(",
    "esp_err_t device_storage_config_repair_start(",
    "esp_err_t device_storage_stop(",
    "esp_err_t device_storage_config_begin(",
    "void device_storage_config_end(",
):
    handlers += extract_function(usb, signature)
source = (root / "tests/sd_host.c.in").read_text(encoding="utf-8")
source = source.replace("/* SD_HEADER */", sd_header).replace("/* SD_SOURCE */", sd)
source = source.replace("/* USB_HEADER */", storage_header).replace("/* USB_SERVICE */", handlers)
cfile = out / "sd_host.c"
cfile.write_text(source, encoding="utf-8")
vswhere = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
vs = Path(subprocess.check_output([str(vswhere), "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"], text=True).strip())
raw = subprocess.check_output(f'cmd.exe /u /d /c call "{vs / "Common7/Tools/VsDevCmd.bat"}" -no_logo -arch=x64 >nul && set')
env = dict(os.environ)
for line in raw.decode("utf-16le").splitlines():
    if "=" in line and not line.startswith("="):
        key, value = line.split("=", 1)
        env[key] = value
env.update(temp_env)
cl = Path(next(v for k, v in env.items() if k.lower() == "vctoolsinstalldir")) / "bin/Hostx64/x64/cl.exe"
exe = out / "sd_host.exe"
subprocess.run([str(cl), "/nologo", "/std:c11", "/W4", str(cfile), "/Fo" + str(out / "sd_host.obj"), "/Fe" + str(exe)], env=env, cwd=out, check=True)
subprocess.run([str(exe)], cwd=out, check=True)
