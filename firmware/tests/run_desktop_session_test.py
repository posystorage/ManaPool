"""Compile the actual desktop leases with a deterministic one-shot timer."""
from pathlib import Path
import subprocess

from run_ota_host_tests import compiler_environment, source

root = Path(__file__).resolve().parents[1]
out = root.parent / "workspace" / "test-results" / "desktop-session"
out.mkdir(parents=True, exist_ok=True)
module = root / "components/management"
implementation = source(module / "include/desktop_session.h") + "\n" + source(module / "desktop_session.c")
template = (root / "tests/desktop_session_host.c.in").read_text(encoding="utf-8")
generated = out / "desktop_session.c"
exe = out / "desktop_session.exe"
generated.write_text(template.replace("/* INSERT_DESKTOP_SESSION */", implementation), encoding="utf-8")
cl, env = compiler_environment()
subprocess.run([str(cl), "/nologo", "/W3", "/std:c11", "/UNDEBUG", str(generated), f"/Fe:{exe}"], cwd=out, env=env, check=True)
subprocess.run([str(exe)], cwd=out, env=env, check=True)
