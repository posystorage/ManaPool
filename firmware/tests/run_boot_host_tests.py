"""Run the actual application startup and its OTA health gate with fake peripherals."""
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
from run_ota_host_tests import compiler_environment, host_output, source

ROOT = Path(__file__).resolve().parents[1]


def main():
    out = host_output("boot-host")
    template = (ROOT / "tests/boot_host.c.in").read_text(encoding="utf-8")
    generated = out / "boot_host.c"
    generated.write_text(template.replace("@APP_MAIN@", source(ROOT / "main/app_main.c")), encoding="utf-8")
    cl, env = compiler_environment()
    executable = out / "boot_host.exe"
    subprocess.run([str(cl), "/nologo", "/W3", "/utf-8", "/std:c11", "/UNDEBUG",
                    str(generated), f"/Fe:{executable}"], cwd=out, env=env, check=True)
    subprocess.run([str(executable)], cwd=out, env=env, check=True)


if __name__ == "__main__":
    main()
