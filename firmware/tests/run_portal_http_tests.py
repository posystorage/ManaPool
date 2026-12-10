"""Exercise the actual HTTP setup entry points with deterministic request adapters."""
from pathlib import Path
import subprocess

from run_ota_host_tests import compiler_environment


ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT.parent / "workspace" / "test-results" / "portal-http"


def extract_function(source, signature):
    start = source.index(signature)
    end = source.index("\n}", start) + 2
    return source[start:end]


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    source = (ROOT / "components/network/network_portal.c").read_text(encoding="utf-8")
    signatures = [
        "static bool portal_active(",
        "static esp_err_t json(",
        "static esp_err_t redirect",
        "static esp_err_t index_handler(",
        "static esp_err_t not_found(",
    ]
    functions = "\n\n".join(extract_function(source, name) for name in signatures)
    template = (ROOT / "tests/portal_http_host.c.in").read_text(encoding="utf-8")
    generated = OUT / "portal_http_host.c"
    startup = "\n\n".join(extract_function(source, name) for name in [
        "esp_err_t network_portal_start(",
        "void network_portal_stop(",
    ])
    text = template.replace("/* INSERT_ACTUAL_FUNCTIONS */", functions)
    text = text.replace("/* INSERT_START_AND_STOP */", startup)
    generated.write_text(text, encoding="utf-8")
    compiler, env = compiler_environment()
    executable = OUT / "portal_http_host.exe"
    subprocess.run([
        str(compiler), "/nologo", "/W3", "/utf-8", "/std:c11", "/UNDEBUG",
        "/D_CRT_SECURE_NO_WARNINGS", str(generated),
        f"/Fo{OUT / 'portal_http_host.obj'}", f"/Fe{executable}",
    ], cwd=OUT, env=env, check=True)
    subprocess.run([str(executable)], cwd=OUT, env=env, check=True)


if __name__ == "__main__":
    main()
