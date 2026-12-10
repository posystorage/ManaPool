"""Test the actual display worker with deterministic host-side fault injection."""
import os
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
workspace = root.parent / "workspace"
out = workspace / "test-results" / "lvgl-frame"
out.mkdir(parents=True, exist_ok=True)
temp = workspace / "tmp"
temp.mkdir(parents=True, exist_ok=True)
env = dict(os.environ, TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp), PYTHONDONTWRITEBYTECODE="1")
source = (root / "components/lvgl_port/lvgl_port.c").read_text(encoding="utf-8")
start = source.index("static bool wait_for_pending_frame(")
end = source.index("\n}\n", start) + 3
host = (root / "tests/lvgl_frame_host.c.in").read_text(encoding="utf-8")
(out / "lvgl_frame.c").write_text(host.replace("/* INSERT_FRAME */", source[start:end]), encoding="utf-8")
vswhere = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
vs = subprocess.check_output([str(vswhere), "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"], text=True, env=env).strip()
raw = subprocess.check_output(f'cmd.exe /u /d /c call "{vs}/Common7/Tools/VsDevCmd.bat" -no_logo -arch=x64 >nul && set', env=env)
for line in raw.decode("utf-16le").splitlines():
    if "=" in line and not line.startswith("="):
        key, value = line.split("=", 1)
        env[key.upper()] = value
compiler = Path(env["VCTOOLSINSTALLDIR"]) / "bin/Hostx64/x64/cl.exe"
subprocess.run([str(compiler), "/nologo", "/std:c11", "/experimental:c11atomics", "/W4", "/WX", str(out / "lvgl_frame.c"), "/Fe:" + str(out / "lvgl_frame.exe"), "/Fo:" + str(out / "lvgl_frame.obj")], cwd=out, env=env, check=True)
subprocess.run([str(out / "lvgl_frame.exe")], cwd=out, env=env, check=True)
