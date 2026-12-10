"""Compile the real audio driver and cue generator with deterministic host I/O.

No ESP-IDF installation or target hardware is needed. Generated sources and
executables stay under workspace/test-results/audio-host.
"""
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
WORKSPACE = ROOT.parent / "workspace"
OUT = WORKSPACE / "test-results/audio-host"


def without_includes(path):
    return "\n".join(line for line in path.read_text(encoding="utf-8").splitlines()
                     if not line.startswith(("#include", "#pragma once")))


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


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    temp = WORKSPACE / "tmp"
    temp.mkdir(parents=True, exist_ok=True)
    os.environ.update(TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp))
    template = (ROOT / "tests/audio_host.c.in").read_text(encoding="utf-8")
    for marker, relative_path in (
        ("/* AUDIO_HEADER */", "components/audio/include/audio.h"),
        ("/* WAVE_HEADER */", "components/audio/audio_waveform.h"),
        ("/* WAVE_SOURCE */", "components/audio/audio_waveform.c"),
        ("/* AUDIO_SOURCE */", "components/audio/audio.c"),
    ):
        if marker not in template:
            raise ValueError(f"Missing insertion marker: {marker}")
        template = template.replace(marker, without_includes(ROOT / relative_path))
    source = OUT / "audio_host.c"
    source.write_text(template, encoding="utf-8", newline="\n")
    cl, env = compiler_environment()
    exe = OUT / "audio_host.exe"
    subprocess.run([str(cl), "/nologo", "/std:c11", "/utf-8", "/W4",
                    str(source), "/Fo" + str(OUT / "audio_host.obj"),
                    "/Fe" + str(exe)], cwd=OUT, env=env, check=True)
    for scenario in range(21):
        subprocess.run([str(exe), str(scenario)], cwd=OUT, check=True)


if __name__ == "__main__":
    main()
