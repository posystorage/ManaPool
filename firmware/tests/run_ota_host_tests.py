"""Compile the real OTA service against deterministic flash/RTOS fault injection.

Uses Windows CNG for SHA-256 and P-256. No board, serial port or credentials are accessed.
"""
from pathlib import Path
import os
import subprocess

ROOT = Path(__file__).resolve().parents[1]
PROJECT_ROOT = next((path for path in ROOT.parents if (path / "AGENTS.md").is_file()), ROOT.parent)
WORKSPACE = PROJECT_ROOT / "workspace"


def host_output(suite):
    out = WORKSPACE / "test-results" / suite
    temp = WORKSPACE / "tmp"
    out.mkdir(parents=True, exist_ok=True)
    temp.mkdir(parents=True, exist_ok=True)
    os.environ.update(TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp), PYTHONDONTWRITEBYTECODE="1")
    return out


def managed_component_file(relative_path):
    candidates = (
        ROOT / "managed_components",
        WORKSPACE / "build/firmware-source/firmware/managed_components",
        WORKSPACE / "build/verify/firmware-source/firmware/managed_components",
    )
    for components in candidates:
        path = components / relative_path
        if path.is_file():
            return path
    raise FileNotFoundError(f"{relative_path} is missing. Run tools/build/firmware.ps1 -Verify first.")


def compiler_environment():
    vswhere = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
    vs = Path(subprocess.check_output([
        str(vswhere), "-latest", "-products", "*", "-requires",
        "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property",
        "installationPath"], text=True).strip())
    raw = subprocess.check_output(
        f'cmd.exe /u /d /c call "{vs / "Common7/Tools/VsDevCmd.bat"}" -no_logo -arch=x64 >nul && set')
    env = dict(os.environ)
    for line in raw.decode("utf-16le").splitlines():
        if "=" in line and not line.startswith("="):
            key, value = line.split("=", 1)
            env[key] = value
    cl = Path(next(value for key, value in env.items()
                   if key.lower() == "vctoolsinstalldir")) / "bin/Hostx64/x64/cl.exe"
    return cl, env


def source(path):
    return "\n".join(line for line in path.read_text(encoding="utf-8").splitlines()
                     if not line.startswith(("#include", "#pragma once")))


def main():
    out = host_output("ota-host")
    text = (ROOT / "tests/ota_host.c.in").read_text(encoding="utf-8")
    text = text.replace("@HEADER@", source(ROOT / "components/ota_service/include/ota_service.h"))
    text = text.replace("@SERVICE@", source(ROOT / "components/ota_service/ota_service.c"))
    generated = out / "ota_host.c"
    generated.write_text(text, encoding="utf-8")
    cl, env = compiler_environment()
    cjson = managed_component_file("espressif__cjson/cJSON/cJSON.c")
    executable = out / "ota_host.exe"
    subprocess.run([str(cl), "/nologo", "/W3", "/utf-8", "/std:c11", "/UNDEBUG",
                    "/D_CRT_SECURE_NO_WARNINGS", f"/I{cjson.parent}",
                    f"/I{ROOT / 'tests/management_host/stubs'}", str(generated), str(cjson),
                    "bcrypt.lib", f"/Fe:{executable}"], cwd=out, env=env, check=True)
    subprocess.run([str(executable)], cwd=out, env=env, check=True)


if __name__ == "__main__":
    main()
