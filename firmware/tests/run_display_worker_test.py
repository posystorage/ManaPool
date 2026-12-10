"""Test the actual display worker with deterministic host-side fault injection."""
import os
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
workspace = root.parent / "workspace"
out = workspace / "test-results" / "display-worker"
out.mkdir(parents=True, exist_ok=True)
temp = workspace / "tmp"
temp.mkdir(parents=True, exist_ok=True)
env = dict(os.environ, TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp), PYTHONDONTWRITEBYTECODE="1")
source = (root / "components/display_st7305/display_st7305.c").read_text(encoding="utf-8")
start = source.index("static void refresh_task(")
end = source.index("\n}\n", start) + 3
host = (root / "tests/display_worker_host.c.in").read_text(encoding="utf-8")
(out / "display_worker.c").write_text(host.replace("/* INSERT_WORKER */", source[start:end]), encoding="utf-8")
vswhere = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
vs = subprocess.check_output([str(vswhere), "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"], text=True, env=env).strip()
raw = subprocess.check_output(f'cmd.exe /u /d /c call "{vs}/Common7/Tools/VsDevCmd.bat" -no_logo -arch=x64 >nul && set', env=env)
for line in raw.decode("utf-16le").splitlines():
    if "=" in line and not line.startswith("="):
        key, value = line.split("=", 1)
        env[key.upper()] = value
compiler = Path(env["VCTOOLSINSTALLDIR"]) / "bin/Hostx64/x64/cl.exe"
subprocess.run([str(compiler), "/nologo", "/std:c11", "/W4", "/WX", str(out / "display_worker.c"), "/Fe:" + str(out / "display_worker.exe"), "/Fo:" + str(out / "display_worker.obj")], cwd=out, env=env, check=True)
subprocess.run([str(out / "display_worker.exe")], cwd=out, env=env, check=True)
