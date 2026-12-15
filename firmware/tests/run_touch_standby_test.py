"""Exercise the CST836U worker, standby, shutdown and recovery on simulated I2C."""
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
from run_ota_host_tests import compiler_environment, host_output, source


ROOT = Path(__file__).resolve().parents[1]


def main():
    out = host_output("touch-standby")
    component = ROOT / "components/touch_cst836u"
    driver = source(component / "touch_cst836u.c")
    # Skip only hardware binding and task creation. The adapters start the real
    # task on a fiber and route simulated IRQs through its actual ISR.
    functions = driver.index("touch_snapshot_t touch_snapshot(")
    start = driver.index("esp_err_t touch_init(")
    end = driver.index("\n}", start) + 2
    template = (ROOT / "tests/touch_standby_host.c.in").read_text(encoding="utf-8")
    headers = [source(component / "include" / name)
               for name in ("touch_cst836u.h", "cst836u_protocol.h")]
    suite = template.replace("/* INSERT_TOUCH_STATE */", "\n".join([*headers, driver[:functions]]))
    suite = suite.replace("/* INSERT_TOUCH_FUNCTIONS */", driver[functions:start] + driver[end:])
    policy = source(ROOT / "components/ui/touch_sleep.c")
    sleep_tests = (ROOT / "tests/touch_sleep_host.c.in").read_text(encoding="utf-8")
    suite = suite.replace("/* INSERT_SLEEP_TESTS */", sleep_tests.replace("/* INSERT_POLICY */", policy))
    generated = out / "touch_standby_host.c"
    generated.write_text(suite, encoding="utf-8", newline="\n")

    compiler, env = compiler_environment()
    executable = out / "touch_standby_host.exe"
    subprocess.run([str(compiler), "/nologo", "/std:c11", "/utf-8", "/W4", "/WX", "/UNDEBUG",
                    str(generated), f"/Fo:{out / 'touch_standby_host.obj'}", f"/Fe:{executable}"],
                   cwd=out, env=env, check=True)
    subprocess.run([str(executable)], cwd=out, env=env, check=True, timeout=15)


if __name__ == "__main__":
    main()
