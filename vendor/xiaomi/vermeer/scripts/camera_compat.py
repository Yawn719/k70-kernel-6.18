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

ALLOCATOR_SHA256 = '5773564d1d211ff34d1f668f10324fad894a55cdd54846e3ffcba224998d5f1e'
P010_SHA256 = '0c562be8a555f6fbd9219f737c9f48b4b974c60a1e40680e30b34835b72f51f5'
HDR_VIDEO_USAGE = 0x10000040430322


def allow_hdr_video(data):
    """Route only the observed OS4 HDR recording usage to linear P010."""
    if hashlib.sha256(data).hexdigest() != ALLOCATOR_SHA256:
        raise ValueError('Unexpected Route-B allocator')
    result = bytearray(data)
    # Text VA = file offset + 0x1000. Reuse the informational logging
    # block for two comparisons. Protected requests retain their layout.
    result[0x18684:0x18688] = bytes.fromhex('3b057037')  # tbnz w27, #14, 0x19728
    # Only redirect the format == 0x36 branches. Leave NV21 unchanged.
    result[0x18698:0x1869c] = bytes.fromhex('40030054')  # allocate -> 0x19700
    result[0x1906c:0x19070] = bytes.fromhex('20b5ff54')  # isSupported -> 0x19710
    # ldr x9, 0x19720; cmp usage, x9; b.ne reject; b layout
    result[0x18700:0x18720] = bytes.fromhex(
        '09010058 7f0309eb e1fcff54 07000014 '  # x27, reject 0x196a4, layout 0x19728
        '89000058 bf0009eb 014b0054 59020014')  # x5, reject 0x1a078, layout 0x1a080
    result[0x18720:0x18728] = HDR_VIDEO_USAGE.to_bytes(8, 'little')
    if hashlib.sha256(result).hexdigest() != P010_SHA256:
        raise ValueError('Unexpected HDR video allocator output')
    return bytes(result)


STREAM_CONFIG = 'mivivendorstreamconfig.json'
STREAM_SHA256 = '84df568a10e4926d7c5c9746d49d575a8423cb6c591fec90d6465d46c01609a1'
YUV_HDR_SHA256 = '36af97efb3e5be93e17dc3cfce08ecd988d0fc634dc082c02e394c86605a4951'


def use_sat_yuv_hdr(config):
    # Only the stock MIUI Sat entry (0x8001) has 0x1f6. Clear RAW HDR
    # (bit 7), keeping YUV HDR (bit 4), HDR-SR and the stream list intact.
    raw = b'"FeatureMask" : 502,'
    if hashlib.sha256(config).hexdigest() != STREAM_SHA256 or config.count(raw) != 1:
        raise ValueError('Unexpected OS4 camera stream configuration')
    result = config.replace(raw, b'"FeatureMask" : 374,')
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
    # OS4.0.2.0 RAW HDR: the final release already owns the lock at 0x5510.
    # If the CDSP handle is -1, skip reopening it and taking the same lock
    # again. Branch to the common release at 0x55b4. Valid handles still
    # follow the original b.ne at 0x5564 to the remote cleanup at 0x55ac.
    offset = 0x5568
    if (hashlib.sha256(library).hexdigest() != QNN_SHA256 or
            library[offset:offset + 4] != bytes.fromhex('e8030032')):
        raise ValueError('Unexpected OS4 ArcSoft QNN library')
    result = library[:offset] + bytes.fromhex('13000014') + library[offset + 4:]
    if hashlib.sha256(result).hexdigest() != QNN_FIXED_SHA256:
        raise ValueError('Unexpected OS4 RAW HDR cleanup branch')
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
    store_x8 = bytes.fromhex('082001f9')   # str x8, [x0, #0x240]
    store_xzr = bytes.fromhex('1f2001f9')  # str xzr, [x0, #0x240]
    if hashlib.sha256(library).hexdigest() != SNPE_SHA256:
        raise ValueError('Unexpected Vermeer SNPE runtime library')
    result = bytearray(library)
    for offset in SNPE_SPIN_STORES:
        if result[offset:offset + 4] != store_x8:
            raise ValueError(f'Unexpected SNPE spin timeout store at {offset:#x}')
        result[offset:offset + 4] = store_xzr
    fixed = bytes(result)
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
    route = bytes.fromhex(
        'c1008052 e133b072 '  # w1 = com.xiaomi.sessionparams.EnableVideoHDR (int32)
        'e2430091 e00316aa '  # x2 = sp + 16 (entry), x0 = x22
        '87feff97 e0000035 '  # find_camera_metadata_entry; keep fallback if absent
        'e81740f9 a80000b4 '  # x8 = entry.data.i32; skip if null
        '080140b9 68000034 '  # skip if disabled
        '97009052 1f2003d5')  # mov w23, #0x8004; nop
    result = camera[:0x19de8c] + route + camera[0x19debc:]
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
