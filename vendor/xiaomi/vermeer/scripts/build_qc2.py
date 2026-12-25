# SPDX-License-Identifier: GPL-2.0-only
"""Link the Kalama image transform adapter without bundling vendor binaries."""
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from build_bt_hal import TARGET, build_stub, verify_abi

PROCESS = '_ZN3qc217QC2ImageConverter7processEPNS_9QC2Buffer7GraphicES3_'
ACCESSORS = ('format', 'width', 'height', 'stride', 'sliceHeight', 'allocSize', 'offset', 'fd')
UTILS = [f'_ZNK3qc29QC2Buffer7Graphic{len(name)}{name}Ev' for name in ACCESSORS]
# Keep the plugin first. QC2 resolves QC2Codec_GetPlugin through this dependency,
# and the plugin's process() import resolves to the adapter within this group.
LIBS = {
    'libqcodec2_imgtxrfilter.so': ['QC2Codec_GetPlugin'],
    'libqcodec2_utils.so': [PROCESS, *UTILS],
    'libyuv.so': ['ABGRToNV12'],
    'libdl.so': ['dlopen', 'dlsym', 'dlclose'],
    'libc.so': [
        '__errno', 'fstat', 'memcpy', 'mmap', 'munmap', 'ioctl',
        'pthread_create', 'pthread_join',
        'pthread_mutex_lock', 'pthread_mutex_unlock',
        'pthread_cond_wait', 'pthread_cond_signal', 'pthread_cond_broadcast',
    ],
}


def build(source, output, headers):
    output.parent.mkdir(exist_ok=True, parents=True)
    with TemporaryDirectory(dir=output.parent) as tmp:
        work = Path(tmp)
        for name, symbols in LIBS.items():
            build_stub(work, name, 'LIBC' if name in ('libc.so', 'libdl.so') else '', symbols)
        library = work / output.name
        subprocess.run([
            'clang', f'--target={TARGET}', '-std=c++17', '-ffreestanding', '-nostdlib',
            '-isystem', headers, '-fPIC', '-shared', '-fuse-ld=lld', '-O3', '-Wall',
            '-Wextra', '-Werror', '-fno-exceptions', '-fno-rtti', '-ffixed-x18', '-mno-outline-atomics',
            '-mbranch-protection=standard', '-Wl,-z,defs,--no-as-needed,-z,max-page-size=16384',
            f'-Wl,-soname,{output.name}', source, *(work / name for name in LIBS), '-o', library,
        ], check=True)
        verify_abi(library, output.name, [PROCESS])
        library.replace(output)


if __name__ == '__main__':
    build(*map(Path, sys.argv[1:]))
