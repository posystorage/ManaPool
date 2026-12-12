"""Exercise the LVGL loop, status icon eligibility and CPU standby policy."""
import os
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
workspace = root.parent / "workspace"
out = workspace / "test-results" / "lvgl-idle"
out.mkdir(parents=True, exist_ok=True)
temp = workspace / "tmp"
temp.mkdir(parents=True, exist_ok=True)
env = dict(os.environ, TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp), PYTHONDONTWRITEBYTECODE="1")
source = (root / "components/lvgl_port/lvgl_port.c").read_text(encoding="utf-8")
start = source.index("static void lvgl_wake(")
end = source.index("\n}\n", source.index("static void lvgl_task(", start)) + 3
host = (root / "tests/lvgl_idle_host.c.in").read_text(encoding="utf-8")
power = (root / "components/power_control/power_control.c").read_text(encoding="utf-8")
policy_start = power.index("bool power_control_update_idle(")
policy_end = power.index("\n}\n", policy_start) + 3
host = host.replace("/* INSERT_POLICY */", power[policy_start:policy_end])
ui = (root / "components/ui/ui.c").read_text(encoding="utf-8")
idle_start = ui.index("bool ui_lcd_idle_requested(")
idle_end = ui.index("\n}\n", idle_start) + 3
host = host.replace("/* INSERT_LCD_POLICY */", ui[idle_start:idle_end])
(out / "lvgl_idle.c").write_text(host.replace("/* INSERT_TASK */", source[start:end]), encoding="utf-8")
vswhere = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
vs = subprocess.check_output([str(vswhere), "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"], text=True, env=env).strip()
raw = subprocess.check_output(f'cmd.exe /u /d /c call "{vs}/Common7/Tools/VsDevCmd.bat" -no_logo -arch=x64 >nul && set', env=env)
for line in raw.decode("utf-16le").splitlines():
    if "=" in line and not line.startswith("="):
        key, value = line.split("=", 1)
        env[key.upper()] = value
compiler = Path(env["VCTOOLSINSTALLDIR"]) / "bin/Hostx64/x64/cl.exe"
subprocess.run([str(compiler), "/nologo", "/std:c11", "/experimental:c11atomics", "/W4", "/WX", str(out / "lvgl_idle.c"), "/Fe:" + str(out / "lvgl_idle.exe"), "/Fo:" + str(out / "lvgl_idle.obj")], cwd=out, env=env, check=True)
subprocess.run([str(out / "lvgl_idle.exe")], cwd=out, env=env, check=True)
