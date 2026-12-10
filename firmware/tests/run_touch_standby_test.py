"""Exercise the CST836U standby and recovery paths with host I2C and RTOS adapters."""
from pathlib import Path
import re
import subprocess
import sys

sys.dont_write_bytecode = True
from run_ota_host_tests import compiler_environment, host_output


ROOT = Path(__file__).resolve().parents[1]


def function(source, signature):
    start = source.index(signature)
    end = source.index("\n}", start) + 2
    return source[start:end]


def main():
    out = host_output("touch-standby")
    driver = (ROOT / "components/touch_cst836u/touch_cst836u.c").read_text(encoding="utf-8")
    template = (ROOT / "tests/touch_standby_host.c.in").read_text(encoding="utf-8")
    declarations = []
    for pattern in (r"^#define CST836U_GESTURE_COOKIE\b.*$", r"^.*\bs_gesture_cookie;$"):
        declaration = re.search(pattern, driver, re.MULTILINE)
        if declaration is None:
            raise ValueError(f"Missing CST836U driver declaration matching {pattern}")
        declarations.append(declaration.group())
    functions = [function(driver, signature) for signature in (
        "static esp_err_t set_gesture_standby(", "static esp_err_t exit_gesture_standby(",
        "static esp_err_t panel_init(", "static esp_err_t resume_touch_input(",
        "esp_err_t touch_pause(", "esp_err_t touch_resume(",
    )]
    suite = template.replace("/* INSERT_GESTURE_STATE */", "\n".join(declarations))
    suite = suite.replace("/* INSERT_TOUCH_FUNCTIONS */", "\n\n".join(functions))
    source = out / "touch_standby_host.c"
    source.write_text(suite, encoding="utf-8", newline="\n")

    compiler, env = compiler_environment()
    executable = out / "touch_standby_host.exe"
    subprocess.run([str(compiler), "/nologo", "/std:c11", "/utf-8", "/W4", "/WX", "/UNDEBUG",
                    str(source), f"/Fo:{out / 'touch_standby_host.obj'}", f"/Fe:{executable}"],
                   cwd=out, env=env, check=True)
    subprocess.run([str(executable)], cwd=out, env=env, check=True)


if __name__ == "__main__":
    main()
