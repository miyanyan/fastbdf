"""Build one shared C++ runtime for all Linux DSOs, using xclang's shipped sources."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys


def ensure_runtime():
    toolchain = Path(os.environ['CPPKITS_XCLANG_TOOLCHAIN'])
    xclang = toolchain.parents[3]
    version = subprocess.check_output([str(xclang / 'bin/clang++.exe'), '--version'])
    identity = hashlib.sha256(Path(__file__).read_bytes() + version).hexdigest()
    prefix = Path(os.environ['CPPKITS_LINUX_RUNTIME'])
    stamp = prefix / 'build-id.txt'
    required = ['libc++.so.1.0', 'libc++abi.so.1.0', 'libunwind.so.1.0']
    if (stamp.exists() and stamp.read_text() == identity
            and all((prefix / 'lib' / name).exists() for name in required)):
        return identity
    build = Path(__file__).resolve().parents[2] / 'build/runtime-linux'
    build.mkdir(parents=True, exist_ok=True)
    args = [
        'cmake', '--fresh', '-S', str(xclang / 'libc++/src/runtimes'), '-B', str(build), '-G', 'Ninja',
        '-DCMAKE_TOOLCHAIN_FILE=' + str(toolchain),
        '-DXCLANG_TARGET=x86_64-unknown-linux-gnu', '-DCMAKE_BUILD_TYPE=Release',
        '-DCMAKE_INSTALL_PREFIX=' + str(prefix),
        '-DLLVM_ENABLE_RUNTIMES=libunwind;libcxxabi;libcxx',
        '-DLLVM_DEFAULT_TARGET_TRIPLE=x86_64-unknown-linux-gnu',
        '-DCMAKE_EXE_LINKER_FLAGS=--rtlib=compiler-rt --unwindlib=none -nostdlib++',
        '-DCMAKE_SHARED_LINKER_FLAGS=--rtlib=compiler-rt --unwindlib=none -nostdlib++',
        '-DLIBCXX_ENABLE_SHARED=ON', '-DLIBCXX_ENABLE_STATIC=OFF',
        '-DLIBCXXABI_ENABLE_SHARED=ON', '-DLIBCXXABI_ENABLE_STATIC=OFF',
        '-DLIBUNWIND_ENABLE_SHARED=ON', '-DLIBUNWIND_ENABLE_STATIC=OFF',
        '-DLIBCXXABI_USE_LLVM_UNWINDER=ON', '-DLIBCXXABI_USE_COMPILER_RT=ON',
        '-DLIBUNWIND_USE_COMPILER_RT=ON', '-DLIBCXX_USE_COMPILER_RT=ON',
        '-DLIBCXXABI_HAS_CXA_THREAD_ATEXIT_IMPL=OFF', '-DLLVM_INCLUDE_TESTS=OFF',
        '-DLLVM_INCLUDE_DOCS=OFF', '-DLIBCXX_INCLUDE_TESTS=OFF',
        '-DLIBCXXABI_INCLUDE_TESTS=OFF', '-DLIBUNWIND_INCLUDE_TESTS=OFF',
        '-DCMAKE_INSTALL_RPATH=$ORIGIN', '-DCMAKE_BUILD_WITH_INSTALL_RPATH=ON',
    ]
    report = build / 'shared-runtime.log'
    print(f'Preparing shared Linux C++ runtime; log: {report}', file=sys.stderr, flush=True)
    with report.open('w', encoding='utf-8') as log:
        for command in (args, ['cmake', '--build', str(build), '--target', 'install', '--parallel', '8']):
            result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT)
            if result.returncode:
                raise RuntimeError(f'Shared runtime build failed; see {report}')
    stamp.write_text(identity)
    return identity


if __name__ == '__main__':
    print(ensure_runtime())
