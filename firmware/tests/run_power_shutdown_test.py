"""Exercise GPIO4 deadlines, touch events and shutdown barriers on the host."""
import os
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
workspace = root.parent / "workspace"
out = workspace / "test-results" / "power-shutdown"
out.mkdir(parents=True, exist_ok=True)
temp = workspace / "tmp"
temp.mkdir(parents=True, exist_ok=True)
env = dict(os.environ, TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp), PYTHONDONTWRITEBYTECODE="1")
source = (root / "components/power_control/power_control.c").read_text(encoding="utf-8")
start = source.index("static esp_err_t wait_for_release(")
shutdown = source.index("static esp_err_t shutdown_peripherals(", start)
end = source.index("\n}\n", shutdown) + 3
policy = source.index("bool power_control_update_idle(", start)
keys = (root / "components/input/input.c").read_text(encoding="utf-8")
key_start = keys.index("static input_event_cb_t s_callback;")
header = (root / "components/input/include/input.h").read_text(encoding="utf-8")
input_types = "\n".join(line for line in header.splitlines() if not line.startswith("#"))
touch = (root / "components/touch_cst836u/touch_cst836u.c").read_text(encoding="utf-8")
touch_queue = touch.index("touch_snapshot_t touch_read_input(")
touch_end = touch.index("static bool pause_requested(", touch_queue)
touch_header = (root / "components/touch_cst836u/include/touch_cst836u.h").read_text(encoding="utf-8")
touch_type = touch_header.index("typedef struct")
touch_type_end = touch_header.index("esp_err_t touch_init(", touch_type)
host = (root / "tests/power_shutdown_host.c.in").read_text(encoding="utf-8")
host = host.replace("/* INSERT_SHUTDOWN */", source[start:policy] + source[shutdown:end])
host = host.replace("/* INSERT_INPUT_TYPES */", input_types)
host = host.replace("/* INSERT_INPUT_DRIVER */", keys[key_start:])
host = host.replace("/* INSERT_TOUCH_TYPE */", touch_header[touch_type:touch_type_end])
host = host.replace("/* INSERT_TOUCH_QUEUE */", touch[touch_queue:touch_end])
(out / "power_shutdown.c").write_text(host, encoding="utf-8")
vswhere = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
vs = subprocess.check_output([str(vswhere), "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"], text=True, env=env).strip()
raw = subprocess.check_output(f'cmd.exe /u /d /c call "{vs}/Common7/Tools/VsDevCmd.bat" -no_logo -arch=x64 >nul && set', env=env)
for line in raw.decode("utf-16le").splitlines():
    if "=" in line and not line.startswith("="):
        key, value = line.split("=", 1)
        env[key.upper()] = value
compiler = Path(env["VCTOOLSINSTALLDIR"]) / "bin/Hostx64/x64/cl.exe"
subprocess.run([str(compiler), "/nologo", "/std:c11", "/experimental:c11atomics", "/W4", "/WX", str(out / "power_shutdown.c"), "/Fe:" + str(out / "power_shutdown.exe"), "/Fo:" + str(out / "power_shutdown.obj")], cwd=out, env=env, check=True)
subprocess.run([str(out / "power_shutdown.exe")], cwd=out, env=env, check=True)
