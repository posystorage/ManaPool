"""Run the production CST836U wire and page code against a simulated bus."""
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
from run_ota_host_tests import compiler_environment, host_output

ROOT = Path(__file__).resolve().parents[1]


def main():
    out = host_output("cst-bus")
    component = ROOT / "components/i2c_bus"
    bus = (component / "i2c_bus.c").read_text(encoding="utf8")
    template = (ROOT / "tests/cst_bus_host.c.in").read_text(encoding="utf8")
    structs = bus[bus.index("#define MAX_BYTES"):bus.index("static struct bus_device s_devices")]
    wire = bus[bus.index("esp_err_t i2c_bus_transfer("):bus.index("esp_err_t i2c_bus_pause(")]
    suite = template.replace("/* INSERT_BUS_TYPES */", structs)
    suite = suite.replace("/* INSERT_BUS_FUNCTIONS */", wire)
    generated = out / "cst_bus_host.c"
    generated.write_text(suite, encoding="utf8", newline="\n")
    compiler, env = compiler_environment()
    executable = out / "cst_bus_host.exe"
    subprocess.run([str(compiler), "/nologo", "/std:c11", "/utf-8", "/W4", "/WX", "/UNDEBUG",
                    f"/I{component}", f"/I{component / 'include'}",
                    f"/I{ROOT / 'tests/management_host/stubs'}", str(generated),
                    str(component / "cst_program.c"), f"/Fe:{executable}"],
                   cwd=out, env=env, check=True)
    subprocess.run([str(executable)], cwd=out, env=env, check=True, timeout=15)


if __name__ == "__main__":
    main()
