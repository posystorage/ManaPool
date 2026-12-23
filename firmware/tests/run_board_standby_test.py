"""Test board standby timing, ADC arbitration, and CPU policy on the host."""
import os
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
workspace = root.parent / "workspace"
out = workspace / "test-results" / "board-standby"
out.mkdir(parents=True, exist_ok=True)
temp = workspace / "tmp"
temp.mkdir(parents=True, exist_ok=True)
env = dict(os.environ, TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp), PYTHONDONTWRITEBYTECODE="1")
source = (root / "components/board/board.c").read_text(encoding="utf-8")
def extract(signature):
    start = source.index(signature)
    return source[start:source.index("\n}\n", start) + 3]
start = source.index("enum\n{\n    VBUS_FRESH_US")
timing = source[start:source.index("\n};", start) + 3]
functions = "\n".join(extract(name) for name in (
    "static bool online_standby_locked(", "static void wake_voltage_task(",
    "static uint32_t voltage_interval_ms_locked(",
    "static esp_err_t update_battery_rail_locked(",
    "static bool battery_conversion_due_locked(", "static esp_err_t read_battery_raw(", "static void track_battery_locked(", "static void read_battery(",
    "static battery_run_t completed_run_locked(", "static void track_supply_locked(", "static void voltage_task(", "board_voltage_t board_battery_voltage(",
    "static bool tracking_battery_locked(", "static void copy_trace_locked(",
    "void board_read_battery_history(", "void board_power_history(",
    "void board_set_battery_callback(", "int64_t board_battery_request_sample(",
    "void board_battery_resume(", "void board_set_usb_probe_parked(",
    "void board_note_activity(", "void board_set_keys_held(", "uint32_t board_idle_ms(",
    "bool board_online_standby(", "bool board_wifi_boot_idle(", "esp_err_t board_amp_power(", "void board_amp_enable(",
    "static board_voltage_t vbus_sample_with_age(", "board_voltage_t board_vbus_voltage(",
    "bool board_vbus_present(", "bool board_vbus_read_state(",
    "bool board_vbus_read_present(", "bool board_vbus_absent("))
key = (root / "components/input/input.c").read_text(encoding="utf-8")
touch = (root / "components/ui/ui.c").read_text(encoding="utf-8")
touch = touch[touch.index("static void pointer_read("):touch.index("esp_err_t ui_init(")]
assert "board_note_activity();" in key and "board_set_keys_held(" in key
assert "if (!invalid && t.pressed)" in touch and "board_note_activity();" in touch
ui_source = (root / "components/ui/ui.c").read_text(encoding="utf-8")
history_start = ui_source.index("static void collect_power_history(")
history = ui_source[history_start:ui_source.index("\n}", history_start) + 2]
assert "s_data.online_standby = board_online_standby();" in ui_source
start = ui_source.index("  uint32_t now = lv_tick_get();", ui_source.index("void ui_tick(unsigned events)"))
end = ui_source.index("  if (s_power_pending", start)
period = ui_source[start:end]
idle_start = ui_source.index("bool ui_lcd_idle_requested(")
idle_policy = ui_source[idle_start:ui_source.index("\n}", idle_start) + 2]
cpu_source = (root / "components/board/board_cpu.c").read_text(encoding="utf-8")
cpu_policy = "\n".join(line for line in cpu_source.splitlines() if not line.startswith("#include"))
power_source = (root / "components/power_control/power_control.c").read_text(encoding="utf-8")
start = power_source.index("bool power_control_update_idle(")
end = power_source.index("\n}\n", start) + 3
host = (root / "tests/board_standby_host.c.in").read_text(encoding="utf-8")
host = host.replace("/* INSERT_TIMING */", timing).replace("/* INSERT_FUNCTIONS */", functions)
host = host.replace("/* INSERT_UI_PERIOD */", period).replace("/* INSERT_CPU_POLICY */", cpu_policy)
host = host.replace("/* INSERT_POWER_HISTORY */", history)
host = host.replace("/* INSERT_IDLE_SCAN */", idle_policy)
host = host.replace("/* INSERT_IDLE_POLICY */", power_source[start:end])
(out / "board_standby.c").write_text(host, encoding="utf-8")
vswhere = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
vs = subprocess.check_output([str(vswhere), "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"], text=True, env=env).strip()
raw = subprocess.check_output(f'cmd.exe /u /d /c call "{vs}/Common7/Tools/VsDevCmd.bat" -no_logo -arch=x64 >nul && set', env=env)
for line in raw.decode("utf-16le").splitlines():
    if "=" in line and not line.startswith("="):
        key, value = line.split("=", 1)
        env[key.upper()] = value
compiler = Path(env["VCTOOLSINSTALLDIR"]) / "bin/Hostx64/x64/cl.exe"
subprocess.run([str(compiler), "/nologo", "/std:c11", "/experimental:c11atomics", "/W4", "/WX",
                "/I" + str(root / "components/board/include"), str(out / "board_standby.c"),
                "/Fe:" + str(out / "board_standby.exe"), "/Fo:" + str(out / "board_standby.obj")],
               cwd=out, env=env, check=True)
subprocess.run([str(out / "board_standby.exe")], cwd=out, env=env, check=True)
