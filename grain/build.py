"""Build and test the grain core with LLVM clang.

    python grain/build.py test     host build + tests on the first local camera JPEG
    python grain/build.py test -fsanitize=address,undefined -fno-sanitize-recover=undefined
    python grain/build.py arm      freestanding ARMv7 object for the ZV-E10 (Cortex-A5, no NEON)
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
OUT = ROOT / 'build'
FIXTURES = ROOT.parent / 'calibration' / 'camera-tests'
SOURCES = [ROOT / 'src' / 'zvgrain.c']
WARNINGS = ['-Wall', '-Wextra', '-Werror', '-Wno-unused-function']
VENDOR = ['-isystem', str(ROOT / 'vendor' / 'filmpost')]


def clang() -> str:
    found = shutil.which('clang') or r'C:\Program Files\LLVM\bin\clang.exe'
    if not Path(found).exists():
        sys.exit('clang not found: install LLVM or put clang on PATH')
    return found


def run(cmd: list) -> None:
    print(' '.join(str(c) for c in cmd))
    if subprocess.run([str(c) for c in cmd]).returncode:
        sys.exit('build failed')


def runtime_env() -> dict:
    """Sanitizer runtimes are DLLs next to clang's resource dir on Windows."""
    env = dict(os.environ)
    resource = subprocess.run([clang(), '-print-resource-dir'], capture_output=True, text=True).stdout.strip()
    runtime = Path(resource) / 'lib' / 'windows'
    if runtime.exists():
        env['PATH'] = f"{runtime}{os.pathsep}{env.get('PATH', '')}"
    return env


def test(extra: list) -> int:
    OUT.mkdir(exist_ok=True)
    exe = OUT / ('test_zvgrain' + ('.exe' if os.name == 'nt' else ''))
    host_defines = ['-D_CRT_SECURE_NO_WARNINGS'] if os.name == 'nt' else []
    run([clang(), '-std=c99', '-O2', '-g', *WARNINGS, *host_defines, *VENDOR, *extra, *SOURCES,
         ROOT / 'tests' / 'test_zvgrain.c', '-o', exe])
    photos = sorted(FIXTURES.glob('*.JPG')) if FIXTURES.exists() else []
    outputs = OUT / 'outputs'
    outputs.mkdir(exist_ok=True)
    code = subprocess.run([str(exe)] + ([str(photos[0]), str(outputs)] if photos else []), env=runtime_env()).returncode
    return code or check_outputs_with_pillow(outputs)


def check_outputs_with_pillow(outputs: Path) -> int:
    """Second, independent decoder over every JPEG the tests wrote; skipped without Pillow."""
    try:
        from PIL import Image
    except ImportError:
        print('SKIP: Pillow not installed; outputs not re-decoded')
        return 0
    bad = 0
    for path in sorted(outputs.glob('*.jpg')):
        try:
            with Image.open(path) as image:
                image.load()
                print(f'pillow ok {path.name} {image.size} {image.mode}')
        except Exception as error:
            print(f'pillow FAIL {path.name}: {error}')
            bad += 1
    return 1 if bad else 0


def llvm_tool(name: str) -> str:
    return str(Path(clang()).with_name(name + Path(clang()).suffix))


def arm() -> int:
    """Thumb-2 PIC object; fails if it needs any symbol from outside (libc, libgcc division helpers)."""
    OUT.mkdir(exist_ok=True)
    obj = OUT / 'zvgrain-armv7.o'
    run([clang(), '--target=armv7a-linux-gnueabi', '-mcpu=cortex-a5', '-mthumb', '-mfpu=vfpv3-d16',
         '-mfloat-abi=softfp', '-ffreestanding', '-fno-builtin', '-nostdlib', '-fPIC', '-std=c99', '-O2',
         *WARNINGS, *VENDOR, '-c', *SOURCES, '-o', obj])
    undefined = subprocess.run([llvm_tool('llvm-nm'), '--undefined-only', obj],
                               capture_output=True, text=True, check=True).stdout.split()
    undefined = [name for name in undefined if name != 'U']
    if undefined:
        print(f'FAIL: {obj.name} needs external symbols: {", ".join(undefined)}')
        return 1
    print(f'ok: {obj.name} is self-contained')
    return 0


if __name__ == '__main__':
    target = sys.argv[1] if len(sys.argv) > 1 else 'test'
    if target == 'test':
        sys.exit(test(sys.argv[2:]))
    if target == 'arm':
        sys.exit(arm())
    else:
        sys.exit(__doc__)
