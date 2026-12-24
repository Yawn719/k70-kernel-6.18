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
    'clCreateProgramWithSource', 'clCreateProgramWithBinary', 'clReleaseProgram',
    'clCreateKernel', 'clReleaseKernel',
    'clCreateBuffer', 'clReleaseMemObject', 'clEnqueueReadBuffer', 'clEnqueueWriteBuffer',
    'clEnqueueReadBufferRect', 'clEnqueueWriteBufferRect', 'clEnqueueMapBuffer',
    'clEnqueueUnmapMemObject', 'clSVMAlloc', 'clSVMFree', 'clSetKernelArg',
    'clSetKernelArgSVMPointer', 'clEnqueueNDRangeKernel', 'clFinish',
)
LIBRARIES = {
    'libalLDC.so': ('Buffer_Init', 'Set_Parameters'),
    'libalAILDC.so': ('Buffer_Init_v2', 'Set_Working_Path', 'Set_ScreenOrientation'),
}


# GetWideDxgModeInfo reads enable:thresholds for DXG and CMS separately.
# Both sensor transitions have stalled rear 3840x2160 video on the OVX8000.
WIDE_MODES = 'wideBinningModeSwitchThre=1:3.5:2.5:360:420|1:420:360:485:525'
WIDE_FIXED = 'wideBinningModeSwitchThre=0:3.5:2.5:360:420|0:420:360:485:525'

# MIVI SuperNight (libmi_supernight_raw.so) has no CPU fallback on Route-B.
# Clearing only MIVISuperNightSupportMask keeps Sat.FeatureMask (0x176) and
# SrPhotographer's 1.5x/1.9x stream format intact while avoiding raw SN
# passthrough noise/overexposure, 0.6x RAW16 stride faults and miaisll crashes.
SUPERNIGHT_MASK = 'MIVISuperNightSupportMask=0x3C1F0F1F'
SUPERNIGHT_DISABLED = 'MIVISuperNightSupportMask=0x0'

ALLOCATOR_SHA256 = '5773564d1d211ff34d1f668f10324fad894a55cdd54846e3ffcba224998d5f1e'
P010_SHA256 = '3d83980c91e56e14dbfd3e199308c495b027058b111b4a15c080aa8ba0197b55'
PATCHER = Path(__file__).with_name('native') / 'camera_patch.c'


def _binary_patch(data, mode):
    """Run the C patcher, which locates ARM64 instructions instead of file offsets."""
    with TemporaryDirectory() as tmp:
        root = Path(tmp)
        source = root / 'input.bin'
        output = root / 'output.bin'
        executable = root / 'camera-patch'
        source.write_bytes(data)
        subprocess.run(['cc', '-std=c11', '-O2', '-Wall', '-Werror',
                        str(PATCHER), '-o', str(executable)], check=True)
        subprocess.run([executable, mode, source, output], check=True)
        return output.read_bytes()


def allow_hdr_video(data):
    """Route only the observed OS4 HDR recording and playback usages to linear P010."""
    if hashlib.sha256(data).hexdigest() != ALLOCATOR_SHA256:
        raise ValueError('Unexpected Route-B allocator')
    result = _binary_patch(data, 'allocator')
    if hashlib.sha256(result).hexdigest() != P010_SHA256:
        raise ValueError('Unexpected HDR video allocator output')
    return bytes(result)


STREAM_CONFIG = 'mivivendorstreamconfig.json'
STREAM_SHA256 = '84df568a10e4926d7c5c9746d49d575a8423cb6c591fec90d6465d46c01609a1'
YUV_HDR_SHA256 = '36af97efb3e5be93e17dc3cfce08ecd988d0fc634dc082c02e394c86605a4951'


def use_sat_yuv_hdr(config):
    # Only the stock MIUI Sat entry (0x8001) has 0x1f6. Clear RAW HDR
    # (bit 7), keeping YUV HDR (bit 4), HDR-SR and the stream list intact.
    if hashlib.sha256(config).hexdigest() != STREAM_SHA256:
        raise ValueError('Unexpected OS4 camera stream configuration')
    try:
        result = _binary_patch(config, 'sat-hdr')
    except subprocess.CalledProcessError as exc:
        raise ValueError('Unexpected OS4 camera stream configuration') from exc
    if hashlib.sha256(result).hexdigest() != YUV_HDR_SHA256:
        raise ValueError('Unexpected OS4 Sat YUV HDR configuration')
    return result


def read_stream_config(image):
    return subprocess.check_output(['dump.erofs', '--cat',
                                    '--path=/etc/camera/xiaomi/' + STREAM_CONFIG, image])


def stream_input(vendor_image):
    cached = vendor_image.with_name(STREAM_CONFIG)
    if cached.is_file():
        return cached.read_bytes()
    odm = vendor_image.with_name('odm.img')
    return read_stream_config(odm) if odm.is_file() else None


QNN_LIB = 'libarcsoft_qnnhtp.so'
QNN_SHA256 = '1d6ae35bdd91025d07b488f651ca18ed83896a834e2afba4db8635ab41af01e3'
QNN_FIXED_SHA256 = 'b1b6075339b50a18785620c281bd7905003f6920e21bc150cd432c7ce603a504'


def read_qnn(image):
    return subprocess.check_output(['dump.erofs', '--cat', '--path=/lib64/' + QNN_LIB, image])


def qnn_input(vendor_image):
    cached = vendor_image.with_name(QNN_LIB)
    odm = vendor_image.with_name('odm.img')
    if cached.is_file():
        return cached.read_bytes()
    if odm.is_file():
        return read_qnn(odm)
    return None


def fix_hdr_cleanup(library):
    # OS4.0.2.0 RAW HDR: the final release already owns the lock.
    # If the CDSP handle is -1, skip reopening it and taking the same lock
    # again. Branch to the common release. Valid handles still follow the
    # original conditional branch to remote cleanup.
    if hashlib.sha256(library).hexdigest() != QNN_SHA256:
        raise ValueError('Unexpected OS4 ArcSoft QNN library')
    try:
        result = _binary_patch(library, 'qnn')
    except subprocess.CalledProcessError as exc:
        raise ValueError('Unexpected OS4 ArcSoft QNN library') from exc
    if hashlib.sha256(result).hexdigest() != QNN_FIXED_SHA256:
        raise ValueError('Unexpected OS4 RAW HDR cleanup branch')
    return result


OFFLINEPOSTPROC_LIB = 'com.xiaomi.plugin.offlinepostproc.so'
OFFLINEPOSTPROC_PATH = '/lib64/camera/plugins/' + OFFLINEPOSTPROC_LIB
OFFLINEPOSTPROC_SHA256 = '337812ea28820420e28bf34d3e8a3a47f0e239bf76d38aeb47d9f0edc6dc8575'
OFFLINEPOSTPROC_FIXED_SHA256 = '525d5f2da248bc19a6be238835cc3a791ba2bd8eaf9f8b4915ce9493cb22fb8d'


def read_offlinepostproc(image):
    return subprocess.check_output(['dump.erofs', '--cat',
                                    '--path=' + OFFLINEPOSTPROC_PATH, image])


def offlinepostproc_input(vendor_image):
    cached = vendor_image.with_name(OFFLINEPOSTPROC_LIB)
    if cached.is_file():
        return cached.read_bytes()
    odm = vendor_image.with_name('odm.img')
    return read_offlinepostproc(odm) if odm.is_file() else None


def fix_offlinepostproc_supernight(library):
    # With MIVISuperNightSupportMask=0x0, xiaomi.mivi.supernight.mode stays 0
    # and 1.5x/1.9x/2x SR bursts emit YUV420_NV12. Ignore app-set
    # xiaomi.supernight.enabled in IdealRaw2YuvInstance0's isEnabled() so it
    # does not fail validateRequest() expecting RAW16/RAW10 input.
    if hashlib.sha256(library).hexdigest() != OFFLINEPOSTPROC_SHA256:
        raise ValueError('Unexpected OS4 offlinepostproc plugin')
    try:
        result = _binary_patch(library, 'offlinepostproc')
    except subprocess.CalledProcessError as exc:
        raise ValueError('Unexpected OS4 offlinepostproc plugin') from exc
    if hashlib.sha256(result).hexdigest() != OFFLINEPOSTPROC_FIXED_SHA256:
        raise ValueError('Unexpected OS4 offlinepostproc supernight patch')
    return result


CAMERA_SHA256 = 'fa7c3820ed388c6c93aea9fd75b4d12f00a366509c8efa2222e799879f57ca21'
EIS_SHA256 = '77123ce66f052ed8c98ad15e6b5c30d57b8b5ae372a250a6ea2a5fbadd6955d0'
SNPE_LIB = 'libSNPE.so'
SNPE_SHA256 = 'f11e7a3fb6ee9bad30c51672b451564a8f767ada3fbca11151652b520f04fd34'
SNPE_FIXED_SHA256 = 'fbeaa0011af1a869d3937b3dd24777ddc2fb63ca3c0c23b45d937d2cdddd423b'
SNPE_SPIN_STORES = (0x1b3808, 0x1b3c90)


def disable_snpe_spin(library):
    # Route-B has no CDSP or KGSL GPU, so libcamera_scene falls back to SNPE's
    # CPU runtime. Both worker constructors store 2000.0 ms at [x0, #0x240],
    # causing 8 inherited nice -19 workers to busy-spin on sched_yield() across
    # all cores. Store xzr (0.0 ms) so idle workers sleep on the condvar and
    # both dispatchers always notify under the mutex.
    if hashlib.sha256(library).hexdigest() != SNPE_SHA256:
        raise ValueError('Unexpected Vermeer SNPE runtime library')
    try:
        fixed = _binary_patch(library, 'snpe')
    except subprocess.CalledProcessError as exc:
        raise ValueError('Unexpected Vermeer SNPE runtime library') from exc
    if hashlib.sha256(fixed).hexdigest() != SNPE_FIXED_SHA256:
        raise ValueError('Unexpected patched SNPE runtime library')
    return fixed


def preserve_video_stabilization(camera):
    # The OS4 wrapper selects NoGPU for small implementation-defined video
    # outputs. MFHDR needs the original 0x8004 graph for its MISv2 output.
    # Reuse the wrapper's metadata lookup instead of clearing stabilization.
    # x22 owns the session clone, w23 holds the FPS-based fallback mode.
    if hashlib.sha256(camera).hexdigest() != CAMERA_SHA256:
        raise ValueError('Unexpected Vermeer camera HAL for video stabilization')
    try:
        result = _binary_patch(camera, 'camera')
    except subprocess.CalledProcessError as exc:
        raise ValueError('Unexpected Vermeer camera HAL for video stabilization') from exc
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
                'access',
            ])
            build_stub(work, 'libdl.so', 'LIBC', ['dlopen', 'dlsym', 'dladdr'])
            deps = [work / 'libc.so', work / 'libdl.so']
            flags = []
            exports = list(OPENCL_EXPORTS)
        else:
            prefix = output.stem.removeprefix('lib')
            exports = [f'{prefix}_{name}' for name in
                       (*LIBRARIES[output.name], 'Buffer_Run', 'Buffer_Deinit', 'VersionInfo_Get')]
            build_stub(work, 'libc.so', 'LIBC', ['malloc', 'free', 'memcpy', 'pthread_mutex_lock',
                                                 'pthread_mutex_unlock', 'pthread_create', 'pthread_join'])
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
