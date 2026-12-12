"""Exercise the firmware's battery sample consumer and display estimate off-device."""
import os
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
workspace = root.parent / "workspace"
out = workspace / "test-results" / "battery-estimate"
out.mkdir(parents=True, exist_ok=True)
temp = workspace / "tmp"
temp.mkdir(parents=True, exist_ok=True)
env = dict(os.environ, TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp), PYTHONDONTWRITEBYTECODE="1")
ui = root / "components/ui"


def extract(filename, signature):
    source = (ui / filename).read_text(encoding="utf-8")
    start = source.index(signature)
    return source[start:source.index("\n}\n", start) + 3]


host = (root / "tests/battery_estimate_host.c.in").read_text(encoding="utf-8")
host = host.replace("/* INSERT_REFRESH */", extract("ui.c", "static bool refresh_battery("))
host = host.replace("/* INSERT_DISPLAY */", extract("aqm_ui.c", "static int estimate_battery("))
source = out / "battery_estimate.c"
source.write_text(host, encoding="utf-8")
exe = out / "battery_estimate.exe"
vswhere = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
vs = subprocess.check_output([str(vswhere), "-latest", "-products", "*", "-requires",
                              "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
                             text=True, env=env).strip()
raw = subprocess.check_output(f'cmd.exe /u /d /c call "{vs}/Common7/Tools/VsDevCmd.bat" -no_logo -arch=x64 >nul && set', env=env)
for line in raw.decode("utf-16le").splitlines():
    if "=" in line and not line.startswith("="):
        key, value = line.split("=", 1)
        env[key.upper()] = value
compiler = Path(env["VCTOOLSINSTALLDIR"]) / "bin/Hostx64/x64/cl.exe"
subprocess.run([str(compiler), "/nologo", "/std:c11", "/W4", "/WX", "/I" + str(ui),
                str(source), "/Fe:" + str(exe), "/Fo:" + str(out / "battery_estimate.obj")],
               cwd=out, env=env, check=True)
subprocess.run([str(exe)], cwd=out, env=env, check=True)
