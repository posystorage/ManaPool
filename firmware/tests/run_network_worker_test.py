"""Run the production network worker with a simulated Wi-Fi driver and RTOS."""
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
from run_ota_host_tests import compiler_environment, host_output


def run_network_worker():
    root = Path(__file__).resolve().parents[1]
    out = host_output("network-worker")
    header = (root / "components/network/include/network.h").read_text(encoding="utf-8")
    api = header.index("esp_err_t network_init")
    implementation = (root / "components/network/network.c").read_text(encoding="utf-8")
    implementation = "\n".join(line for line in implementation.splitlines() if not line.startswith("#include"))
    fixture = (root / "tests/network_worker.c.in").read_text(encoding="utf-8")
    unit = fixture.replace("/* INSERT_NETWORK_TYPES */", header[header.index("typedef enum"):api])
    unit = unit.replace("/* INSERT_NETWORK_API */", header[api:]).replace("/* INSERT_NETWORK_SOURCE */", implementation)
    generated = out / "network_worker.c"
    generated.write_text(unit, encoding="utf-8")
    exe = out / "network_worker.exe"
    cl, env = compiler_environment()
    include = root / "components/network/include"
    subprocess.run([str(cl), "/nologo", "/std:c11", "/utf-8", "/W3", "/UNDEBUG",
                    f"/I{include}", str(generated), f"/Fe:{exe}"], cwd=out, env=env, check=True)
    for scenario in range(13):
        subprocess.run([str(exe), str(scenario)], cwd=out, env=env, check=True)


if __name__ == "__main__":
    run_network_worker()
