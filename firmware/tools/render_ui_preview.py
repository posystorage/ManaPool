"""Build the firmware's real LVGL view code on Windows and export I1 400x300 previews."""
import argparse, os, shutil, subprocess, tempfile
from pathlib import Path
from PIL import Image, ImageOps, ImageDraw, ImageFont
ROOT=Path(__file__).resolve().parents[1]
WORKSPACE = ROOT.parent / 'workspace'
def execute(command, env, cwd, log):
    with log.open('w',encoding='utf-8') as out:
        result=subprocess.run(command,env=env,cwd=cwd,stdout=out,stderr=subprocess.STDOUT)
    if result.returncode:
        print(log.read_text(encoding='utf-8',errors='replace')[-14000:])
        raise SystemExit(result.returncode)
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, default=WORKSPACE / 'test-results/ui-preview')
    parser.add_argument('--hide-standby-indicator', action='store_true')
    parser.add_argument('--cold-home-only', action='store_true',
                        help='Run only the cold offline boot regression and export its first frame')
    args = parser.parse_args()
    out = args.output.resolve()
    if not out.is_relative_to(WORKSPACE.resolve()):
        parser.error('--output must be a directory within workspace')
    out.mkdir(parents=True, exist_ok=True)
    build = WORKSPACE / 'build/ui-preview'
    build.mkdir(parents=True, exist_ok=True)
    temp = WORKSPACE / 'tmp'
    temp.mkdir(parents=True, exist_ok=True)
    os.environ.update(TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp), PYTHONDONTWRITEBYTECODE='1')
    component_roots = (
        ROOT / 'managed_components',
        WORKSPACE / 'build/firmware-source/firmware/managed_components',
        WORKSPACE / 'build/verify/firmware-source/firmware/managed_components',
    )
    components = next((candidate for candidate in component_roots
                       if (candidate / 'lvgl__lvgl/CMakeLists.txt').is_file()
                       and (candidate / 'espressif__cjson/cJSON/cJSON.c').is_file()), None)
    if components is None:
        parser.exit(1, 'Build the main firmware with tools/build/firmware.ps1 -Verify to restore LVGL and cJSON.\n')
    vswhere=Path(os.environ.get('ProgramFiles(x86)','C:/Program Files (x86)'))/'Microsoft Visual Studio/Installer/vswhere.exe'
    vs=Path(subprocess.check_output([str(vswhere),'-latest','-products','*','-requires','Microsoft.VisualStudio.Component.VC.Tools.x86.x64','-property','installationPath'],text=True).strip())
    vcvars=vs/'Common7/Tools/VsDevCmd.bat'
    raw=subprocess.check_output(f'cmd.exe /u /d /c call "{vcvars}" -no_logo -arch=x64 >nul && set')
    env=dict(os.environ)
    for line in raw.decode('utf-16le').splitlines():
        if '=' in line and not line.startswith('='):
            key, value = line.split('=', 1)
            env[key.upper()] = value
    cmake_path = shutil.which('cmake.exe', path=env['PATH'])
    ninja_path = shutil.which('ninja.exe', path=env['PATH'])
    if cmake_path is None or ninja_path is None:
        parser.error('CMake and Ninja must be on PATH after loading the Visual Studio environment')
    cmake = Path(cmake_path)
    ninja = Path(ninja_path)
    compiler = Path(env['VCTOOLSINSTALLDIR']) / 'bin/Hostx64/x64/cl.exe'
    execute([str(cmake), '-S', str(ROOT / 'tests/ui_preview'), '-B', str(build), '-G', 'Ninja',
             '-DCMAKE_BUILD_TYPE=Debug', f'-DCMAKE_MAKE_PROGRAM={ninja.as_posix()}',
             f'-DCMAKE_C_COMPILER={compiler.as_posix()}', f'-DCMAKE_CXX_COMPILER={compiler.as_posix()}',
             f'-DAQM_MANAGED_COMPONENTS_DIR={components.as_posix()}',
             f'-DAQM_PREVIEW_STANDBY_ICON={"OFF" if args.hide_standby_indicator else "ON"}'], env, ROOT, build / 'configure.log')
    targets = ['offline_tests'] if args.cold_home_only else ['ui_preview', 'offline_tests']
    execute([str(cmake), '--build', str(build), '--parallel', '2', '--target', *targets],
            env, ROOT, build / 'build.log')
    cold_home = build / 'management_host/offline_tests.exe'
    with tempfile.TemporaryDirectory(prefix='cold-home-', dir=WORKSPACE / 'tmp') as test_dir:
        records = Path(test_dir)
        execute([str(cold_home), '--seed-cold-home'], env, records, build / 'cold-home-seed.log')
        execute([str(cold_home), '--draw-cold-home'], env, records, build / 'cold-home-draw.log')
        execute([str(cold_home), '--verify-home-retry'], env, records, build / 'cold-home-retry.log')
        with Image.open(records / 'cold-boot-home.pbm') as first_frame:
            assert first_frame.size == (400, 300)
            first_frame.convert('1').save(out / 'cold-boot-home.png')
    with tempfile.TemporaryDirectory(prefix='boot-priority-', dir=WORKSPACE / 'tmp') as test_dir:
        records = Path(test_dir)
        execute([str(cold_home), '--seed-boot-priority'], env, records, build / 'boot-priority-seed.log')
        execute([str(cold_home), '--verify-boot-priority'], env, records, build / 'boot-priority-verify.log')
    with tempfile.TemporaryDirectory(prefix='boot-worker-', dir=WORKSPACE / 'tmp') as test_dir:
        records = Path(test_dir)
        execute([str(cold_home), '--seed-boot-worker'], env, records, build / 'boot-worker-verify.log')
    print((build / 'cold-home-draw.log').read_text(encoding='utf-8', errors='replace'))
    print((build / 'cold-home-retry.log').read_text(encoding='utf-8', errors='replace'))
    print((build / 'boot-priority-verify.log').read_text(encoding='utf-8', errors='replace'))
    print((build / 'boot-worker-verify.log').read_text(encoding='utf-8', errors='replace'))
    if args.cold_home_only:
        return
    execute([str(build/'ui_preview.exe')],env,out,build/'preview.log')
    print((build/'preview.log').read_text(encoding='utf-8',errors='replace'))
    for pbm in out.glob('*.pbm'):
        with Image.open(pbm) as source:
            assert source.size==(400,300)
            source.convert('1').save(pbm.with_suffix('.png'))
    panels=['home-demo','wifi-setup','settings-demo','home-empty','wifi-phone-guide','display-layout']
    captions=['OVERVIEW / DEMO','WI-FI SETUP / DESIGN','SETTINGS / DEMO','OVERVIEW / EMPTY','PHONE SETUP / DEMO','DISPLAY OPTIONS']
    board=Image.new('RGB',(1272,728),'#e6e4dd');d=ImageDraw.Draw(board)
    font=ImageFont.truetype(str(Path(os.environ['WINDIR']) / 'Fonts/segoeui.ttf'),16)
    for i,(name,caption) in enumerate(zip(panels,captions)):
        x=20+(i%3)*416;y=16+(i//3)*352
        d.text((x,y),caption,fill='#272721',font=font)
        with Image.open(out/(name+'.png')) as im:board.paste(im.convert('RGB'),(x,y+28))
        d.rectangle((x-1,y+27,x+400,y+328),outline='#aaa79e',width=1)
    board.save(out/'overview.png')
    print('Exported native 400x300 1-bit PNGs; overview uses the same pixels without scaling.')
if __name__=='__main__':main()
