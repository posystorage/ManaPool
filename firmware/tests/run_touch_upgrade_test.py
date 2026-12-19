"""Run the actual settings upgrade transaction with synthetic hardware and hash responses."""
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
from run_ota_host_tests import compiler_environment, host_output, source

ROOT = Path(__file__).resolve().parents[1]


def main():
    out = host_output("touch-upgrade")
    components = ROOT / "components"
    ui = components / "ui"
    bus = components / "i2c_bus"
    driver = source(components / "touch_cst836u/touch_cst836u.c")
    start = driver.index("touch_firmware_kind_t touch_identify_firmware(")
    identify = driver[start:driver.index("\n}", start) + 2]
    template = (ROOT / "tests/touch_upgrade_host.c.in").read_text(encoding="utf8")
    suite = template.replace("/* INSERT_IDENTITY */", identify)
    suite = suite.replace("/* INSERT_UPGRADE */", source(ui / "touch_upgrade.c"))
    generated = out / "touch_upgrade_host.c"
    generated.write_text(suite, encoding="utf8", newline="\n")
    compiler, env = compiler_environment()
    for pm in (0, 1):
        executable = out / f"touch_upgrade_pm{pm}.exe"
        subprocess.run([str(compiler), "/nologo", "/std:c11", "/utf-8", "/W4", "/WX", "/UNDEBUG",
                        f"/DCONFIG_PM_ENABLE={pm}", f"/I{ui}", f"/I{bus / 'include'}",
                        f"/I{components / 'touch_cst836u/include'}", f"/I{components / 'display_st7305/include'}",
                        f"/I{ROOT / 'tests/management_host/stubs'}", str(generated),
                        str(bus / "cst_program.c"), f"/Fe:{executable}"],
                       cwd=out, env=env, check=True)
        subprocess.run([str(executable)], cwd=out, env=env, check=True, timeout=15)


if __name__ == "__main__":
    main()
