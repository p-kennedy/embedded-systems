"""Compile real control.c against minimal test doubles (requires GCC/Clang).

This is a deterministic logic test, not a physical-board or scheduling test.
Run from the root with: python tests/test_control_native.py
"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile


def main():
    compiler = os.environ.get('CC') or shutil.which('gcc') or shutil.which('clang')
    if not compiler:
        raise SystemExit('Install GCC/Clang or set CC to run the optional native test.')
    native = Path(__file__).resolve().parent / 'native'
    with tempfile.TemporaryDirectory() as work:
        executable = Path(work) / ('control_test.exe' if os.name == 'nt' else 'control_test')
        subprocess.run([compiler, '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-I', str(native / 'stubs'), str(native / 'test_control.c'),
                        '-o', str(executable)], check=True)
        subprocess.run([str(executable)], check=True)


if __name__ == '__main__':
    main()
