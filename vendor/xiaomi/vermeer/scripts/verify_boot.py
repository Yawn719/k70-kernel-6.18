# SPDX-License-Identifier: GPL-2.0-only
"""Round-trip checks for Vermeer boot artifacts, without a connected phone."""
import argparse
import ctypes
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess

from camera_compat import (P010_SHA256, SUPERNIGHT_DISABLED, WIDE_FIXED, EIS_SHA256, LIBRARIES,
                           OFFLINEPOSTPROC_LIB, OPENCL_LIB, OS402, QNN_LIB, SNPE_FIXED_SHA256,
                           SNPE_LIB, fix_hdr_cleanup, fix_offlinepostproc_supernight,
                           offlinepostproc_input, qnn_input, STREAM_CONFIG, stream_input,
                           use_sat_yuv_hdr)
from config import read, verify_overlay_capacity
from hdr_recording import (CHI_SELECTOR_LIB, COMPOSER3_HDR_SHA256, MAPPER4_HDR_SHA256, MAPPER4_LIB,
                           MAPPER5_HDR_SHA256, MAPPER5_LIB, chi_selector_input,
                           patch_chi_selector_hdr)
from overlay import (AOD_FIXED, AOD_SENSOR, CAMERA_EGL_FIXED_SHA256, ASSETS, DV_DECODER, PLAYBACK_LIBS, KALAMA_CODECS, NATIVE_DISPLAY_FIXED_SHA256, charger_monitor,
                     hdr_playback_codecs, migt_init, perf_ready_action, read_vendor_file, SF_NAME, SF_PQ, SF_STOCK)
from pack_vendor_boot import RECOVERY_FILES, ENTRY, FDT, LIMIT, PAGE, PROP, boot_dtb, trees, unpack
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
    for name, source in RECOVERY_FILES.items():
        entry = files[name.encode()]
        if entry.fields[1] != 0o100644 or entry.body != source.read_bytes():
            raise ValueError(f"Wrong Skyward payload: {name}")
    if files[b"vermeer-overlay.erofs"].body != overlay:
        raise ValueError("Wrong vendor overlay")
    for old, new in zip(trees(dtbs), trees(new_dtbs), strict=True):
        length = ctypes.c_int()
        ptr = FDT.fdt_getprop(new, 0, PROP, ctypes.byref(length))
        if not ptr or length.value != len(dtb) or ctypes.string_at(ptr, len(dtb)) != dtb:
            raise ValueError("Wrong board DTB payload")
        buf = ctypes.create_string_buffer(new)
        if FDT.fdt_delprop(buf, 0, PROP) or canonical(buf.raw) != canonical(old):
            raise ValueError("Board tree changed beyond the Vermeer property")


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


def verify_overlay_compat(overlay, out, vendor_image=None):
    if overlay == out / "gki-ddk-assets/vendor-overlay.erofs":
        snpe = subprocess.check_output(["dump.erofs", "--cat", "--path=/lib64/" + SNPE_LIB, overlay])
        if hashlib.sha256(snpe).hexdigest() != SNPE_FIXED_SHA256:
            raise ValueError("Unexpected Vermeer SNPE runtime library")
    props = subprocess.check_output(["dump.erofs", "--cat", "--path=/build.prop", overlay])
    if overlay == out / "gki-ddk-assets/vendor-overlay.erofs":
        for prop in (
            b"vendor.audio.compress_capture.enabled=false",
            b"vendor.audio.compress_capture.aac=false",
            b"vendor.audio.feature.compress_in.enable=false",
        ):
            if props.splitlines().count(prop) != 1:
                raise ValueError(f"Unexpected compress capture property: {prop.decode()}")
    if OS402.encode() not in props.splitlines():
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
        if read_vendor_file(overlay, "/os402-init.target.rc") != migt_init(
                read_vendor_file(vendor_image, "/etc/init/hw/init.target.rc")):
            raise ValueError("Unexpected OS4 hw/init.target.rc overlay")
        if read_vendor_file(overlay, "/mi_ric.rc") != read_vendor_file(vendor_image, "/etc/init/mi_ric.rc"):
            raise ValueError("OS4 MI_RIC actions differ from the selected ROM")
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
    if hashlib.sha256(read_vendor_file(overlay, "/allocator-service")).hexdigest() != P010_SHA256:
        raise ValueError("Unexpected OS4 HDR video allocator")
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
        binary = subprocess.check_output(
            ["dump.erofs", "--cat", "--path=/lib64/" + CHI_SELECTOR_LIB, overlay])
        if binary != patch_chi_selector_hdr(selector):
            raise ValueError("Unexpected OS4 4K HDR10+ chiusecaseselector")
    for name in (*LIBRARIES, OPENCL_LIB, "libvermeer_qc2.so"):
        binary = subprocess.check_output(["dump.erofs", "--cat", "--path=/lib64/" + name, overlay])
        if binary != (out / "hal" / name).read_bytes():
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
    verify_overlay_capacity(config, len(overlay))
    verify_overlay_compat(args.overlay, args.out, args.vendor_image)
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
