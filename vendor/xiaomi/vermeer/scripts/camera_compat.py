# SPDX-License-Identifier: GPL-2.0-only
"""Build OS4 Vermeer camera adapters and preserve video stabilization."""
import hashlib
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from build_bt_hal import TARGET, build_stub, verify_abi

OS402 = 'ro.vendor.build.version.incremental=OS4.0.2.0.XNKCNXM'
OPENCL_LIB = 'libOpenCL.so'
OPENCL_EXPORTS = (
    'clGetPlatformIDs', 'clGetDeviceIDs', 'clCreateContext', 'clReleaseContext',
    'clCreateProgramWithBinary', 'clReleaseProgram', 'clCreateKernel', 'clReleaseKernel',
    'clCreateBuffer', 'clReleaseMemObject', 'clEnqueueReadBuffer', 'clEnqueueWriteBuffer',
    'clEnqueueReadBufferRect', 'clEnqueueWriteBufferRect', 'clEnqueueMapBuffer',
    'clEnqueueUnmapMemObject', 'clSVMAlloc', 'clSVMFree', 'clSetKernelArg',
    'clSetKernelArgSVMPointer', 'clEnqueueNDRangeKernel', 'clFinish',
)
LIBRARIES = {
    'libalLDC.so': ('Buffer_Init', 'Set_Parameters'),
    'libalAILDC.so': ('Buffer_Init_v2', 'Set_Working_Path', 'Set_ScreenOrientation'),
}


CAMERA_SHA256 = 'fa7c3820ed388c6c93aea9fd75b4d12f00a366509c8efa2222e799879f57ca21'
EIS_SHA256 = '4535cdbaf619dd1d35539ef578348d6b04651aef8d2941eab61f39b6ca42ee9e'


def preserve_video_stabilization(camera):
    # The overlay's 0x8004 compatibility path clones session parameters and
    # clears ANDROID_CONTROL_VIDEO_STABILIZATION_MODE (0x10011). Omit just
    # that store, retaining the requested value and the NoGPU mode selection.
    offset = 0x19deb8
    store = bytes.fromhex('1f010039')  # strb wzr, [x8]
    nop = bytes.fromhex('1f2003d5')
    if (hashlib.sha256(camera).hexdigest() != CAMERA_SHA256 or
            camera[offset:offset + 4] != store):
        raise ValueError('Unexpected Vermeer camera HAL for video stabilization')
    result = camera[:offset] + nop + camera[offset + 4:]
    if hashlib.sha256(result).hexdigest() != EIS_SHA256:
        raise ValueError('Unexpected stabilized camera HAL')
    return result


def build(source, output):
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=output.parent) as tmp:
        work = Path(tmp)
        library = work / output.name
        if output.name == OPENCL_LIB:
            build_stub(work, 'libc.so', 'LIBC', [
                'malloc', 'calloc', 'free', 'posix_memalign',
                'memcpy', 'memmove', 'memset', 'memcmp', 'strcmp', 'strncmp',
                'pthread_mutex_lock', 'pthread_mutex_unlock', 'pthread_create', 'pthread_join',
            ])
            build_stub(work, 'libdl.so', 'LIBC', ['dlopen', 'dlsym'])
            deps = [work / 'libc.so', work / 'libdl.so']
            flags = []
            exports = list(OPENCL_EXPORTS)
        else:
            prefix = output.stem.removeprefix('lib')
            exports = [f'{prefix}_{name}' for name in
                       (*LIBRARIES[output.name], 'Buffer_Run', 'Buffer_Deinit', 'VersionInfo_Get')]
            build_stub(work, 'libc.so', 'LIBC', ['malloc', 'free', 'memcpy', 'pthread_mutex_lock',
                                                 'pthread_mutex_unlock'])
            deps = [work / 'libc.so']
            flags = ['-DCAPTURE'] if output.name == 'libalAILDC.so' else []
        subprocess.run([
            'clang', f'--target={TARGET}', '-std=c11', '-ffreestanding', '-nostdlib',
            '-fPIC', '-shared', '-fuse-ld=lld', '-O3', '-Wall', '-Werror', '-ffixed-x18',
            '-mbranch-protection=standard', '-Wl,-z,defs,-z,max-page-size=16384',
            f'-Wl,-soname,{output.name}', *flags, source, *deps, '-o', library,
        ], check=True)
        verify_abi(library, output.name, exports)
        library.replace(output)


if __name__ == '__main__':
    build(*map(Path, sys.argv[1:]))
