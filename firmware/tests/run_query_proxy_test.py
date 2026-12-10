"""Test the production device proxy protocol with deterministic socket and TLS adapters."""
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
from run_ota_host_tests import compiler_environment, host_output, source


def run_query_proxy():
    root = Path(__file__).resolve().parents[1]
    component = root / "components/management"
    implementation = (component / "query_proxy_transport.c").read_text(encoding="utf-8")

    def between(begin, end):
        start = implementation.index(begin)
        return implementation[start:implementation.index(end, start)].rstrip()

    declarations = "\n".join((
        source(component / "include/device_proxy.h"),
        source(component / "query_proxy_transport.h"),
        between("#define PROXY_BUFFER_CAPACITY", "typedef struct\n"),
    ))
    callbacks = "\n\n".join((
        between("static void record_error(", "static int poll_socket("),
        between("static bool begin_http(", "static proxy_result_t begin_tls("),
        between("static int proxy_io(", "static int proxy_poll_read("),
    ))
    fixture = (root / "tests/query_proxy_host.c.in").read_text(encoding="utf-8")
    out = host_output("query-proxy")
    generated = out / "query_proxy_host.c"
    generated.write_text(fixture.replace("/* INSERT_DECLARATIONS */", declarations)
                         .replace("/* INSERT_PROTOCOL_AND_IO */", callbacks), encoding="utf-8")
    cl, env = compiler_environment()
    executable = out / "query_proxy_host.exe"
    subprocess.run([str(cl), "/nologo", "/W3", "/std:c11", "/UNDEBUG", "/D_CRT_SECURE_NO_WARNINGS",
                    str(generated), "crypt32.lib", f"/Fe:{executable}"], cwd=out, env=env, check=True)
    subprocess.run([str(executable)], cwd=out, env=env, check=True)


if __name__ == "__main__":
    run_query_proxy()
