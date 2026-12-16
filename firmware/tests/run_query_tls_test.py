"""Exercise the production TLS scope and RAM cache without a network or credentials."""
from pathlib import Path
import subprocess

from run_ota_host_tests import compiler_environment, host_output

root = Path(__file__).resolve().parents[1]
component = root / "components/management"
out = host_output("query-tls")
source = (component / "query_tls.c").read_text(encoding="utf-8")
source = "\n".join(line for line in source.splitlines() if not line.startswith('#include "esp_')
                   and line != '#include "mbedtls/ssl.h"')
fixture = (root / "tests/query_tls_host.c.in").read_text(encoding="utf-8")
generated = out / "query_tls_host.c"
generated.write_text(fixture.replace("/* PRODUCTION */", source), encoding="utf-8")
cl, env = compiler_environment()
exe = out / "query_tls_host.exe"
subprocess.run([str(cl), "/nologo", "/std:c11", "/W3", "/UNDEBUG", f"/I{component}",
                str(generated), f"/Fe:{exe}"], cwd=out, env=env, check=True)
subprocess.run([str(exe)], cwd=out, env=env, check=True)
