# SPDX-License-Identifier: GPL-2.0-only
"""Round-trip checks for Vermeer boot artifacts, without a connected phone."""
import argparse
import boot_modules
import clvk
import turnip
import ctypes
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess

from camera_compat import (SUPERNIGHT_DISABLED, WIDE_FIXED, EIS_SHA256, LIBRARIES,
                           OFFLINEPOSTPROC_LIB, OPENCL_LIB, OS402, QNN_LIB, SNPE_FIXED_SHA256,
                           SNPE_LIB, fix_hdr_cleanup, fix_offlinepostproc_supernight,
                           offlinepostproc_input, qnn_input, STREAM_CONFIG, stream_input,
                           use_sat_yuv_hdr)
from face_unlock import (FILE_CONTEXT_LINE as FACE_FILE_CONTEXT,
                         SECURE_CAM_SHA256, SHIM_NAME as FACE_SHIM_NAME,
                         WRAP_LINE as FACE_WRAP_LINE, WRAP_NAME as FACE_WRAP_NAME)
from overlay_labels import verify_labels
from config import read, verify_overlay_capacity
from hdr_recording import (CHI_SELECTOR_PATH, CHI_SELECTOR_STOCK_SHA256, COMPOSER3_HDR_SHA256,
                           MAPPER4_HDR_SHA256, MAPPER4_LIB,
                           MAPPER5_HDR_SHA256, MAPPER5_LIB, chi_selector_input,
                           patch_chi_selector_hdr)
from overlay import (
    AOD_FIXED,
    AOD_SENSOR,
    CAMERA_EGL_FIXED_SHA256,
    CAMERA_PROVIDER_RC,
    CITSENSOR_IMPL_LIB,
    ASSETS,
    DIAGCOMMD_RC_PATH,
    DV_DECODER,
    FASTRPC_CDSP_FILE_CONTEXTS,
    FASTRPC_CDSP_UEVENTD,
    PLAYBACK_LIBS,
    KALAMA_CODECS,
    MAINLINE_SYSFS_GENFSCON,
    MI_DISPLAY_SYSFS_GENFSCON,
    MIUI_EXT_RC,
    NATIVE_DISPLAY_FIXED_SHA256,
    OS402_SEPOLICY_ALLOW,
    PERFSERVICE_RC,
    charger_monitor,
    citsensor_impl_input,
    disable_diagcommd,
    fix_camera_provider_rc,
    fix_citsensor_impl,
    fix_miui_ext_rc,
    fix_perfservice_rc,
    hdr_playback_codecs,
    migt_init,
    perf_ready_action,
    read_vendor_file,
    userdata_policy,
    userdata_rows,
    SF_NAME,
    SF_PQ,
    SF_STOCK,
    KIWI_HAL,
    kiwi_backend,
)
from pack_vendor_boot import ENTRY, FDT, LIMIT, PAGE, PROP, boot_dtb, trees, unpack
from prepare_init_boot import (FIRST_STAGE, VENDOR_MODULE_LISTS, align, check_kernelsu, decompress,
                               ota_fstab, parse_cpio, read_init_boot, require_init, same_ksu_kmi)


def canonical(blob):
    # libfdt can leave unused strings after deleting a property.
    return subprocess.check_output(["dtc", "-qqq", "-I", "dtb", "-O", "dtb", "-s"],
                                   input=blob)


def verify_vendor(base, result, dtb, overlay):
    original, ramdisk, dtbs, table, config = unpack(base)
    header, new_ramdisk, new_dtbs, new_table, new_config = unpack(result)
    end = PAGE + sum(align(len(part), PAGE)
                     for part in (new_ramdisk, new_dtbs, new_table)) + len(new_config)
    if len(result) != LIMIT or result.count(0, end) != LIMIT - end:
        raise ValueError("Invalid vendor_boot partition size or padding")
    for pos, length in ((24, 4), (2100, 4), (2112, 8)):
        header[pos:pos + length] = original[pos:pos + length]
    if (header != original or new_config != config or new_table[:-ENTRY.size] != table or
            not new_ramdisk.startswith(ramdisk)):
        raise ValueError("Original vendor_boot data changed")
    size, offset, kind, name, *ids = ENTRY.unpack(new_table[-ENTRY.size:])
    if (offset != len(ramdisk) or size + offset != len(new_ramdisk) or
            kind != 1 or name.rstrip(b"\0") != b"vermeer" or any(ids)):
        raise ValueError("Invalid platform fragment")
    files, _ = parse_cpio(decompress(new_ramdisk[offset:]))
    if set(files) != {b"vermeer-overlay.erofs"} or files[b"vermeer-overlay.erofs"].body != overlay:
        raise ValueError("Wrong vendor overlay")
    for old, new in zip(trees(dtbs), trees(new_dtbs), strict=True):
        length = ctypes.c_int()
        ptr = FDT.fdt_getprop(new, 0, PROP, ctypes.byref(length))
        if not ptr or length.value != len(dtb) or ctypes.string_at(ptr, len(dtb)) != dtb:
            raise ValueError("Wrong board DTB payload")
        buf = ctypes.create_string_buffer(new)
        if FDT.fdt_delprop(buf, 0, PROP) or canonical(buf.raw) != canonical(old):
            raise ValueError("Board tree changed beyond the Vermeer property")


def verify_wlan(dtb, config):
    for option in ('CFG80211', 'MAC80211', 'PCIE_QCOM_VERMEER_DRV', 'MHI_BUS', 'QRTR_MHI', 'QCOM_QMI_HELPERS',
                   'PCI_PWRCTRL_PWRSEQ', 'XIAOMI_VERMEER_PCIE', 'QCOM_AOSS_QMP', 'DMA_CMA',
                   'BOOT_CONFIG'):
        if config.get('CONFIG_' + option) != 'y':
            raise ValueError(f'Missing built-in WLAN dependency {option}')
    if config.get('CONFIG_ATH12K') in ('y', 'm'):
        raise ValueError('Unexpected competing WLAN stack')
    def prop(path, name):
        node = FDT.fdt_path_offset(dtb, path)
        length = ctypes.c_int()
        ptr = FDT.fdt_getprop(dtb, node, name, ctypes.byref(length)) if node >= 0 else None
        if not ptr or length.value < 0:
            raise ValueError(f'Missing WLAN property {path!r} {name!r}')
        return ctypes.string_at(ptr, length.value)

    def check(path, name, value):
        if prop(path, name) != value:
            raise ValueError(f'Invalid WLAN property {path!r} {name!r}')

    def handle(path):
        value = prop(path, b'phandle')
        if len(value) != 4 or int.from_bytes(value, 'big') in (0, 0xffffffff):
            raise ValueError(f'Invalid WLAN phandle {path!r}')
        return value

    qmp = b'/soc/power-management@c300000'
    pool = b'/reserved-memory/cnss-wlan-region'
    endpoint = b'/soc/pcie@1c00000/pcie@0/wifi@0'
    rc = b'/soc/pcie@1c00000'
    tlmm = handle(b'/soc/pinctrl@f100000')
    smmu = handle(b'/soc/iommu@15000000')
    check(rc, b'compatible', b'qcom,pcie-sm8550\0')
    check(rc, b'linux,pci-domain', bytes(4))
    check(rc, b'reg-names', b'parf\0dbi\0elbi\0atu\0config\0')
    check(rc, b'reg', struct.pack('>10Q', 0x1c00000, 0x3000, 0x60000000, 0xf1d,
                                  0x60000f20, 0xa8, 0x60001000, 0x1000, 0x60100000, 0x100000))
    check(rc, b'wake-gpios', tlmm + struct.pack('>II', 96, 0))
    check(rc, b'perst-gpios', tlmm + struct.pack('>II', 94, 1))
    check(rc, b'iommu-map', struct.pack('>I4sIII4sII', 0, smmu, 0x1400, 1, 0x100, smmu, 0x1401, 1))
    check(qmp, b'compatible', b'qcom,sm8550-aoss-qmp\0qcom,aoss-qmp\0')
    check(b'/cnss', b'compatible', b'qcom,cnss-kiwi\0')
    check(b'/cnss', b'qcom,wlan', b'')
    check(b'/cnss', b'qcom,same-dt-multi-dev', b'')
    check(b'/cnss', b'supported-ids', struct.pack('>I', 0x1107))
    check(b'/cnss', b'qcom,wlan-rc-num', struct.pack('>I', 0))
    check(b'/cnss', b'power-ctrl-mode', struct.pack('>I', 2))
    check(b'/cnss', b'qcom,wlan-ramdump-dynamic', struct.pack('>I', 0x780000))
    check(b'/cnss', b'qcom,qmp', handle(qmp))
    # Kiwi transfers S2G from RF to BB before applying the BB voltage pairs.
    commands = []
    def voltages(group, rails):
        for rail, up, down in rails:
            for field, value in (('upval', up), ('dwnval', down)):
                commands.append(f'{{class: wlan_pdc, ss: {group}, res: {rail}.v, {field}: {value}}}')

    voltages('rf', [('s4e', 916, 612), ('s4g', 1316, 944), ('s6g', 1864, 1820)])
    commands.extend(['{class: wlan_pdc, ss: rf, res: s2g.m, enable: 0}',
                     '{class: wlan_pdc, ss: rf, res: s2g.v, enable: 0}',
                     '{class: wlan_pdc, ss: bb, res: pdc, enable: 1}'])
    voltages('bb', [('s2g', 976, 512), ('s5g', 940, 420)])
    check(b'/cnss', b'qcom,pdc_init_table', b''.join(x.encode() + b'\0' for x in commands))
    check(b'/cnss', b'qcom,vreg_pdc_map',
          b's4e\0rf\0l15B\0rf\0l3g\0rf\0s4g\0rf\0s6g\0rf\0s2g\0bb\0s5g\0bb\0')
    check(b'/cnss', b'qcom,pmu_vreg_map',
          b'VDD095_MX_PMU\0s2g\0VDD095_PMU\0s5g\0VDD_PMU_AON_I\0s4e\0VDD095_PMU_BT\0s4e\0'
          b'VDD09_PMU_RFA_I\0s4e\0VDD13_PMU_PCIE_I\0s4g\0VDD13_PMU_RFA_I\0s4g\0'
          b'VDD19_PMU_PCIE_I\0s6g\0VDD19_PMU_RFA_I\0s6g\0')
    check(endpoint, b'compatible', b'pci17cb,1107\0')
    check(endpoint, b'memory-region', handle(pool))
    check(pool, b'compatible', b'shared-dma-pool\0')
    check(pool, b'reusable', b'')
    check(pool, b'size', struct.pack('>Q', 32 << 20))
    check(pool, b'alignment', struct.pack('>Q', 4 << 20))
    check(pool, b'alloc-ranges', struct.pack('>QQ', 0, 0xffffffff))


def verify_slotselect(data):
    required = {"boot", "vendor_boot", "init_boot", "system", "vendor", "odm",
                "product", "system_ext", "vendor_dlkm", "system_dlkm", "dtbo"}
    seen = set()
    for line in data.decode().splitlines():
        row = line.partition("#")[0].split()
        if not row:
            continue
        name = row[0].rsplit("/", 1)[-1]
        if name.endswith(("_a", "_b")) and name[:-2] in required:
            raise ValueError(f"Fixed partition slot: {name}")
        if name in required:
            flags = row[4].split(",") if len(row) >= 5 else []
            if "slotselect" not in flags or "slotselect_other" in flags:
                raise ValueError(f"Expected current slot for {name}")
            seen.add(name)
    if required - seen:
        raise ValueError(f"Missing A/B entries: {sorted(required - seen)}")


def check_data_scan(text):
    """Verify the stock OS4 init action without rewriting the overlay."""
    scan = "    restorecon --recursive --skip-ce /data"
    if text.splitlines().count(scan) != 1 or 'vermeer-scan' in text:
        raise ValueError("Unexpected OS4 /data relabel placement")


def verify_chi_selector_binding(kernel):
    # A correct library in EROFS alone does not change the ODM camera pipeline.
    for path in ("/second_stage_resources/vermeer-fstab/mnt", "/odm"):
        if (path + CHI_SELECTOR_PATH).encode() + b"\0" not in kernel:
            raise ValueError(f"Missing 4K HDR10+ selector mount path in kernel: {path}{CHI_SELECTOR_PATH}")
    if bytes.fromhex(CHI_SELECTOR_STOCK_SHA256) not in kernel:
        raise ValueError("Missing 4K HDR10+ stock selector digest in kernel")


def verify_overlay_compat(overlay, out, kernel, vendor_image=None,
                          userdata_fscompress=False, clvk_dir=None, turnip_dir=None):
    if userdata_fscompress and (not vendor_image or overlay != out / "gki-ddk-assets/vendor-overlay.erofs"):
        raise ValueError("fscompress requires a matching vendor image and DDK overlay")
    if overlay == out / "gki-ddk-assets/vendor-overlay.erofs":
        if vendor_image:
            base = read_vendor_file(ASSETS / "vendor-overlay.erofs", "/fstab.qcom").decode()
            stock = read_vendor_file(vendor_image, "/etc/fstab.qcom").decode()
            expected = userdata_policy(base, stock, False, userdata_fscompress)
            actual = read_vendor_file(overlay, "/fstab.qcom").decode()
            if userdata_rows(actual) != userdata_rows(expected):
                raise ValueError("Unexpected second-stage userdata mount policy")
            blank = read_vendor_file(overlay, "/fstab.blank").decode()
            row, = userdata_rows(actual)
            line = " ".join(row)
            if actual.count(line) != 1 or blank != actual.replace(line, line + ",formattable"):
                raise ValueError("Unexpected blank userdata policy")
        backend = kiwi_backend(vendor_image)
        if backend and read_vendor_file(overlay, "/lib64/" + KIWI_HAL) != backend:
            raise ValueError("Kiwi HAL differs from selected ROM")
        snpe = subprocess.check_output(["dump.erofs", "--cat", "--path=/lib64/" + SNPE_LIB, overlay])
        if hashlib.sha256(snpe).hexdigest() != SNPE_FIXED_SHA256:
            raise ValueError("Unexpected Vermeer SNPE runtime library")
        ueventd = read_vendor_file(overlay, "/ueventd.rc").decode().splitlines()
        missing_ueventd = [rule for rule in FASTRPC_CDSP_UEVENTD if rule not in ueventd]
        if missing_ueventd:
            raise ValueError(f"Missing FastRPC CDSP ueventd rule: {missing_ueventd[0]}")
        contexts = read_vendor_file(overlay, "/vendor_file_contexts").decode().splitlines()
        missing_contexts = [rule for rule in FASTRPC_CDSP_FILE_CONTEXTS if rule not in contexts]
        if missing_contexts:
            raise ValueError(f"Missing FastRPC CDSP file_contexts rule: {missing_contexts[0]}")
    props = subprocess.check_output(["dump.erofs", "--cat", "--path=/build.prop", overlay])
    if overlay == out / "gki-ddk-assets/vendor-overlay.erofs":
        for prop in (
            b"vendor.audio.compress_capture.enabled=false",
            b"vendor.audio.compress_capture.aac=false",
            b"vendor.audio.feature.compress_in.enable=false",
            b"vendor.wv.oemcrypto.debug.enable_ce_smmu=false",
        ):
            if props.splitlines().count(prop) != 1:
                raise ValueError(f"Unexpected overlay property: {prop.decode()}")
    if OS402.encode() not in props.splitlines():
        if clvk_dir:
            raise ValueError('clvk requires OS4.0.2.0')
        return
    if vendor_image and overlay == out / "gki-ddk-assets/vendor-overlay.erofs":
        if hashlib.sha256(read_vendor_file(overlay, AOD_SENSOR)).hexdigest() != AOD_FIXED:
            raise ValueError("Unexpected OS4 AOD sensor library")
        if read_vendor_file(overlay, "/vermeer-aod") != (out / "hal/vermeer-aod").read_bytes():
            raise ValueError("Unexpected OS4 AOD client")
        if props.splitlines().count(b"ro.surface_flinger.has_HDR_display=true") != 1:
            raise ValueError("Missing OS4 HDR display declaration")
        for name, (_, digest, _) in PLAYBACK_LIBS.items():
            if hashlib.sha256(read_vendor_file(overlay, "/lib64/" + name)).hexdigest() != digest:
                raise ValueError(f"Unexpected OS4 playback library: {name}")
        video = json.loads(read_vendor_file(overlay, "/video_system_specs.json"))["Video"]
        if (video["OptionalCodecs"] != [DV_DECODER] or video["DolbyVision"]["profiles"] != [5, 8, 9]
                or not video["Features"]["platform_disable_ubwc"]
                or video["Presets"]["enc_linear_color_format"] != 3):
            raise ValueError("Unexpected Kalama playback or recording configuration")
        expected = hdr_playback_codecs(
            read_vendor_file(ASSETS / "vendor-overlay.erofs", "/media_codecs_sw.xml"),
            read_vendor_file(vendor_image, KALAMA_CODECS))
        if read_vendor_file(overlay, "/media_codecs_sw.xml") != expected:
            raise ValueError("Unexpected OS4 HDR playback codec manifest")
        sf = vendor_image.with_name(SF_NAME)
        if sf.exists():
            if (hashlib.sha256(sf.read_bytes()).hexdigest() != SF_STOCK or
                    hashlib.sha256(read_vendor_file(overlay, "/" + SF_NAME)).hexdigest() != SF_PQ):
                raise ValueError("Unexpected OS4 PQ client target library")
        display = read_vendor_file(overlay, "/libnativedisplay.so")
        if hashlib.sha256(display).hexdigest() != NATIVE_DISPLAY_FIXED_SHA256:
            raise ValueError("Unexpected OS4 LegacySurfaceTexture frame history lock")
        egl = read_vendor_file(overlay, "/libEGL.so")
        if hashlib.sha256(egl).hexdigest() != CAMERA_EGL_FIXED_SHA256:
            raise ValueError("Unexpected OS4 camera EGL version override")
        if hashlib.sha256(read_vendor_file(overlay, "/" + MAPPER4_LIB)).hexdigest() != MAPPER4_HDR_SHA256:
            raise ValueError("Unexpected OS4 HDR10+ mapper4 library")
        if hashlib.sha256(read_vendor_file(overlay, "/" + MAPPER5_LIB)).hexdigest() != MAPPER5_HDR_SHA256:
            raise ValueError("Unexpected OS4 HDR10+ mapper5 library")
        if hashlib.sha256(read_vendor_file(overlay, "/composer3-service")).hexdigest() != COMPOSER3_HDR_SHA256:
            raise ValueError("Unexpected OS4 HDR10+ composer3 service")
        if any(line.startswith(b"ro.product.camera.livephoto.support=")
               for line in props.splitlines()):
            raise ValueError("OS4 overlay overrides live photo support")
        if read_vendor_file(overlay, "/os402-minidump.rc") != charger_monitor(
                read_vendor_file(vendor_image, "/etc/init/minidump.rc")):
            raise ValueError("Unexpected OS4 minidump.rc overlay")
        if read_vendor_file(overlay, "/os402-diagcommd.rc") != disable_diagcommd(
                read_vendor_file(vendor_image, DIAGCOMMD_RC_PATH),
                read_vendor_file(vendor_image, "/etc/selinux/vendor_file_contexts").decode(),
                read_vendor_file(vendor_image, "/etc/selinux/vendor_sepolicy.cil").decode()):
            raise ValueError("Unexpected OS4 diagcommd.rc overlay")
        if b"memory.anno_writeback_" in read_vendor_file(overlay, "/hevc-init.rc"):
            raise ValueError("Unexpected OS4 memory.anno_writeback_ write in hevc-init.rc")
        for name, fixer in ((MIUI_EXT_RC, fix_miui_ext_rc), (PERFSERVICE_RC, fix_perfservice_rc)):
            source = vendor_image.with_name(name)
            if source.is_file() and read_vendor_file(overlay, "/" + name) != fixer(source.read_bytes()):
                raise ValueError(f"Unexpected OS4 system_ext {name} overlay")
        cam_rc = vendor_image.with_name(CAMERA_PROVIDER_RC)
        if cam_rc.is_file() and read_vendor_file(overlay, "/" + CAMERA_PROVIDER_RC) != fix_camera_provider_rc(
                cam_rc.read_bytes()):
            raise ValueError(f"Unexpected OS4 odm {CAMERA_PROVIDER_RC} overlay")
        if (vendor_image.parent / 'system-init.rc').is_file():
            init = read_vendor_file(overlay, "/hevc-init.rc")
            check_data_scan(init.decode())
        if read_vendor_file(overlay, "/os402-init.qti.kernel.rc") != boot_modules.kernel_rc(
                read_vendor_file(vendor_image, "/etc/init/hw/init.qti.kernel.rc")):
            raise ValueError("Unexpected OS4 module barrier")
        if read_vendor_file(overlay, "/os402-init.target.rc") != migt_init(
                read_vendor_file(vendor_image, "/etc/init/hw/init.target.rc")):
            raise ValueError("Unexpected OS4 hw/init.target.rc overlay")
        if read_vendor_file(overlay, "/mi_ric.rc") != read_vendor_file(vendor_image, "/etc/init/mi_ric.rc"):
            raise ValueError("OS4 MI_RIC actions differ from the selected ROM")
        policy = read_vendor_file(overlay, "/vendor_sepolicy.cil").decode().splitlines()
        missing_genfs = [rule for rule in (*MAINLINE_SYSFS_GENFSCON, *MI_DISPLAY_SYSFS_GENFSCON)
                         if rule not in policy]
        if missing_genfs:
            raise ValueError(f"Missing OS4 mainline sysfs genfscon rules: {missing_genfs[0]}")
        missing_allow = [rule for rule in OS402_SEPOLICY_ALLOW if rule not in policy]
        if missing_allow:
            raise ValueError(f"Missing OS4 SELinux allow rules: {missing_allow[0]}")
    camx = subprocess.check_output(["dump.erofs", "--cat", "--path=/camxoverridesettings.txt", overlay])
    starts = [line for line in camx.splitlines() if line.startswith(b"numPCRsBeforeStreamOn=")]
    if starts != [b"numPCRsBeforeStreamOn=1"]:
        raise ValueError("Unexpected OS4 CamX stream start settings")
    fusion = [line for line in camx.splitlines() if line.startswith(b"enablePreviewFusion=")]
    if fusion != [b"enablePreviewFusion=TRUE"] or b"multiCameraEnable=TRUE" not in camx.splitlines():
        raise ValueError("Unexpected OS4 CamX preview fusion settings")
    wide = [line for line in camx.splitlines() if line.startswith(b"wideBinningModeSwitchThre=")]
    if wide != [WIDE_FIXED.encode()]:
        raise ValueError("Unexpected OS4 wide sensor thresholds")
    supernight = [line for line in camx.splitlines()
                  if line.startswith(b"MIVISuperNightSupportMask=")]
    if supernight != [SUPERNIGHT_DISABLED.encode()]:
        raise ValueError("Unexpected OS4 MIVI SuperNight mask")
    expected = turnip.GPU_ALLOCATOR_SHA256 if turnip_dir else SECURE_CAM_SHA256
    if hashlib.sha256(read_vendor_file(overlay, "/allocator-service")).hexdigest() != expected:
        raise ValueError("Unexpected OS4 HDR video / secure camera allocator")
    if (not read_vendor_file(overlay, "/" + FACE_SHIM_NAME).startswith(b"\x7fELF") or
            not read_vendor_file(overlay, "/" + FACE_WRAP_NAME).startswith(b"\x7fELF") or
            FACE_WRAP_LINE.encode() not in read_vendor_file(overlay, "/composer.rc").splitlines() or
            FACE_FILE_CONTEXT.encode() not in read_vendor_file(overlay, "/vendor_file_contexts").splitlines()):
        raise ValueError("Missing OS4 secure camera Composer3 wrapper/shim")
    if (any(line.startswith(b"VideoHdrAvailableConfigurationsForFontCamera=")
            for line in camx.splitlines()) or
            b"isFrontVHdrSupported=TRUE" not in camx.splitlines() or
            b"VideoHdrAvailableConfigurations=001:1080P@30|001:1080P@60|001:4K@30|001:4K@24"
            not in camx.splitlines()):
        raise ValueError("Unexpected OS4 HDR video modes")
    camera = subprocess.check_output(["dump.erofs", "--cat", "--path=/camera.xiaomi.so", overlay])
    if hashlib.sha256(camera).hexdigest() != EIS_SHA256:
        raise ValueError("Unexpected OS4 camera HAL for video stabilization")
    streams = stream_input(vendor_image) if vendor_image else None
    if streams is not None:
        config = subprocess.check_output(["dump.erofs", "--cat", "--path=/" + STREAM_CONFIG, overlay])
        if config != use_sat_yuv_hdr(streams):
            raise ValueError("Unexpected OS4 Sat HDR stream configuration")
    qnn = qnn_input(vendor_image) if vendor_image else None
    if qnn is not None:
        binary = subprocess.check_output(["dump.erofs", "--cat", "--path=/lib64/" + QNN_LIB, overlay])
        if binary != fix_hdr_cleanup(qnn):
            raise ValueError("Unexpected OS4 RAW HDR library")
    offline = offlinepostproc_input(vendor_image) if vendor_image else None
    if offline is not None:
        binary = subprocess.check_output(
            ["dump.erofs", "--cat", "--path=/lib64/" + OFFLINEPOSTPROC_LIB, overlay])
        if binary != fix_offlinepostproc_supernight(offline):
            raise ValueError("Unexpected OS4 offlinepostproc plugin")
    selector = chi_selector_input(vendor_image) if vendor_image else None
    if selector is not None:
        verify_chi_selector_binding(kernel)
        binary = read_vendor_file(overlay, CHI_SELECTOR_PATH)
        if binary != patch_chi_selector_hdr(selector):
            raise ValueError("Unexpected OS4 4K HDR10+ chiusecaseselector")
    citsensor = citsensor_impl_input(vendor_image) if vendor_image else None
    if citsensor is not None:
        binary = subprocess.check_output(
            ["dump.erofs", "--cat", "--path=/lib64/" + CITSENSOR_IMPL_LIB, overlay])
        if binary != fix_citsensor_impl(citsensor):
            raise ValueError("Unexpected OS4 citsensorservice impl library")
    for name in (*LIBRARIES, OPENCL_LIB, "libvermeer_qc2.so"):
        binary = subprocess.check_output(["dump.erofs", "--cat", "--path=/lib64/" + name, overlay])
        source = out / "hal"
        if name == OPENCL_LIB and clvk_dir:
            source /= "clvk"
        if binary != (source / name).read_bytes():
            raise ValueError(f"Unexpected OS4 camera adapter: {name}")
    if b"persist.vendor.camera.LDC.debug=192" in props.splitlines():
        raise ValueError("OS4 overlay disables camera lens distortion correction")


def verify_ota_slots(out, boot, vendor, overlay, init_image):
    header, _, _, _, config = unpack(vendor)
    init_header = init_image.read_bytes()[:PAGE]
    for args in (boot[44:1580], init_header[44:1580], header[28:2076], config,
                 (out / ".config").read_bytes()):
        if re.search(rb"androidboot\.slot(?:_suffix)?\s*=", args):
            raise ValueError("Slot must come from the bootloader")

    def read(path):
        return subprocess.check_output(["dump.erofs", "--cat", "--path=/" + path, overlay])

    verify_slotselect(read("fstab.qcom"))
    if (overlay == out / "gki-ddk-assets/vendor-overlay.erofs" and
            read("hevc-init.rc").count(perf_ready_action().encode()) != 1):
        raise ValueError("Expected one guarded Vermeer perf post-boot action")
    rc = read("bt_qti.rc")
    service = b"service vendor.bluetooth-btlinux /vendor/vm-system/vermeer-btlinux"
    if (b"android.hardware.boot@" in rc or b"hardware.mimd@" in rc or
            rc.splitlines().count(service) != 1 or
            not read("vermeer-btlinux").startswith(b"\x7fELF") or
            b"/vendor/vm-system/vermeer-btlinux    u:object_r:hal_bluetooth_btlinux_exec:s0"
            not in read("vendor_file_contexts").splitlines()):
        raise ValueError("Bluetooth overlay must leave IBootControl and MiMD available")


def verify_ota_init(base, result, debug_su=False, vendor_boot=None):
    original, _ = read_init_boot(base)
    entries, _ = read_init_boot(result)
    if b"kernelsu.ko" in original and b"kernelsu.ko" in entries and original[b"kernelsu.ko"].body == entries[b"kernelsu.ko"].body:
        if entries[b"init"].body != original[b"init"].body:
            raise ValueError("Changed existing KernelSU init")
    elif debug_su:
        entries[b"init"] = require_init(entries, b"init.real")
    elif b"kernelsu.ko" in entries or b"init.real" in entries:
        raise ValueError("Unexpected KernelSU wrapper in stock OTA build")
    for key, entry in original.items():
        if key in FIRST_STAGE or key in VENDOR_MODULE_LISTS:
            continue
        if (key not in entries or entries[key].body != entry.body or
                entries[key].fields[1:4] != entry.fields[1:4]):
            raise ValueError(f"Changed OTA init_boot entry: {key!r}")
    for key in VENDOR_MODULE_LISTS:
        if key not in entries or entries[key].body:
            raise ValueError(f"Unexpected stock module list: {key!r}")
    for key in FIRST_STAGE[1:]:
        if key not in entries or b"first_stage_mount" not in entries[key].body:
            raise ValueError(f"Missing first-stage fstab: {key!r}")
        verify_slotselect(entries[key].body)
        required_late = {b"/mnt/vendor/persist", b"/mnt/vendor/qmcs"}
        missing = required_late.copy()
        for line in entries[key].body.splitlines():
            row = line.partition(b"#")[0].split()
            if len(row) != 5:
                continue
            flags = row[4].split(b",")
            if row[1] in required_late:
                if row[1] not in missing:
                    raise ValueError(f"Duplicate OTA mount: {row[1]!r}")
                if b"first_stage_mount" in flags or b"wait" not in flags:
                    raise ValueError(f"Expected second-stage mount for {row[1]!r}")
                missing.remove(row[1])
            if row[1] in (b"/data", b"/metadata", b"/mnt/vendor/qmcs") and b"formattable" in flags:
                raise ValueError(f"Unexpected format permission on {row[1]!r}")
            if b"logical" in flags and not any(f.startswith(b"avb=") for f in flags):
                raise ValueError(f"Missing OTA AVB policy for {row[0]!r}")
        if missing:
            raise ValueError(f"Missing OTA mounts: {sorted(missing)}")
    if entries[FIRST_STAGE[1]].body != entries[FIRST_STAGE[2]].body:
        raise ValueError("Mismatched first-stage fstab copies")
    if vendor_boot and entries[FIRST_STAGE[1]].body != ota_fstab(vendor_boot):
        raise ValueError("First-stage fstab differs from the ROM mount policy")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("dtb", type=Path)
    parser.add_argument("overlay", type=Path)
    parser.add_argument("--base", type=Path)
    parser.add_argument("--stock-init", type=Path)
    parser.add_argument("--vendor-image", type=Path)
    parser.add_argument("--clvk-dir", type=Path)
    parser.add_argument("--turnip-dir", type=Path)
    parser.add_argument("--userdata-fscompress", action="store_true")
    parser.add_argument("--boot-size", type=int, required=True)
    parser.add_argument("--ksu-init", type=Path)
    parser.add_argument("--ksu-module", type=Path)
    parser.add_argument("--symvers", type=Path)
    parser.add_argument("--skip-ksu-symbol-check", action="store_true")
    args = parser.parse_args()
    init_image = args.out / "init_boot.img"
    if args.ksu_init or args.ksu_module or args.symvers:
        if not (args.ksu_init and args.ksu_module and args.symvers):
            parser.error("Debug SU requires ksu-init, ksu-module and symvers")
        init_image = args.out / "init_boot-sukisu.img"
        entries, _ = read_init_boot(init_image)
        release = (args.out / "include/config/kernel.release").read_text().strip()
        original = read_init_boot(args.stock_init)[0] if args.stock_init else {}
        if b"kernelsu.ko" in original and same_ksu_kmi(original[b"kernelsu.ko"].body, release):
            for name in (b"init", b"init.real", b"kernelsu.ko", b"ksu_config"):
                if entries.get(name) != original.get(name):
                    raise ValueError(f"Changed same-KMI file {name!r}")
        elif (require_init(entries, b"init").body != args.ksu_init.read_bytes() or
                entries[b"kernelsu.ko"].body != args.ksu_module.read_bytes()):
            raise ValueError("Unexpected KernelSU payload")
        else:
            # SukiSU is an optional prebuilt LKM. Verify its payload and KMI
            # policy above, while leaving unresolved import/CRC auditing to
            # runtime on the target kernel.
            check_kernelsu(entries, release, args.symvers, skip_symbols=args.skip_ksu_symbol_check)
    boot = (args.out / "boot.img").read_bytes()
    kernel = (args.out / "arch/arm64/boot/Image").read_bytes()
    if (boot[:8] != b"ANDROID!" or struct.unpack_from("<II", boot, 8) != (len(kernel), 0)
            or len(boot) != args.boot_size or len(boot) % PAGE
            or boot.count(0, PAGE + len(kernel)) != len(boot) - PAGE - len(kernel)
            or boot[PAGE:PAGE + len(kernel)] != kernel):
        raise ValueError("Invalid boot size, kernel payload or zero padding")
    dtb, overlay = boot_dtb(args.dtb, bool(args.stock_init)), args.overlay.read_bytes()
    config = read([args.out / ".config"])
    if (config.get("CONFIG_F2FS_FS") != "y" or b"mifs\0" not in kernel or
            b" vermeer_mifs_init_context" not in (args.out / "System.map").read_bytes()):
        raise ValueError("Missing built-in F2FS or Vermeer mifs mount support")
    if args.userdata_fscompress and any(config.get(name) != "y" for name in
                                       ("CONFIG_F2FS_FS_COMPRESSION", "CONFIG_F2FS_FS_LZ4")):
        raise ValueError("fscompress requires built-in F2FS compression and LZ4")
    verify_overlay_capacity(config, len(overlay))
    verify_wlan(dtb, config)
    labels = verify_labels(args.overlay)
    if args.turnip_dir:
        turnip.verify(labels, args.turnip_dir, args.overlay, read_vendor_file)
    clvk.verify(labels, args.clvk_dir, args.overlay, read_vendor_file)
    if args.clvk_dir and read_vendor_file(args.overlay, '/clvk-NOTICE') != (
            args.out / 'hal/clvk/clvk-NOTICE').read_bytes():
        raise ValueError('Unexpected clvk notice')
    verify_overlay_compat(args.overlay, args.out, kernel, args.vendor_image,
                          args.userdata_fscompress, args.clvk_dir, args.turnip_dir)
    if (config.get("CONFIG_LOGO", "n") != "n" or config.get("CONFIG_FONT_8x16") != "y" or
            b"VERMEER   /   KERNEL BOOT LOG\0" not in kernel):
        raise ValueError("Missing Vermeer boot log or unexpected kernel logo")
    reboot = FDT.fdt_path_offset(dtb, b"/reboot-mode")
    length = ctypes.c_int()
    mode = reboot >= 0 and FDT.fdt_getprop(dtb, reboot, b"mode-recovery", ctypes.byref(length))
    if not mode or length.value != 4 or ctypes.string_at(mode, 4) != struct.pack(">I", 1):
        raise ValueError("Invalid recovery reboot mode")
    if b"VERMEER   /   SHUTDOWN LOG\0" not in kernel or b"--wipe_data\0" not in kernel:
        raise ValueError("Missing shutdown log or recovery reset support")
    rtc = FDT.fdt_path_offset(dtb, b"/soc/spmi@c400000/pmic@0/rtc@6100")
    if rtc < 0 or b"qcom,pmk8350-rtc\0" not in kernel:
        raise ValueError("Missing PMK8550 RTC node or built-in driver")
    panel = b"/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_n11_42_02_0a_dsc_cmd"
    node = FDT.fdt_path_offset(dtb, panel)
    if node < 0 or b"msm_drm.dsi_display0\0" not in kernel:
        raise ValueError("Missing Skyward N11 display interface")
    length = ctypes.c_int()
    prop = FDT.fdt_getprop(dtb, node, b"qcom,mdss-dsi-bl-max-level", ctypes.byref(length))
    if not prop or length.value != 4 or ctypes.string_at(prop, 4) != struct.pack(">I", 4095):
        raise ValueError("Invalid N11 backlight range")
    if (dtb in kernel, overlay in kernel) != (not args.base, not args.base):
        raise ValueError("Wrong embedded assets for this boot mode")
    if args.base:
        vendor = (args.out / "vendor_boot.img").read_bytes()
        verify_vendor(args.base.read_bytes(), vendor, dtb, overlay)
    if args.stock_init:
        verify_ota_init(args.stock_init, init_image, bool(args.ksu_init), args.base)
        if args.base:
            if FDT.fdt_path_offset(dtb, b"/firmware/android/fstab") >= 0:
                raise ValueError("DT fstab shadows OTA first-stage mounts")
            if "androidboot.fstab_suffix=" in (args.out / ".config").read_text():
                raise ValueError("OTA fstab suffix must come from ABL")
            verify_ota_slots(args.out, boot, vendor, args.overlay, init_image)
            print("Verified A/B slot selection and Boot Control HAL layout")
        print("Verified OTA init_boot files, first-stage fstab and module lists")
    print("Verified Vermeer boot layout and board assets")


if __name__ == "__main__":
    main()
