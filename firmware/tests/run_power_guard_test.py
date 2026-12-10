"""Test the actual display worker with deterministic host-side fault injection."""
import os
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
workspace = root.parent / "workspace"
out = workspace / "test-results" / "power-guard"
out.mkdir(parents=True, exist_ok=True)
temp = workspace / "tmp"
temp.mkdir(parents=True, exist_ok=True)
env = dict(os.environ, TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp), PYTHONDONTWRITEBYTECODE="1")
source = (root / "components/power_control/power_control.c").read_text(encoding="utf-8")
def extract(signature):
    start = source.index(signature)
    return source[start:source.index("\n}\n", start) + 3]
host = (root / "tests/power_guard_host.c.in").read_text(encoding="utf-8")
host = host.replace("/* INSERT_TASK */", extract("static void task("))
host = host.replace("/* INSERT_REQUEST */", extract("esp_err_t power_control_request_shutdown("))
(out / "power_guard.c").write_text(host, encoding="utf-8")
vswhere = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
vs = subprocess.check_output([str(vswhere), "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"], text=True, env=env).strip()
raw = subprocess.check_output(f'cmd.exe /u /d /c call "{vs}/Common7/Tools/VsDevCmd.bat" -no_logo -arch=x64 >nul && set', env=env)
for line in raw.decode("utf-16le").splitlines():
    if "=" in line and not line.startswith("="):
        key, value = line.split("=", 1)
        env[key.upper()] = value
compiler = Path(env["VCTOOLSINSTALLDIR"]) / "bin/Hostx64/x64/cl.exe"
subprocess.run([str(compiler), "/nologo", "/std:c11", "/W4", "/WX", str(out / "power_guard.c"), "/Fe:" + str(out / "power_guard.exe"), "/Fo:" + str(out / "power_guard.obj")], cwd=out, env=env, check=True)
subprocess.run([str(out / "power_guard.exe")], cwd=out, env=env, check=True)
