# SPDX-License-Identifier: GPL-2.0-only
"""Update the Vermeer EROFS in place in a temporary tree, preserving metadata."""
import argparse
import filecmp
import hashlib
import json
import os
from functools import partial
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import uuid
import xml.etree.ElementTree as ET

import wlan
import clvk
import turnip
import boot_modules
from overlay_labels import labels, verify_labels
from camera_compat import (SUPERNIGHT_DISABLED, SUPERNIGHT_MASK, WIDE_FIXED, WIDE_MODES, allow_hdr_video,
                           LIBRARIES, OFFLINEPOSTPROC_LIB, OPENCL_LIB, OS402, QNN_LIB, SNPE_LIB,
                           disable_snpe_spin, fix_hdr_cleanup, fix_offlinepostproc_supernight,
                           offlinepostproc_input, preserve_video_stabilization, qnn_input,
                           STREAM_CONFIG, stream_input, use_sat_yuv_hdr)
from face_unlock import install_face_unlock, patch_allocator_secure_cam
from hdr_recording import (CHI_SELECTOR_LIB, MAPPER4_LIB, MAPPER5_LIB, chi_selector_input,
                           patch_chi_selector_hdr, patch_composer3_hdr,
                           patch_mapper4_hdr, patch_mapper5_hdr)

BOARD = Path(__file__).resolve().parents[1]
ASSETS = BOARD.parents[2] / "vermeer-assets"
COMPOSER3_SHA256 = "576ea1d57b2bee12dc0613430e56d8a53fbb12036517b71d7b85c3f5d4607049"
DISPLAYFEATURE_SHA256 = "6a03f2c06d4a653a0740f8f240bb90e841a623eb14bb97282a91fec325545cf4"
NATIVE_DISPLAY_SHA256 = "b7ad33342b4e885fa94dd1567e76504ebed9643d42e4ef7ebe9df0d4d4f4d241"
NATIVE_DISPLAY_FIXED_SHA256 = "0e6ed4967f4f9f5e3d19dcbbc37af7a3046d8d7e7d80dd55d07db4cc22ba5d14"
CAMERA_EGL_SHA256 = "bf1c7dc0b54a673ad4fa15dae3c4cb244d5a3ff7c0a3ef58267de05a1508908b"
CAMERA_EGL_FIXED_SHA256 = "4e739cedf2fd0db183e13f4b74cde9049dbf469ecb3d3edcc91f4807c312a3d9"


# Keep in sync with storage.config and the ram15 staging limit in mount.c.
RAM15_SIZE = 64 * 1024 * 1024

SF_NAME = "libsurfaceflinger.so"
SF_STOCK = "ffb46ce362375a795a7960373ce82ed48ef399a36b048c77cc3c3ca28abdfc29"
SF_PQ = "446824eb238589e3575d0bc55128e89d61c546550f8aaedc7feac7f9e5204392"


def pq_code():
    """Assemble for the OS4 RenderSurface and Output entry points."""
    with TemporaryDirectory() as tmp:
        source = BOARD / "scripts/native/pq_target.S"
        subprocess.run(["clang", "--target=aarch64-linux-android", "-c", source,
                        "-o", "pq.o"], cwd=tmp, check=True)
        subprocess.run(["ld.lld", "-Ttext=0xcf0800", "--defsym=set_format=0x5ce428",
                        "--defsym=resume=0x5dd2e0", "-e", "pq_target", "pq.o", "-o", "pq"],
                       cwd=tmp, check=True)
        subprocess.run(["llvm-objcopy", "-O", "binary", "-j", ".text", "pq", "pq.bin"],
                       cwd=tmp, check=True)
        return (Path(tmp) / "pq.bin").read_bytes()


def pq_surfaceflinger(vendor_image):
    """Opt in with the exact system_ext library from the selected ROM."""
    source = vendor_image.with_name(SF_NAME)
    if not source.exists():
        return None
    data = bytearray(source.read_bytes())
    if hashlib.sha256(data).hexdigest() != SF_STOCK:
        raise ValueError("Unexpected OS4 system_ext libsurfaceflinger.so")

    # Extend only the last RX page, past the TLS range and before the RW
    # segment. Preserve the original initialization and virtual displays.
    site, entry = 0x5dd2dc, 0xcf0800
    phdr = 64 + 2 * 56
    code = pq_code()
    if (struct.unpack_from("<IIQ", data, phdr) != (1, 5, 0x37d000)
            or struct.unpack_from("<QQ", data, phdr + 32) != (0x973630, 0x973630)
            or struct.unpack_from("<I", data, site)[0] != 0xd10043a8
            or any(data[0xcf0630:0xcf1000]) or len(code) != 92):
        raise ValueError("Unexpected OS4 Output::pickColorProfile layout")
    size = entry + len(code) - 0x37d000
    struct.pack_into("<QQ", data, phdr + 32, size, size)
    struct.pack_into("<I", data, site, 0x14000000 | ((entry - site) // 4))
    data[entry:entry + len(code)] = code
    if hashlib.sha256(data).hexdigest() != SF_PQ:
        raise ValueError("Unexpected OS4 PQ client target code")
    return data


def split_frame_history_lock(data):
    """Keep ANGLE queuePresent out of the updateTexImage critical section."""
    if hashlib.sha256(data).hexdigest() != NATIVE_DISPLAY_SHA256:
        raise ValueError("Unexpected Route-B libnativedisplay.so")
    # LegacySurfaceTexture inherits ConsumerBase at offset zero. Its listener
    # mutex (+0x30) is released before dispatching callbacks. Unlike the main
    # mutex (+0x80) it is never held across GL calls. Move the entire history
    # and disconnect bookkeeping together. The shared frame number at +0x128
    # is a standalone aligned 64-bit LDR/STR on both paths in this arm64 ELF.
    result = bytearray(data)
    for lock, unlock in (
        (0x1ae28, 0x1afe0),  # onDisconnect
        (0x1b27c, 0x1b2c4),  # addAndGetFrameTimestamps
        (0x1b304, 0x1b4a0),  # updateFrameTimestamps
    ):
        # ADD X0, Xn, #mutex_offset. Preserve X0 (entry) / X19 (exit).
        for site, reg in ((lock, 0), (unlock, 19)):
            add = 0x91000000 | (reg << 5)
            if struct.unpack_from("<I", data, site)[0] != (add | (0x80 << 10)):
                raise ValueError("Unexpected LegacySurfaceTexture mutex address")
            struct.pack_into("<I", result, site, add | (0x30 << 10))
    if hashlib.sha256(result).hexdigest() != NATIVE_DISPLAY_FIXED_SHA256:
        raise ValueError("Unexpected frame history patch output")
    return bytes(result)


def patch_camera_egl_version(data):
    """Report EGL 1.4 only to com.android.camera for LiveShot's RGBA fallback."""
    if hashlib.sha256(data).hexdigest() != CAMERA_EGL_SHA256:
        raise ValueError("Unexpected Route-B libEGL.so")
    # Reuse the existing com.android.camera loader flag at 0x4c0d8 (1 iff
    # libEGL_vermeercamera.so loaded). Keep driver initialization at EGL 1.5
    # and only change eglQueryString(EGL_VERSION) so LiveShotManager avoids
    # YuvEglCore (EGL_YUV_BUFFER_EXT is unsupported on both Mesa and ANGLE).
    cave = 0x39148
    trampoline = (
        0xf0000089,  # adrp x9, 0x4c000
        0x39436129,  # ldrb w9, [x9, #0xd8]
        0x7100053f,  # cmp  w9, #1
        0x54000081,  # b.ne 0x39164
        0xb0fffea0,  # adrp x0, 0xe000
        0x9110d400,  # add  x0, x0, #0x435 ("1.4 Android META-EGL")
        0x17ffb9a5,  # b    0x277f4 (eglQueryStringImpl epilogue)
        0x39442008,  # ldrb w8, [x0, #0x108] (original at 0x2781c)
        0x17ffb9ae,  # b    0x27820
    )
    patch = b"".join(struct.pack("<I", insn) for insn in trampoline)
    ph_off = 64 + 2 * 56
    p_type, p_flags, p_off, p_va, _, p_fsz, p_msz, _ = struct.unpack_from("<IIQQQQQQ", data, ph_off)
    if (p_type, p_flags, p_off, p_va, p_fsz, p_msz) != (1, 5, 0x18000, 0x18000, 0x21147, 0x21147):
        raise ValueError("Unexpected libEGL.so RX segment layout")
    if (struct.unpack_from("<I", data, 0x2781c)[0] != 0x39442008 or
            data[0xe435:0xe44a] != b"1.4 Android META-EGL\x00" or
            data[cave:cave + len(patch)] != b"\x00" * len(patch)):
        raise ValueError("Unexpected libEGL.so eglQueryString layout")
    result = bytearray(data)
    new_sz = (cave + len(patch)) - p_off
    struct.pack_into("<QQ", result, ph_off + 32, new_sz, new_sz)
    struct.pack_into("<I", result, 0x2781c, 0x1400464b)  # b 0x39148
    result[cave:cave + len(patch)] = patch
    if hashlib.sha256(result).hexdigest() != CAMERA_EGL_FIXED_SHA256:
        raise ValueError("Unexpected camera EGL patch output")
    return bytes(result)


def install_prebuilt_service(root, source, target_name, marker, bundled_rel, expected_digest, label):
    # Keep the overlay inode, ownership and security.selinux xattr.
    service = source.read_bytes()
    if (service[:6] != b"\x7fELF\x02\x01" or service[16:20] != b"\x03\0\xb7\0" or
            marker not in service):
        raise ValueError(f"{source}: expected an arm64 Android {label} PIE")
    if source.resolve() == BOARD / bundled_rel:
        digest = hashlib.sha256(service).hexdigest()
        if digest != expected_digest:
            raise ValueError(f"Unexpected bundled {label} digest")
    target = root / target_name
    if not target.is_file() or target.is_symlink():
        raise ValueError(f"Missing {label} service in overlay")
    target.write_bytes(service)


def replace_line(path, old, new, count=-1):
    text = path.read_text()
    if old + "\n" not in text:
        raise ValueError(f"{path}: missing {old!r}")
    path.write_text(text.replace(old + "\n", new + "\n" if new else "", count))


def disable_compress_capture(build_prop):
    # Vermeer 6.18 AudioReach HAL exposes PCM MultiMedia1..6 only (no comprC*
    # nodes). Force clients such as MiuiCamera LiveShot onto PCM AudioRecord +
    # AAC MediaCodec instead of failing createRecord_l(-38) on direct AAC input.
    for key in (
        "vendor.audio.compress_capture.enabled",
        "vendor.audio.compress_capture.aac",
        "vendor.audio.feature.compress_in.enable",
    ):
        replace_line(build_prop, f"{key}=true", f"{key}=false")


def disable_widevine_ce_smmu(build_prop):
    # Mainline 6.18 has no downstream /dev/qce (qcedev-mod_dlkm) node. Without
    # disabling CE SMMU VA mapping, liboemcrypto.so fails cp_qce_open() inside
    # OEMCrypto_Initialize() and forces Widevine down to L3.
    key = "vendor.wv.oemcrypto.debug.enable_ce_smmu"
    text = build_prop.read_text()
    lines = text.splitlines()
    existing = [line for line in lines if line.startswith(key + "=")]
    if not existing:
        build_prop.write_text(text.rstrip("\n") + f"\n{key}=false\n")
    elif existing == [f"{key}=true"]:
        replace_line(build_prop, f"{key}=true", f"{key}=false")
    elif existing != [f"{key}=false"]:
        raise ValueError(f"{build_prop}: unexpected {key} entries: {existing!r}")


def placement_action():
    # Seed only the three Kalama defaults at boot, even if post-boot
    # cannot read WALT sysctls. Later Power HAL changes remain effective.
    return """on boot && property:ro.product.device=vermeer && property:ro.board.platform=kalama && property:ro.vendor.build.version.incremental=OS4.0.2.0.XNKCNXM
    write /dev/cpuset/background/cpus 0-2
    write /dev/cpuset/system-background/cpus 0-3
    write /dev/cpuset/foreground/boost/cpus 4-7
"""


def perf_ready_action():
    # Retain the fallback if kernel-post-boot exits before setting the property.
    # System init can observe the private service state. Wait for both the
    # oneshot and Android, and preserve any explicit vendor decision.
    return ("on property:init.svc.kernel-post-boot=stopped"
            " && property:sys.boot_completed=1"
            " && property:ro.product.device=vermeer"
            " && property:ro.board.platform=kalama"
            " && property:ro.build.version.incremental=OS4.0.2.0.XNKCNXM"
            " && property:ro.vendor.build.version.incremental=OS4.0.2.0.XNKCNXM\n"
            "    setprop vendor.post_boot.parsed ${vendor.post_boot.parsed:-1}\n")


def boot_dexopt_actions():
    # Configure ART before zygote. PackageManager owns boot reason detection,
    # cache validity and Xiaomi's boot progress callbacks. Never start a second
    # dexopt job from init while PackageManager is still scanning packages.
    target = ("on init && property:ro.product.device=vermeer"
              " && property:ro.board.platform=kalama"
              " && property:ro.build.version.incremental=OS4.0.2.0.XNKCNXM"
              " && property:ro.vendor.build.version.incremental=OS4.0.2.0.XNKCNXM")
    # OS4 defaults to four concurrent boot jobs with six threads per compiler.
    # Keep OTA's verify filter: Miui ART upgrades selected packages itself.
    return f"""{target} && property:pm.dexopt.first-boot=verify
    setprop pm.dexopt.first-boot.concurrency ${{pm.dexopt.first-boot.concurrency:-2}}
    setprop pm.dexopt.first-boot speed-profile

{target} && property:pm.dexopt.boot-after-ota=verify && property:pm.dexopt.boot-after-ota.concurrency=4
    setprop pm.dexopt.boot-after-ota.concurrency 2
"""


def renderengine_actions():
    # init runs matching actions in file order. OS4.0.2's automatic selector
    # checks the Graphite opt-in only when no specific Skia backend is forced.
    stack = ("property:ro.hardware.egl=angle && "
             "property:ro.hardware.vulkan=freedreno && property:ro.hwui.use_vulkan=true")
    os402 = (" && property:ro.build.version.incremental=OS4.0.2.0.XNKCNXM"
             " && property:ro.vendor.build.version.incremental=OS4.0.2.0.XNKCNXM")
    # Test the opt-in on the next event so a rejected or disabled property
    # falls back to Ganesh Vulkan instead of allowing GL texture priming.
    return f"""on early-init && {stack}{os402}
    setprop debug.renderengine.graphite_desktop_optin ${{debug.renderengine.graphite_desktop_optin:-true}}

on init && {stack}{os402} && property:debug.renderengine.graphite_desktop_optin=true
    setprop debug.renderengine.backend ${{debug.renderengine.backend:-default}}

on init && {stack}
    setprop debug.renderengine.backend ${{debug.renderengine.backend:-skiavkthreaded}}
"""


def graphics_tail(tail):
    # Leave LDC selection to the camera plugin. Do not overwrite persisted settings.
    # Preserve stock SurfaceFlinger pacing with the Turnip renderer.
    # Leave LiveShot enablement to the ROM and MiuiCamera defaults.
    return "".join(line for line in tail.splitlines(keepends=True) if not line.startswith((
        "# Bypass libalAILDC.so ", "persist.vendor.camera.LDC.debug=",
        "debug.sf.disable_backpressure=",
        "# Disable MIUI LiveShot ", "ro.product.camera.livephoto.support=",
    )))


def place_composer(text):
    # Route-B handles every client-composed frame. Keep it out of the 0-3
    # system-background mask without pinning its Binder threads to big CPUs.
    service, sep, rest = text.partition("\n\n")
    old = "    writepid /dev/cpuset/system-background/tasks"
    if (not service.startswith("service vendor.qti.hardware.display.composer ") or
            service.splitlines().count(old) != 1):
        raise ValueError("Unexpected Composer3 cpuset declaration")
    return service.replace(old, "    writepid /dev/cpuset/foreground/tasks") + sep + rest


def restore_ric(root, read):
    rc = read("/etc/init/mi_ric.rc")
    for action in (b"mi_ric_run_nonresident /vendor/bin/MI_RIC -r 1",
                   b"mi_ric_upload /vendor/bin/MI_RIC -u"):
        if b"service " + action not in rc.splitlines():
            raise ValueError("Missing OS4 MI_RIC service")
    (root / "mi_ric.rc").write_bytes(rc)


def charger_monitor(rc):
    # Keep the explicit charger trigger and the stock service domain.
    entry = b"service poweroffm64 /vendor/bin/poweroffm64\n    class late_start\n"
    if rc.count(entry) != 1 or b"on charger\n  start poweroffm64\n" not in rc:
        raise ValueError("Unexpected OS4 poweroff monitor configuration")
    return rc.replace(entry, entry + b"    disabled\n")


def migt_init(rc):
    # ueventd already labels the misc device. vendor_init cannot getattr it.
    line = b"    restorecon /dev/migt\n"
    if rc.count(line) != 1 or b"    chmod 0666 /dev/migt\n" + line not in rc:
        raise ValueError("Unexpected OS4 MIGT device setup")
    # Charger init supplies the very firmware that vendor.modprobe awaits.
    mount = b"    mount_all /vendor/etc/charger_fw_fstab.qti --early\n"
    barrier = boot_modules.WAIT + mount
    if rc.count(barrier) != 1 or rc.count(boot_modules.WAIT) != 1:
        raise ValueError("Unexpected charger module barrier")
    return rc.replace(line, b"").replace(barrier, mount + boot_modules.EXEC)


def os402_properties(template, props):
    base, marker, tail = template.partition("# Vermeer 6.18 Route-B Graphics Stack")
    if not marker:
        raise ValueError("Missing Vermeer property overrides")
    keys = {
        "ro.hwui.use_vulkan",
        "ro.surface_flinger.protected_contents", "ro.hardware.vulkan", "ro.hardware.egl",
        "ro.gfx.driver.1", "graphics.gpu.profiler.support",
        "debug.sf.disable_client_composition_cache",
    }
    overrides = {line.partition("=")[0]: line for line in base.splitlines()
                 if line.partition("=")[0] in keys}
    overrides["ro.surface_flinger.protected_contents"] = (
        "ro.surface_flinger.protected_contents=true"
    )
    lines = props.splitlines()
    # Keep the ROM HDR declaration independent of protected composition.
    for key in keys | {"ro.surface_flinger.has_HDR_display"}:
        if sum(line.startswith(key + "=") for line in lines) != 1:
            raise ValueError(f"Unexpected OS4 property {key}")
    return ("\n".join(overrides.get(line.partition("=")[0], line)
                       for line in lines) + "\n\n" + marker + graphics_tail(tail))


MAINLINE_SYSFS_GENFSCON = (
    # Mainline 6.18 UCSI power_supply path differs from downstream pmic_glink.
    '(genfscon sysfs "/devices/platform/pmic-glink/pmic_glink.ucsi.0/power_supply/'
    'ucsi-source-psy-pmic_glink.ucsi.01" (u object_r vendor_sysfs_usb_supply ((s0) (s0))))',
    # Mainline 6.18 wakeup sysfs paths corresponding to stock vendor_sepolicy.cil entries
    # (plus the board display node carrying the vermeer-aod wakeup source).
    '(genfscon sysfs "/devices/platform/pmic-glink/pmic_glink.ucsi.0/power_supply/'
    'ucsi-source-psy-pmic_glink.ucsi.01/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/pmic-glink/pmic_glink.ucsi.0/wakeup" '
    '(u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/pmic-glink/pmic_glink.power-supply.0/wakeup" '
    '(u object_r sysfs_wakeup ((s0) (s0))))',
    # Override stock 0:0:0:0 sysfs_memory prefix so sda block/partition nodes (e.g. uevent)
    # get standard AOSP sysfs_devices_block labeling instead of blocking vold.
    '(genfscon sysfs "/devices/platform/soc/1d84000.ufshc/host0/target0:0:0/0:0:0:0/block" '
    '(u object_r sysfs_devices_block ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/cnss/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/fingerprint_goodix/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/gpio-keys/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/smp2p-adsp/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/smp2p-sleepstate/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/soc/1c00000.pcie/pci0000:00/0000:00:00.0/'
    '0000:01:00.0/mhi0/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/soc/1c00000.pcie/pci0000:00/0000:00:00.0/'
    '0000:01:00.0/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/soc/32300000.remoteproc/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/soc/6800000.remoteproc/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/soc/a600000.dwc3/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/soc/ac0000.geniqup/a80000.i2c/i2c-2/'
    '2-0028/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/soc/ac0000.geniqup/a90000.spi/spi_master/'
    'spi1/spi1.0/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/soc/ae00000.display-subsystem/ae94000.dsi/'
    'ae94000.dsi.0/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/soc/c400000.spmi/spmi-0/0-00/'
    'c400000.spmi:pmic@0:pon@1300/c400000.spmi:pmic@0:pon@1300:pwrkey/wakeup" '
    '(u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/soc/c400000.spmi/spmi-0/0-00/'
    'c400000.spmi:pmic@0:rtc@6100/rtc/rtc0/alarmtimer.0.auto/wakeup" '
    '(u object_r sysfs_wakeup ((s0) (s0))))',
    '(genfscon sysfs "/devices/platform/soc/c400000.spmi/spmi-0/0-00/'
    'c400000.spmi:pmic@0:rtc@6100/wakeup" (u object_r sysfs_wakeup ((s0) (s0))))',
)


def apply_mainline_sysfs_genfscon(policy_text):
    existing = set(policy_text.splitlines())
    missing = [rule for rule in MAINLINE_SYSFS_GENFSCON if rule not in existing]
    if not missing:
        return policy_text
    return policy_text.rstrip() + "\n\n; Mainline 6.18 power_supply, wakeup, and UFS block sysfs labels\n" + "\n".join(missing) + "\n"


MI_DISPLAY_SYSFS_GENFSCON = (
    '(genfscon sysfs "/devices/virtual/mi_display/disp_feature/disp-DSI-0/dynamic_fps" '
    '(u object_r vendor_sysfs_displayfeature ((s0) (s0))))',
    '(genfscon sysfs "/devices/virtual/mi_display/disp_feature/disp-DSI-0/max_brightness_clone" '
    '(u object_r vendor_sysfs_displayfeature ((s0) (s0))))',
)


def apply_mi_display_genfscon(policy_text):
    existing = set(policy_text.splitlines())
    missing = [rule for rule in MI_DISPLAY_SYSFS_GENFSCON if rule not in existing]
    if not missing:
        return policy_text
    return policy_text.rstrip() + "\n" + "\n".join(missing) + "\n"


OS402_SEPOLICY_ALLOW = (
    # Stock OS4.0.2.0 mi_thermald opens /sys/class/mi_display/disp-DSI-0/brightness_clone
    # with fopen(..., "r"), but vendor_sepolicy.cil omits vendor_sysfs_displayfeature.
    '(allow mi_thermald vendor_sysfs_displayfeature (dir (search)))',
    '(allow mi_thermald vendor_sysfs_displayfeature (file (read getattr open)))',
    # Allow vold metadata-only stat on /dev/block/platform/soc/1d84000.ufshc/by-name/persist.
    '(allow vold_33_0 vendor_persist_block_device (blk_file (getattr)))',
    # Preserve stock sysfs_memory access for init.qcom.rc (discard_max_bytes) and
    # swapboost_native after relabeling .../0:0:0:0/block to sysfs_devices_block.
    '(allow init_33_0 sysfs_devices_block_33_0 (file (write)))',
    '(allow swapboost_native sysfs_devices_block_33_0 (dir (search)))',
    '(allow swapboost_native sysfs_devices_block_33_0 (file (read getattr open)))',
)


def apply_os402_sepolicy_allow(policy_text):
    existing = set(policy_text.splitlines())
    missing = [rule for rule in OS402_SEPOLICY_ALLOW if rule not in existing]
    if not missing:
        return policy_text
    return policy_text.rstrip() + "\n\n; OS4.0.2.0 minimal read-only/metadata SELinux fixes\n" + "\n".join(missing) + "\n"


# Match stock OS4.0.2.0 ueventd.rc and vendor_file_contexts conventions for
# /dev/adsprpc-smd (non-secure) and /dev/adsprpc-smd-secure (secure).
FASTRPC_CDSP_UEVENTD = (
    "/dev/fastrpc-cdsp          0664   system     system",
    "/dev/fastrpc-cdsp-secure   0644   system     system",
)
FASTRPC_CDSP_FILE_CONTEXTS = (
    "/dev/fastrpc-cdsp                                       u:object_r:vendor_qdsp_device:s0",
    "/dev/fastrpc-cdsp-secure                                u:object_r:vendor_xdsp_device:s0",
)


def append_device_rules(text, rules, header=None):
    existing = {}
    for line in text.splitlines():
        fields = line.partition("#")[0].split()
        if fields:
            existing.setdefault(fields[0], []).append(fields)
    missing = []
    for rule in rules:
        fields = rule.split()
        matches = existing.get(fields[0])
        if matches is None:
            missing.append(rule)
        elif matches != [fields]:
            raise ValueError(f"Conflicting device rule for {fields[0]}: {matches}")
    if not missing:
        return text
    block = (header + "\n" if header else "") + "\n".join(missing) + "\n"
    return text.rstrip("\n") + "\n\n" + block


ANNO_WRITEBACK_BLOCK = (
    "# MIUI ADD: Performance_MemoryEnhance\n"
    "on property:sys.boot_completed=1\n"
    "    write /dev/memcg/freeze-app/memory.anno_writeback_enable 1\n"
    "    write /dev/memcg/protected-app/memory.anno_writeback_protected 1\n"
    "    write /dev/memcg/protected-app/memory.anno_writeback_control 1\n"
    "# END Performance_MemoryEnhance\n"
)

DIAGCOMMD_RC_PATH = "/etc/init/diagcommd.rc"
DIAGCOMMD_RC_SHA256 = "7727fede082e735b7357c525ecbab1771ec8d55879b8e81a2386910b66297a06"
DIAGCOMMD_DISABLED_RC = (
    b"# Disabled on OS4.0.2.0: /vendor/bin/diagcommd lacks a file_contexts label\n"
    b"# and SELinux domain transition in stock vendor policy.\n"
)

MIUI_EXT_RC = "init.miui.ext.rc"
MIUI_EXT_RC_SHA256 = "e64239a6c59dae66b90a73d12acc942d0b8547977ed3109ef50761adbc933f71"
MIUI_EXT_RC_SIZE = 20716
MIUI_POST_BOOT_BLOCK = (
    b"on property:sys.boot_completed=1\n"
    b"    start miui-post-boot\n\n"
)

PERFSERVICE_RC = "perfservice.rc"
PERFSERVICE_RC_SHA256 = "58b56ede847e23afa20e0970ff421f1ab729cfccfd99b01619a58f4e4ae9f1a8"
PERFSERVICE_RC_SIZE = 525
PERFSERVICE_SWAP_BLOCK = (
    b"on property:ro.vendor.qti.per_boot_created=1\n"
    b"    # Run swapon command to enable zram\n"
    b"    swapon_all /vendor/etc/fstab.default\n\n"
)

CAMERA_PROVIDER_RC = "vendor.qti.camera.provider-service_64.rc"
CAMERA_PROVIDER_RC_SHA256 = "b4bb019f4b3344ef40369df2299360004b5c783316ec82ec7e1763876de73519"
CAMERA_PROVIDER_RC_SIZE = 1013
CAMERA_PROVIDER_ANCHOR = b"    user cameraserver\n"
CAMERA_PROVIDER_HEAP_LINE = b"    setenv ADSP_LISTENER_HEAP_ID 25\n"

CITSENSOR_IMPL_LIB = "vendor.xiaomi.sensor.citsensorservice@2.0-impl.so"
CITSENSOR_IMPL_ODM_PATH = "/lib64/hw/" + CITSENSOR_IMPL_LIB
CITSENSOR_IMPL_SIZE = 1055608
CITSENSOR_IMPL_SHA256 = "e24098dba80844d001b8e338db9d822ad984302baff2a1999dfe65ef35597292"
CITSENSOR_IMPL_FIXED_SHA256 = "7c0a89135abb629d90c04a22b82fbd4022a68dc03024aff3f1393b02bbaaf90d"
CITSENSOR_IMPL_SITE = 0xf2f80
CITSENSOR_IMPL_OLD_INSN = 0x34000768  # cbz w8, 0xf306c
CITSENSOR_IMPL_NEW_INSN = 0x1400003b  # b   0xf306c


def strip_anno_writeback(text):
    """Drop Xiaomi 5.15 memcg anno_writeback writes absent from ACK 6.18."""
    if ANNO_WRITEBACK_BLOCK not in text:
        raise ValueError("Missing OS4 memcg anno_writeback block")
    result = text.replace(ANNO_WRITEBACK_BLOCK + "\n", "", 1)
    if result == text:
        result = text.replace(ANNO_WRITEBACK_BLOCK, "", 1)
    if "memory.anno_writeback_" in result:
        raise ValueError("Unexpected extra memory.anno_writeback_ write")
    return result


def disable_diagcommd(rc, file_contexts, policy):
    """Disable unlabeled OS4.0.2.0 diagcommd without relaxing SELinux."""
    if hashlib.sha256(rc).hexdigest() != DIAGCOMMD_RC_SHA256:
        raise ValueError("Unexpected OS4 diagcommd.rc")
    if ("/vendor/bin/diagcommd" in file_contexts or
            "typetransition init_33_0 vendor_diag_exec" in policy):
        raise ValueError("OS4 vendor policy unexpectedly defines diagcommd transition")
    return DIAGCOMMD_DISABLED_RC


def fix_miui_ext_rc(data):
    """Remove the dead start miui-post-boot trigger from OS4.0.2.0 system_ext."""
    if len(data) != MIUI_EXT_RC_SIZE or hashlib.sha256(data).hexdigest() != MIUI_EXT_RC_SHA256:
        raise ValueError("Unexpected OS4 system_ext init.miui.ext.rc")
    if data.count(MIUI_POST_BOOT_BLOCK) != 1:
        raise ValueError("Unexpected OS4 miui-post-boot trigger")
    result = data.replace(MIUI_POST_BOOT_BLOCK, b"", 1)
    if b"miui-post-boot" in result:
        raise ValueError("Unexpected extra miui-post-boot reference")
    return result


def fix_perfservice_rc(data):
    """Drop the nonexistent /vendor/etc/fstab.default swapon_all trigger."""
    if (len(data) != PERFSERVICE_RC_SIZE or
            hashlib.sha256(data).hexdigest() != PERFSERVICE_RC_SHA256):
        raise ValueError("Unexpected OS4 system_ext perfservice.rc")
    if data.count(PERFSERVICE_SWAP_BLOCK) != 1:
        raise ValueError("Unexpected OS4 perfservice swapon_all trigger")
    result = data.replace(PERFSERVICE_SWAP_BLOCK, b"", 1)
    if b"fstab.default" in result or b"swapon_all" in result:
        raise ValueError("Unexpected extra perfservice fstab.default reference")
    return result


def fix_camera_provider_rc(data):
    """Route ADSP FastRPC listener buffers through the system dma-buf heap."""
    if (len(data) != CAMERA_PROVIDER_RC_SIZE or
            hashlib.sha256(data).hexdigest() != CAMERA_PROVIDER_RC_SHA256):
        raise ValueError("Unexpected OS4 odm vendor.qti.camera.provider-service_64.rc")
    if b"ADSP_LISTENER_HEAP_ID" in data:
        raise ValueError("Unexpected existing ADSP_LISTENER_HEAP_ID override")
    if data.count(CAMERA_PROVIDER_ANCHOR) != 1:
        raise ValueError("Unexpected camera provider user line")
    return data.replace(
        CAMERA_PROVIDER_ANCHOR,
        CAMERA_PROVIDER_ANCHOR + CAMERA_PROVIDER_HEAP_LINE,
        1,
    )


def citsensor_impl_input(vendor_image):
    cached = vendor_image.with_name(CITSENSOR_IMPL_LIB)
    if cached.is_file():
        return cached.read_bytes()
    odm = vendor_image.with_name("odm.img")
    if odm.is_file():
        return subprocess.check_output(
            ["dump.erofs", "--cat", "--path=" + CITSENSOR_IMPL_ODM_PATH, odm])
    return None


def fix_citsensor_impl(data):
    """Skip CWB framebuffer init when Route-B lacks display.qservice."""
    if (len(data) != CITSENSOR_IMPL_SIZE or
            hashlib.sha256(data).hexdigest() != CITSENSOR_IMPL_SHA256):
        raise ValueError("Unexpected OS4 odm " + CITSENSOR_IMPL_LIB)
    if struct.unpack_from("<I", data, CITSENSOR_IMPL_SITE)[0] != CITSENSOR_IMPL_OLD_INSN:
        raise ValueError("Unexpected frameBufferManager::Init branch instruction")
    result = bytearray(data)
    struct.pack_into("<I", result, CITSENSOR_IMPL_SITE, CITSENSOR_IMPL_NEW_INSN)
    if hashlib.sha256(result).hexdigest() != CITSENSOR_IMPL_FIXED_SHA256:
        raise ValueError("Unexpected citsensorservice patch output")
    return bytes(result)


def configure_os402(root, read, props):
    restore_ric(root, read)
    target = root / "os402-init.qti.kernel.rc"
    subprocess.run(["cp", "-a", root / "mi_ric.rc", target], check=True)
    target.write_bytes(boot_modules.kernel_rc(read("/etc/init/hw/init.qti.kernel.rc")))
    target = root / "os402-init.target.rc"
    subprocess.run(["cp", "-a", root / "mi_ric.rc", target], check=True)
    target.write_bytes(migt_init(read("/etc/init/hw/init.target.rc")))
    target = root / "os402-minidump.rc"
    subprocess.run(["cp", "-a", root / "mi_ric.rc", target], check=True)
    target.write_bytes(charger_monitor(read("/etc/init/minidump.rc")))
    stock_fc = read("/etc/selinux/vendor_file_contexts").decode()
    stock_cil = read("/etc/selinux/vendor_sepolicy.cil").decode()
    target = root / "os402-diagcommd.rc"
    subprocess.run(["cp", "-a", root / "mi_ric.rc", target], check=True)
    target.write_bytes(disable_diagcommd(read(DIAGCOMMD_RC_PATH), stock_fc, stock_cil))
    os.chown(target, 0, 0)
    target.chmod(0o644)
    # Keep the official fingerprint, patch level, radio and recovery properties.
    # Only transplant the Vermeer graphics overrides and board-specific tail.
    target = root / "build.prop"
    target.write_text(os402_properties(target.read_text(), props))

    # Use the ROM's type declarations and versioned attributes. Reuse only
    # the board rules from the bundled overlay, not its OS3 platform policy.
    policy = root / "vendor_sepolicy.cil"
    base = policy.read_text()
    board_rules = base[base.index("; Link lifecycle, address assignment"):]
    policy.write_text(apply_os402_sepolicy_allow(apply_mi_display_genfscon(
        apply_mainline_sysfs_genfscon(stock_cil + "\n" + board_rules))))

    for name, marker in (("vendor_file_contexts", "# Vermeer 6.18 Route-B Graphics Stack"),
                         ("vendor_service_contexts", "# Vermeer 6.18 Route-B AIMapper")):
        target = root / name
        base = target.read_text()
        extra = base[base.index(marker):]
        stock = stock_fc if name == "vendor_file_contexts" else read("/etc/selinux/" + name).decode()
        if name == "vendor_file_contexts":
            render = "/dev/dri/renderD128 "
            stock = "\n".join(line for line in stock.splitlines() if not line.startswith(render))
            extra += "\n".join(line for line in base.splitlines() if line.startswith(
                (render, "/sys/devices/platform/soc/6800000.remoteproc/"))) + "\n"
        target.write_text(stock.rstrip() + "\n\n" + extra)


def read_vendor_file(image, path):
    return subprocess.check_output(["dump.erofs", "--cat", "--path=" + path, image])


# The legacy callback table is private to the ROM's HIDL service. Only
# package the byte-identical pair whose arm64 table size was checked.
KIWI_HAL = "libwifi-kiwi.so"
KIWI_HAL_SHA = "d5e848f645b9212d5f2533c63996dd7d6c03ee5360b6ed91759b27d69df04a61"
KIWI_SERVICE_SHA = "a7400d3cc34b8f61af111e125677fc34de59b079c78983b7acc7668419053f8c"


def kiwi_backend(image):
    if not image:
        return None
    try:
        service = read_vendor_file(image, "/bin/hw/android.hardware.wifi@1.0-service")
        if hashlib.sha256(service).hexdigest() != KIWI_SERVICE_SHA:
            return None
        library = read_vendor_file(image, "/lib64/libwifi-hal.so")
    except subprocess.CalledProcessError:
        return None
    return library if hashlib.sha256(library).hexdigest() == KIWI_HAL_SHA else None


def preserve_boot_control(root, image):
    # Keep Bluetooth off the Boot HAL path even with the bundled vendor files.
    boot = "android.hardware.boot@1.2-service"
    mimd = "vendor.xiaomi.hardware.mimd@2.0-service"
    if image:
        read = partial(read_vendor_file, image)
        for name in (boot, mimd):
            if (not read("/bin/hw/" + name).startswith(b"\x7fELF") or
                    ("/vendor/bin/hw/" + name).encode() not in read("/etc/init/" + name + ".rc")):
                raise ValueError(f"Missing vendor service {name}")
        if b"@1.2::IBootControl/default" not in read("/etc/vintf/manifest/android.hardware.boot@1.2.xml"):
            raise ValueError("Missing stock IBootControl declaration")
    prefix = "service vendor.bluetooth-btlinux /vendor/bin/hw/"
    # The overlay is already mounted here for the graphics and audio libraries.
    replace_line(root / "bt_qti.rc", prefix + boot,
                 "service vendor.bluetooth-btlinux /vendor/vm-system/vermeer-btlinux")
    binary = root / "vermeer-btlinux-service"
    if image and os.getxattr(binary, "security.selinux").rstrip(b"\0") != (
            b"u:object_r:hal_bluetooth_btlinux_exec:s0"):
        raise ValueError("Unexpected Bluetooth executable label")
    binary.rename(root / "vermeer-btlinux")


KALAMA_CODECS = "/etc/media_codecs_kalama_vendor.xml"


DV_DECODER = "c2.qti.dv.decoder"

# OS4.0.2.0 Kalama QC2. Each tuple pins both the ROM library and its output.
# In the no-KGSL path select Venus NV12 (0x7fa30c04) instead of YV12.
# Leave GPU detection, UBWC and the driver-side P010 format alone.
PLAYBACK_LIBS = {
    # Reuse the onGetReconfigInfo debug guard. Only for Venus NV12
    # output, select RGBA8888 for linear Venus NV12 input or retain the
    # P010 -> RGBA1010102 path. Leave the decoder's own buffers unchanged.
    "libqcodec2_imgtxrfilter.so": (
        "d55985cbb80298a726d32629ba5ceb288e7f00f985b01ecb71e0b49ac94e4cf0",
        "f2f3600295fac2e972326d2013a7910b588cb73a96f4817c86ff5f8dd7de57c9",
        ((0x1b7ac, 0xb0000168, 0x52818089),  # mov w9, #0xc04
         (0x1b7b4, 0xf941dd08, 0x72aff469),  # movk w9, #0x7fa3, lsl #16
         (0x1b7c0, 0xb9400108, 0x6b0902df),  # cmp w22, w9
         (0x1b7c4, 0x53187d09, 0x54000101),  # b.ne 1b7e4
         (0x1b7c8, 0x7100013f, 0x6b09001f),  # cmp w0, w9
         (0x1b7cc, 0x53186109, 0x52800028),  # mov w8, #1
         (0x1b7d0, 0x1a9f17ea, 0x1a960116),  # csel w22, w8, w22, eq
         (0x1b7d4, 0x1a8903e9, 0x7100d81f),  # cmp w0, #54
         (0x1b7d8, 0x2a0a0129, 0x52800568),  # mov w8, #43
         (0x1b7dc, 0x34000049, 0x1a960116),  # csel w22, w8, w22, eq
         (0x1b7e0, 0x37000668, 0xb9001ab6))),  # str w22, [x21, #24]
    "libqcodec2_v4l2codec.so": (
        "440e2f2593d8cf62eb6af58d9ef5b356c8d42873d773aa285385cef3a0b50539",
        "6c2fe67f87807f8596aeb9cd162cc926bdae8d57a4056ccd9590b88e54a0f3c9",
        # Register only c2.qti.dv.decoder with the HEVC pipeline flags
        # (w26 = 2). Bit 0x200 excludes the image transform filter.
        # Keep the secure entry and DV encoder flags unchanged.
        ((0x6e400, 0xb90be3f5, 0xb90be3fa),
         (0x132280, 0x528acb29, 0x52818089), (0x132288, 0x72a64629, 0x72aff469))),
}


def playback_library(name, data):
    original, expected, changes = PLAYBACK_LIBS[name]
    if hashlib.sha256(data).hexdigest() != original:
        raise ValueError(f"Unexpected Kalama input: {name}")
    result = bytearray(data)
    for offset, old, new in changes:
        if struct.unpack_from("<I", data, offset)[0] != old:
            raise ValueError(f"Unexpected instruction in {name}")
        struct.pack_into("<I", result, offset, new)
    if hashlib.sha256(result).hexdigest() != expected:
        raise ValueError(f"Unexpected Kalama output: {name}")
    return bytes(result)


def playback_specs(text):
    # Use Kalama's optional DV decoder. Dolby OTT requires GL_EXT_YUV_target
    # for its output shader, which the board's ANGLE backend cannot compile.
    video = json.loads("\n".join(line.split("//", 1)[0] for line in text.splitlines()))["Video"]
    if video.get("OptionalCodecs") != [] or "DolbyVision" in video:
        raise ValueError("Unexpected Kalama optional codecs")
    video["DolbyVision"] = {"profiles": [5, 8, 9], "max_main_tier_level": 9,
                            "max_high_tier_level": 9}
    video["OptionalCodecs"].append(DV_DECODER)
    return json.dumps({"Video": video}, indent=4) + "\n"


def hdr_playback_codecs(base, vendor):
    """Restore ordinary Gallery playback without changing secure or encoder paths."""
    codecs = ET.fromstring(base)
    parser = ET.XMLParser(target=ET.TreeBuilder(insert_comments=True))
    stock = ET.fromstring(vendor, parser=parser)
    if (codecs.tag != "MediaCodecs" or codecs.find("Decoders") is not None or
            len(codecs.findall("Encoders")) != 1 or stock.tag != "MediaCodecs"):
        raise ValueError("Unexpected Kalama codec manifest")

    decoders = ET.Element("Decoders")
    # The vendor ships the optional QTI pair as an XML comment. Select
    # only its ordinary decoder, never the secure sibling or Dolby GL store.
    for group in stock.findall("Decoders"):
        for child in list(group):
            if child.tag is ET.Comment and DV_DECODER in child.text:
                optional = ET.fromstring("<Optional>" + child.text + "</Optional>")
                group.extend(optional.findall(f"MediaCodec[@name='{DV_DECODER}']"))
    for name, mime in ((DV_DECODER, "video/dolby-vision"), ("c2.qti.hevc.decoder", "video/hevc")):
        matches = stock.findall(f"Decoders/MediaCodec[@name='{name}']")
        if (len(matches) != 1 or matches[0].get("type") != mime or
                matches[0].get("update") or
                matches[0].find("Feature[@name='secure-playback']") is not None):
            raise ValueError(f"Expected one non-secure {name} declaration")
        decoders.append(matches[0])
    codecs.insert(list(codecs).index(codecs.find("Encoders")), decoders)
    ET.indent(codecs, space="    ")
    # Keep the stock XML declaration and notices ahead of the merged manifest.
    header, marker, _ = vendor.partition(b"<MediaCodecs>")
    if not marker:
        raise ValueError("Unexpected Kalama codec header")
    return header + ET.tostring(codecs, encoding="utf-8") + b"\n"


def vendor_config(image, root):
    read = partial(read_vendor_file, image)

    props = read("/build.prop").decode()
    if OS402 in props.splitlines():
        configure_os402(root, read, props)
        codecs = root / "media_codecs_sw.xml"
        codecs.write_bytes(hdr_playback_codecs(codecs.read_bytes(), read(KALAMA_CODECS)))
        for name in PLAYBACK_LIBS:
            decoder = root / "lib64" / name
            subprocess.run(["cp", "-a", root / "lib64/libwifi-hal.so", decoder], check=True)
            decoder.write_bytes(playback_library(name, read("/lib64/" + name)))
            os.chown(decoder, 0, 0)
        composer_rc = root / "composer.rc"
        composer_rc.write_text(place_composer(composer_rc.read_text()))

    # Route-B binds a service, its init declaration and its VINTF fragment.
    # Stop before packaging if the vendor layout doesn't match those paths.
    name = "vendor.qti.hardware.display.composer-service"
    binary = "/vendor/bin/hw/" + name
    service = read("/etc/init/" + name + ".rc").decode()
    if not any(line.split()[:3] == ["service", "vendor.qti.hardware.display.composer", binary]
               for line in service.splitlines()):
        raise ValueError("Unsupported vendor Composer service declaration")
    if (not read("/bin/hw/" + name).startswith(b"\x7fELF") or
            b"android.hardware.graphics.composer" not in read("/etc/vintf/manifest/" + name + ".xml")):
        raise ValueError("Missing vendor Composer executable or VINTF declaration")
    return read("/etc/init/hw/init.qcom.rc").decode(), read("/etc/fstab.qcom").decode()


def userdata_rows(text):
    return [fields for line in text.splitlines()
            if (fields := line.partition('#')[0].split())[1:2] == ['/data']]


# Read-mostly bytecode and static assets avoid frequent fsync() (CP_COMPRESSED
# full checkpoint) and atomic_write / pin_file conflicts. F2FS caps
# compress_extension entries at COMPRESS_EXT_NUM (16).
USERDATA_COMPRESS_EXTS = (
    'apk', 'so', 'vdex', 'odex', 'oat', 'art', 'dex', 'pak',
    'ttf', 'ttc', 'otf', 'wasm', 'js', 'css', 'html', 'svg',
)
USERDATA_COMPRESS_OPTIONS = (
    'compress_algorithm=lz4',
    'compress_log_size=2',
    'compress_mode=fs',
    *(f'compress_extension={ext}' for ext in USERDATA_COMPRESS_EXTS),
)
FSYNC_MODES = ('posix', 'strict', 'nobarrier')


def userdata_mount_options(base, stock, fscompress=False):
    # Import GC, discard, reservation and fsync switches from the ROM row.
    options = base.split(',')
    source = stock.split(',')
    for group in (('discard', 'nodiscard'), ('gc_merge', 'nogc_merge'), ('atgc',)):
        selected = [opt for opt in source if opt.partition('=')[0] in group]
        if not selected:
            continue
        if len(selected) != 1 or selected[0] not in group:
            raise ValueError(f"Invalid ROM userdata {group[0]} policy")
        options = [opt for opt in options if opt not in group]
        options.append(selected[0])

    for key in ('reserve_root', 'resgid', 'fsync_mode'):
        selected = [opt for opt in source if opt.partition('=')[0] == key]
        if not selected:
            continue
        if len(selected) != 1 or '=' not in selected[0]:
            raise ValueError(f"Invalid ROM userdata {key} policy")
        value = selected[0].split('=', 1)[1]
        if key == 'fsync_mode':
            if value not in FSYNC_MODES:
                raise ValueError(f"Invalid ROM userdata {key} policy")
        elif not value.isdigit() or not (0 <= int(value) <= 0xffffffff) or (
                key == 'reserve_root' and int(value) == 0):
            raise ValueError(f"Invalid ROM userdata {key} policy")
        options = [opt for opt in options if opt.partition('=')[0] != key]
        options.append(selected[0])

    if (any(opt.partition('=')[0] == 'resgid' for opt in options) and
            not any(opt.partition('=')[0] == 'reserve_root' for opt in options)):
        raise ValueError("ROM userdata resgid requires reserve_root")

    if fscompress:
        if any(opt.partition('=')[0].startswith('compress_') for opt in options):
            raise ValueError("Unexpected base userdata compression option")
        options.extend(USERDATA_COMPRESS_OPTIONS)
    return ','.join(options)


def userdata_policy(text, stock, allow_format, fscompress=False):
    # The overlay supplies tested mount options. Validate every ROM /data row
    # (including any MIFS fallback), then emit only the canonical f2fs row so
    # vold uses atgc, /sys/fs/f2fs/<dev> and userdata_backup_sb consistently.
    base = userdata_rows(text)
    original = userdata_rows(stock)
    for row in base + original:
        if (len(row) != 5 or not row[0].endswith('/by-name/userdata') or
                'inlinecrypt' not in row[3].split(',')):
            raise ValueError("Unsupported userdata device or mount options")
    types = [row[2] for row in original]
    if len(base) != 1 or base[0][2] != 'f2fs' or types not in (['f2fs'], ['f2fs', 'mifs']):
        raise ValueError("Expected F2FS /data with at most one MIFS fallback")

    device, _, _, opts, flags = base[0]
    current = flags.split(',')
    if 'formattable' in current or 'checkpoint=block' in current:
        raise ValueError("Unexpected base userdata policy")
    policy = ['check', 'quota', 'checkpoint=fs']
    if allow_format:
        policy.append('formattable')
    validated = []
    for row in original:
        if row[0] != original[0][0]:
            raise ValueError("Mismatched ROM userdata devices")
        source = row[4].split(',')
        for key in ('fileencryption', 'metadata_encryption', 'keydirectory'):
            values = [f for f in current if f.startswith(key + '=')]
            if len(values) != 1 or values != [f for f in source if f.startswith(key + '=')]:
                raise ValueError(f"Incompatible userdata {key}")
        if 'checkpoint=block' in source or any(source.count(flag) != 1 for flag in policy):
            raise ValueError("Missing or ambiguous ROM userdata policy")
        validated.append((row[2], userdata_mount_options(opts, row[3], fscompress=fscompress)))

    # fscompress belongs to fs_mgr. It only requests a feature at mkfs
    # time and must never imply formattable or become a mount option.
    if fscompress:
        if any(flag.split('=', 1)[0] == 'fscompress' for flag in current):
            raise ValueError("Unexpected base userdata fscompress flag")
        policy.append('fscompress')
    flags += ''.join(',' + flag for flag in policy if flag not in current)
    f2fs_type, f2fs_opts = validated[0]
    entries = [' '.join((device, '/data', f2fs_type, f2fs_opts, flags))]
    lines = text.splitlines()
    index = next(i for i, line in enumerate(lines) if line.partition('#')[0].split() == base[0])
    lines[index:index + 1] = entries
    return '\n'.join(lines) + '\n'


def configure_init(text, *, bundled=False):
    if bundled:
        # Only the bundled base has our old, appended monitor override.
        text = text.rstrip().removesuffix("\non property:sys.millet.monitor=2\n    stop millet_monitor")

    oneshot = {"vendor.ss_ramdump", "vendor.msm_irqbalance", "time_daemon"}
    lines = text.splitlines()
    output = []
    scaling = False
    for i, line in enumerate(lines):
        fields = line.split("#", 1)[0].split()
        if fields == ["setprop", "persist.bluetooth.a2dp_offload.disabled", "false"]:
            continue
        if fields[:2] == ["setprop", "vendor.display.enable_fb_scaling"]:
            continue
        output.append(line)
        if not scaling and fields[:2] == ["setprop", "vendor.display.mixer_resolution"]:
            output.append("    setprop vendor.display.enable_fb_scaling 0")
            scaling = True
        if len(fields) >= 2 and fields[0] == "service" and fields[1] in oneshot:
            for option in lines[i + 1:]:
                tokens = option.split("#", 1)[0].split()
                if tokens and tokens[0] in ("service", "on", "import"):
                    break
                if tokens == ["oneshot"]:
                    break
            else:
                tokens = []
            if tokens != ["oneshot"]:
                output.append("    oneshot")
    if not scaling:
        raise ValueError("No vendor.display.mixer_resolution action in init.qcom.rc")
    restore = (BOARD / "init/restore-wqhd.rc").read_text().strip()
    result = "\n".join(output) + "\n"
    if restore not in result:
        result += "\n" + restore + "\n"
    return result


def configure_camera_preview(path, props):
    # Keep the base overlay's single-request start on OS4.0.2.0.
    key = "numPCRsBeforeStreamOn="
    lines = path.read_text().splitlines()
    settings = [line for line in lines if line.startswith(key)]
    if settings != [key + "1"]:
        raise ValueError(f"{path}: unexpected CamX stream start settings {settings}")
    if OS402 not in props.splitlines():
        replace_line(path, key + "1", key + "3")
        return

    # CamX spells the front display-mode key "FontCamera". Keep the separate
    # front VHDR capture modes and rear HDR10+ list intact.
    front = "VideoHdrAvailableConfigurationsForFontCamera="
    modes = [line for line in lines if line.startswith(front)]
    if modes != [front + "001:1080P@30|001:1080P@60"]:
        raise ValueError(f"{path}: unexpected front HDR display modes {modes}")
    # Keep the stock dual-camera fusion path with the faster preview LDC.
    fusion = [line for line in lines if line.startswith("enablePreviewFusion=")]
    if fusion != ["enablePreviewFusion=TRUE"]:
        raise ValueError(f"{path}: unexpected preview fusion settings {fusion}")
    wide = [line for line in lines if line.startswith("wideBinningModeSwitchThre=")]
    if wide != [WIDE_MODES]:
        raise ValueError(f"{path}: unexpected wide sensor thresholds {wide}")
    supernight = [line for line in lines if line.startswith("MIVISuperNightSupportMask=")]
    if supernight != [SUPERNIGHT_MASK]:
        raise ValueError(f"{path}: unexpected MIVI SuperNight mask {supernight}")
    replace_line(path, modes[0], "")
    replace_line(path, WIDE_MODES, WIDE_FIXED)
    replace_line(path, SUPERNIGHT_MASK, SUPERNIGHT_DISABLED)


def patch_vendor(root, composer, displayfeature, wifi_hal, bt_shim, btaudio_fix, qc2, vendor_image,
                 rom_layout, userdata_fscompress):
    # System init owns debug.renderengine.*. Select the default before
    # SurfaceFlinger primes image textures, preserving an explicit backend.
    system_rc = root / "hevc-init.rc"
    # ueventd defaults unknown devices to root:root 0600. Keep the ROM lb_device label.
    iorap = "on post-fs-data\n    chown system system /dev/iorap_dev\n    chmod 0600 /dev/iorap_dev\n"
    action = renderengine_actions()
    hevc_mount = (
        "    mount overlay overlay /apex/com.android.media.swcodec/lib64 "
        "ro nodev nosuid lowerdir=/second_stage_resources/vermeer-fstab/mnt/hevc-codec:"
        "/apex/com.android.media.swcodec/lib64"
    )
    text = system_rc.read_text()
    if vendor_image and (vendor_image.parent / "system-init.rc").is_file():
        text = (vendor_image.parent / "system-init.rc").read_text()
        # Skip the bootstrap APEX stage. Mount codecs after full activation.
        anchor = "    wait_for_prop keystore.module_hash.sent true\n    perform_apex_config\n"
        if text.count(anchor) != 1:
            raise ValueError("Unsupported full APEX activation sequence")
        text = text.replace(anchor, anchor + hevc_mount + "\n")
    if ANNO_WRITEBACK_BLOCK in text:
        text = strip_anno_writeback(text)
    if iorap not in text:
        text += "\n" + iorap
    for block in (action, placement_action(), perf_ready_action(), boot_dexopt_actions()):
        if block not in text:
            text += "\n\n" + block
    if bt_shim is not None:
        bt_mount = (
            "    mount overlay overlay /apex/com.android.bt/lib64 "
            "ro nodev nosuid lowerdir=/second_stage_resources/vermeer-fstab/mnt/bt-codec:"
            "/apex/com.android.bt/lib64"
        )
        if bt_mount not in text:
            if hevc_mount not in text:
                raise ValueError(f"{system_rc}: missing hevc-codec overlay mount")
            text = text.replace(hevc_mount + "\n", hevc_mount + "\n" + bt_mount + "\n", 1)
    system_rc.write_text(text)

    if rom_layout:
        preserve_boot_control(root, vendor_image)
    if vendor_image:
        init, stock = vendor_config(vendor_image, root)
        if ((root / 'os402-init.qti.kernel.rc').exists() and
                (vendor_image.parent / 'system-init.rc').is_file()):
            system_rc.write_text(text)

    ueventd = root / "ueventd.rc"
    ueventd.write_text(append_device_rules(
        ueventd.read_text(), FASTRPC_CDSP_UEVENTD,
        "# Mainline 6.18 FastRPC CDSP devices"))
    contexts_path = root / "vendor_file_contexts"
    contexts_path.write_text(append_device_rules(
        contexts_path.read_text(), FASTRPC_CDSP_FILE_CONTEXTS))

    if rom_layout:
        with contexts_path.open("a") as contexts:
            contexts.write("\n/vendor/vm-system/vermeer-btlinux    "
                           "u:object_r:hal_bluetooth_btlinux_exec:s0\n")

    # Software A2DP encoding defaults: mainline 6.18 has no ADSP A2DP offload,
    # and MIHC/aptX have no software encoder in stock libbluetooth_jni.so.
    build_prop = root / "build.prop"
    replace_line(build_prop, "ro.bluetooth.a2dp_offload.supported=true",
                 "ro.bluetooth.a2dp_offload.supported=false")
    replace_line(build_prop, "persist.bluetooth.a2dp_offload.disabled=false",
                 "persist.bluetooth.a2dp_offload.disabled=true")
    replace_line(build_prop, "vendor.audio.feature.a2dp_offload.enable=true",
                 "vendor.audio.feature.a2dp_offload.enable=false")
    disable_compress_capture(build_prop)
    disable_widevine_ce_smmu(build_prop)
    prop_text = build_prop.read_text()
    for extra_prop in (
        "persist.bluetooth.disable.mihc=true",
        "bluetooth.a2dp.source.aptx_priority.config=-1",
    ):
        if extra_prop not in prop_text:
            prop_text = prop_text.rstrip("\n") + "\n" + extra_prop + "\n"
    build_prop.write_text(prop_text)

    rc = root / "init.qcom.rc"
    fstab = root / "fstab.qcom"
    if vendor_image:
        fstab.write_text(userdata_policy(fstab.read_text(), stock, False,
                                         userdata_fscompress))
    else:
        if userdata_fscompress:
            raise ValueError("Userdata format policy requires a matching vendor image")
        init = rc.read_text()
    rc.write_text(configure_init(init, bundled=not vendor_image))

    # This DT exposes the DWC3 directly under soc, without the downstream ssusb bus.
    old_bus = "/devices/platform/soc/*.ssusb/*.dwc3/"
    otg, = (line for line in fstab.read_text().splitlines()
            if line.startswith(old_bus) and "voldmanaged=usbotg:" in line)
    replace_line(fstab, otg, otg.replace(old_bus, "/devices/platform/soc/a600000.dwc3/"))

    configure_camera_preview(root / "camxoverridesettings.txt", build_prop.read_text())

    persist = "/dev/block/bootdevice/by-name/persist\t/mnt/vendor/persist\text4\t"
    flags = "noatime,nosuid,nodev,barrier=1"
    replace_line(fstab, persist + "ro," + flags + ",noload\twait",
                 persist + flags + "\twait,check")

    if vendor_image:
        # Selectable only by the first-stage empty-volume check.
        blank = root / "fstab.blank"
        subprocess.run(["cp", "-a", fstab, blank], check=True)
        row, = userdata_rows(fstab.read_text())
        if "keydirectory=/metadata/vold/metadata_encryption" not in row[4].split(","):
            raise ValueError("Unexpected metadata encryption key directory")
        replace_line(blank, " ".join(row), " ".join(row) + ",formattable")

    # Inherit vendor_configs_file and ownership from a sibling policy.
    policy = root / "audio_policy_configuration.xml"
    subprocess.run(["cp", "-a", root / "audio_effects.xml", policy], check=True)
    shutil.copyfile(ASSETS / policy.name, policy)
    install_prebuilt_service(
        root, composer, "composer3-service",
        b"android.hardware.graphics.composer3.IComposer\0",
        "prebuilts/composer3-service", COMPOSER3_SHA256, "Composer3",
    )
    if displayfeature is not None:
        install_prebuilt_service(
            root, displayfeature, "displayfeature-service",
            b"vendor.xiaomi.hardware.displayfeature@1.0.so\0",
            "prebuilts/displayfeature-service", DISPLAYFEATURE_SHA256, "DisplayFeature",
        )

    # Route-B gralloc supplies linear NV12. Keep both the plugin registry and
    # the encoder preprocessing chain on the same QC2 plugin handle.
    specs = root / "video_system_specs.json"
    text = specs.read_text()
    features = '"Features": {'
    plugin = '"libqcodec2_imgtxrfilter.so"'
    if text.count(features) != 1 or text.count(plugin) != 2 or '"platform_disable_ubwc"' in text:
        raise ValueError("Unsupported Kalama video configuration")
    text = text.replace(features, features + '\n            "platform_disable_ubwc": true,')
    text = text.replace(plugin, '"libvermeer_qc2.so"')
    if vendor_image and OS402 in prop_text.splitlines():
        text = playback_specs(text)
    specs.write_text(text)
    target = root / "lib64/libvermeer_qc2.so"
    subprocess.run(["cp", "-a", root / "lib64/libwifi-hal.so", target], check=True)
    target.write_bytes(qc2.read_bytes())

    if wifi_hal is not None:
        hal_bytes = wifi_hal.read_bytes()
        if (hal_bytes[:6] != b"\x7fELF\x02\x01" or hal_bytes[16:20] != b"\x03\0\xb7\0" or
                b"init_wifi_vendor_hal_func_table\0" not in hal_bytes):
            raise ValueError(f"{wifi_hal}: expected an arm64 Android libwifi-hal.so")
        hal_target = root / "lib64/libwifi-hal.so"
        if not hal_target.is_file() or hal_target.is_symlink():
            raise ValueError("Missing lib64/libwifi-hal.so in overlay")
        # Preserve original inode, ownership (1000:1000), mode (0644) and security.selinux xattr.
        backend = kiwi_backend(vendor_image)
        if backend:
            target = hal_target.with_name(KIWI_HAL)
            if target.exists() or target.is_symlink():
                raise ValueError(f"Unexpected existing Wi-Fi backend: {target}")
            subprocess.run(["cp", "-a", hal_target, target], check=True)
            target.write_bytes(backend)
        else:
            print("No matching Kiwi HAL pair, using nl80211 fallback", file=sys.stderr)
        hal_target.write_bytes(hal_bytes)

    if bt_shim is not None:
        shim_bytes = bt_shim.read_bytes()
        if (shim_bytes[:6] != b"\x7fELF\x02\x01" or shim_bytes[16:20] != b"\x03\0\xb7\0" or
                b"VermeerLHDCv5\0" not in shim_bytes):
            raise ValueError(f"{bt_shim}: expected an arm64 Android LHDCv5/LDAC BT shim")
        hevc_dir = root / "hevc-codec"
        bt_dir = root / "bt-codec"
        if bt_dir.exists():
            shutil.rmtree(bt_dir)
        # Inherit system_file dir label and system_lib_file file label from hevc-codec.
        subprocess.run(["cp", "-a", hevc_dir, bt_dir], check=True)
        seed = bt_dir / "libvermeer_hevc.so"
        shim_target = bt_dir / "vendor.qti.hardware.btconfigstore@1.0.so"
        seed.rename(shim_target)
        for leftover in list(bt_dir.iterdir()):
            if leftover != shim_target:
                leftover.unlink()
        shim_target.write_bytes(shim_bytes)

    if btaudio_fix is not None:
        fix_bytes = btaudio_fix.read_bytes()
        if (fix_bytes[:6] != b"\x7fELF\x02\x01" or fix_bytes[16:20] != b"\x03\0\xb7\0" or
                b"VermeerBTAudio\0" not in fix_bytes):
            raise ValueError(f"{btaudio_fix}: expected an arm64 Android audio.primary.kalama.so wrapper")
        primary = root / "lib64/hw/audio.primary.kalama.so"
        core = root / "lib64/hw/audio.primary.kalama.core.so"
        if not primary.is_file() or primary.is_symlink():
            raise ValueError("Missing lib64/hw/audio.primary.kalama.so in overlay")
        if not core.exists():
            subprocess.run(["cp", "-a", primary, core], check=True)
        # Preserve original inode, ownership, mode and vendor_file xattr.
        primary.write_bytes(fix_bytes)


def install_modules(root, sources, module_dir):
    # The stock modem partition supplies Kiwi firmware. Retire the separate
    # ath12k payload to keep the overlay within the ram15 budget.
    shutil.rmtree(root / 'fw/ath12k')
    directory = root / 'wlan_modules'
    subprocess.run(['cp', '-a', '--attributes-only', root / 'ipa_modules', directory], check=True)
    for entry in directory.iterdir():
        entry.unlink()
    script, rc = root / 'vendor_modprobe.sh', root / 'init.qcom.rc'
    source = script.read_text()
    if (root / "os402-init.qti.kernel.rc").exists():
        source = boot_modules.loader(source)
    loader, services = wlan.configure_loader(source, rc.read_text(),
                                             os.environ.get('WLAN_LOAD', 'ready'))
    script.write_text(loader)
    rc.write_text(services)
    for name, source in sources.items():
        group = wlan.group(source.relative_to(module_dir))
        target = root / group / name
        if group == 'wlan_modules':
            subprocess.run(['cp', '-a', '--attributes-only',
                            root / 'ipa_modules/ipa_fmwk.ko', target], check=True)
        if not target.is_file():
            raise FileNotFoundError(target)
        stripped = root.parent / "module.ko"
        subprocess.run(["llvm-strip", "--strip-debug", "-o", stripped, source], check=True)
        shutil.copyfile(stripped, target)


AOD_SENSOR = "/lib64/sensors.ssc.so"
AOD_STOCK = "0953df2300d68d5700e17797dfc77954debccd0b2fd1caf63076256ece34e4c1"
AOD_FIXED = "e2711d4c0844c4ac25be0ac6967d63074fb70961487c131e232824cb8c687305"


def fix_aod_sensor(stock):
    """OS4 aod::handle_sns_client_event, first float of xiaomi.sensor.aod only."""
    if hashlib.sha256(stock).hexdigest() != AOD_STOCK:
        raise ValueError("Unexpected OS4 sensors.ssc.so")
    # MIUIAod schedules screen-off after 300 s at 3 even in daylight.
    # Use its low, non-timed level 5. Leave proximity and NonUi untouched.
    # Replace the first event store with a direct branch into .text padding.
    # s1 and NZCV are dead before the following call. Preserve the original
    # store and return to the call, including all stock CFI checks.
    data = bytearray(stock)
    struct.pack_into("<I", data, 0xabf10, 0x17fe613c)  # b 0x44400
    struct.pack_into("<6I", data, 0x44400,
                     0x1e211001,  # fmov s1, #3.0
                     0x1e212000,  # fcmp s0, s1
                     0x1e229001,  # fmov s1, #5.0
                     0x1e200c20,  # fcsel s0, s1, s0, eq
                     0xbc1b03a0,  # stur s0, [x29, #-0x50]
                     0x14019ec0)  # b 0xabf14
    if hashlib.sha256(data).hexdigest() != AOD_FIXED:
        raise ValueError("Unexpected AOD sensor output")
    return data


def install_aod(root, client):
    # Use the same executable label and sensor/display permissions as the HAL.
    target = root / "vermeer-aod"
    subprocess.run(["cp", "-a", root / "displayfeature-service", target], check=True)
    target.write_bytes(client.read_bytes())
    with (root / "init.qcom.rc").open("a") as rc:
        rc.write("""
service vendor.vermeer-aod /vendor/vm-system/vermeer-aod
    class late_start
    disabled
    user system
    group system graphics

on property:sys.boot_completed=1 && property:ro.product.device=vermeer && property:ro.build.version.incremental=OS4.0.2.0.XNKCNXM
    start vendor.vermeer-aod
""")


# erofs-utils 1.9 emits both notices unconditionally in the Zstd initializer,
# even with -E48bit. Keep the existing on-disk layout and all other diagnostics.
ZSTD_NOTICES = (
    b"<W> erofs: EXPERIMENTAL libzstd compressor in use. Note that `fitblk` isn't "
    b"supported by upstream zstd for now.",
    b"<W> erofs: If unaligned compression isn't used (without -E48bit), it will "
    b"take more time in order to get the optimal result.",
)


def pack_overlay(root, image):
    # A random filesystem UUID invalidates the kernel .incbin on every run.
    fsid = uuid.uuid5(uuid.NAMESPACE_URL, "android://xiaomi/vermeer/vendor-overlay")
    # Give the larger image with the optional system_ext library more headroom.
    large = (root / SF_NAME).is_file() or (root / "lib64/libclvk.so").is_file()
    compression = (["-zzstd,level=19", "-C262144"] if large
                   else ["-zzstd,level=12", "-C4096"])
    result = subprocess.run(["mkfs.erofs", *compression, "-T0", f"-U{fsid}", image, root],
                            stderr=subprocess.PIPE)
    for line in result.stderr.splitlines(keepends=True):
        if result.returncode or line.rstrip(b"\r\n") not in ZSTD_NOTICES:
            sys.stderr.buffer.write(line)
    result.check_returncode()
    size = image.stat().st_size
    if size > RAM15_SIZE:
        raise ValueError(f"Vendor EROFS is {size} bytes, exceeding ram15 capacity "
                         f"({RAM15_SIZE} bytes)")
    print(f"Vendor EROFS: {size} bytes, {RAM15_SIZE - size} bytes free on ram15")


def main(out, aod, composer, displayfeature, wifi_hal, bt_shim, btaudio_fix, qc2, modules, vendor_image,
         rom_layout, userdata_fscompress, clvk_dir=None, turnip_dir=None):
    sources = {Path(m).name: out / "vendor-modules" / m for m in modules}
    if len(sources) != len(modules):
        raise ValueError("Duplicate vendor module names")
    dest = out / "gki-ddk-assets/vendor-overlay.erofs"
    dest.parent.mkdir(exist_ok=True)
    with TemporaryDirectory(dir=out, prefix=".vendor-overlay.") as tmp:
        root = Path(tmp) / "root"
        result = subprocess.run(["fsck.erofs", f"--extract={root}", "--xattrs",
                                 ASSETS / dest.name], stderr=subprocess.PIPE, text=True)
        sys.stderr.write(result.stderr)
        result.check_returncode()
        # fsck.erofs may report success when chown failed.
        if "failed to change ownership" in result.stderr.lower():
            raise RuntimeError("Cannot preserve EROFS ownership")
        labels(root)
        patch_vendor(root, composer, displayfeature, wifi_hal, bt_shim, btaudio_fix, qc2,
                     vendor_image, rom_layout, userdata_fscompress)
        snpe = root / "lib64" / SNPE_LIB
        snpe.write_bytes(disable_snpe_spin(snpe.read_bytes()))
        os402 = vendor_image and OS402 in (root / 'build.prop').read_text().splitlines()
        if turnip_dir:
            turnip.install(root, turnip_dir, os402)
        if clvk_dir and not os402:
            raise ValueError('clvk requires the OS4.0.2.0 vendor image')
        if os402:
            display = root / "libnativedisplay.so"
            display.write_bytes(split_frame_history_lock(display.read_bytes()))
            egl = root / "libEGL.so"
            egl.write_bytes(patch_camera_egl_version(egl.read_bytes()))
            pq = pq_surfaceflinger(vendor_image)
            if pq is not None:
                # Inherit the exact system_lib_file label and mode.
                subprocess.run(["cp", "-a", display, root / SF_NAME], check=True)
                (root / SF_NAME).write_bytes(pq)
                os.chown(root / SF_NAME, 0, 0)
            for name, fixer, label in (
                (MIUI_EXT_RC, fix_miui_ext_rc, "OS4 miui-post-boot init fix"),
                (PERFSERVICE_RC, fix_perfservice_rc, "OS4 perfservice fstab.default fix"),
            ):
                source = vendor_image.with_name(name)
                if source.is_file():
                    target = root / name
                    # Inherit system_file from hevc-init.rc to match system_ext/etc/init/*.rc.
                    subprocess.run(["cp", "-a", root / "hevc-init.rc", target], check=True)
                    target.write_bytes(fixer(source.read_bytes()))
                    os.chown(target, 0, 0)
                    target.chmod(0o644)
                else:
                    print(f"{label} omitted: no system_ext {name}", file=sys.stderr)
            cam_rc = vendor_image.with_name(CAMERA_PROVIDER_RC)
            if cam_rc.is_file():
                target = root / CAMERA_PROVIDER_RC
                # Inherit vendor_configs_file from vendor.qsap.sensors.rc.
                subprocess.run(["cp", "-a", root / "vendor.qsap.sensors.rc", target], check=True)
                target.write_bytes(fix_camera_provider_rc(cam_rc.read_bytes()))
                os.chown(target, 0, 0)
                target.chmod(0o644)
            else:
                print(f"OS4 ADSP listener heap override omitted: no odm {CAMERA_PROVIDER_RC}",
                      file=sys.stderr)
            install_aod(root, aod)
            sensor = root / AOD_SENSOR.lstrip("/")
            subprocess.run(["cp", "-a", root / "com.qti.node.gpu.so", sensor], check=True)
            sensor.write_bytes(fix_aod_sensor(read_vendor_file(vendor_image, AOD_SENSOR)))
            os.chown(sensor, 0, 0)
            sensor.chmod(0o644)
            allocator = root / 'allocator-service'
            select_heap = turnip.gpu_allocator if turnip_dir else patch_allocator_secure_cam
            allocator.write_bytes(select_heap(allow_hdr_video(allocator.read_bytes())))
            install_face_unlock(root)
            mapper4 = root / MAPPER4_LIB
            mapper4.write_bytes(patch_mapper4_hdr(mapper4.read_bytes()))
            mapper5 = root / MAPPER5_LIB
            mapper5.write_bytes(patch_mapper5_hdr(mapper5.read_bytes()))
            c3 = root / 'composer3-service'
            c3.write_bytes(patch_composer3_hdr(c3.read_bytes()))
            camera = root / 'camera.xiaomi.so'
            camera.write_bytes(preserve_video_stabilization(camera.read_bytes()))
            config = stream_input(vendor_image)
            if config is not None:
                target = root / STREAM_CONFIG
                subprocess.run(['cp', '-a', root / 'audio_effects.xml', target], check=True)
                target.write_bytes(use_sat_yuv_hdr(config))
                os.chown(target, 0, 0)
                target.chmod(0o644)
            else:
                print('OS4 Sat YUV HDR selection omitted: no ODM stream config', file=sys.stderr)
            qnn = qnn_input(vendor_image)
            if qnn is not None:
                target = root / 'lib64' / QNN_LIB
                subprocess.run(['cp', '-a', root / 'com.qti.node.gpu.so', target], check=True)
                target.write_bytes(fix_hdr_cleanup(qnn))
                os.chown(target, 0, 0)
                target.chmod(0o644)
            else:
                print('OS4 RAW HDR cleanup fix omitted: no ODM input', file=sys.stderr)
            offline = offlinepostproc_input(vendor_image)
            if offline is not None:
                target = root / 'lib64' / OFFLINEPOSTPROC_LIB
                subprocess.run(['cp', '-a', root / 'com.qti.node.gpu.so', target], check=True)
                target.write_bytes(fix_offlinepostproc_supernight(offline))
                os.chown(target, 0, 0)
                target.chmod(0o644)
            else:
                print('OS4 offlinepostproc supernight fix omitted: no ODM input', file=sys.stderr)
            selector = chi_selector_input(vendor_image)
            if selector is not None:
                target = root / 'lib64' / CHI_SELECTOR_LIB
                subprocess.run(['cp', '-a', root / 'com.qti.node.gpu.so', target], check=True)
                target.write_bytes(patch_chi_selector_hdr(selector))
                os.chown(target, 0, 0)
                target.chmod(0o644)
            else:
                print('OS4 4K HDR10+ chiusecaseselector fix omitted: no ODM input', file=sys.stderr)
            citsensor = citsensor_impl_input(vendor_image)
            if citsensor is not None:
                target = root / 'lib64' / CITSENSOR_IMPL_LIB
                subprocess.run(['cp', '-a', root / 'com.qti.node.gpu.so', target], check=True)
                target.write_bytes(fix_citsensor_impl(citsensor))
                os.chown(target, 0, 0)
                target.chmod(0o644)
            else:
                print('OS4 citsensorservice CWB guard omitted: no ODM input', file=sys.stderr)
            for name in LIBRARIES:
                target = root / 'lib64' / name
                # Inherit the camera node's vendor_file label and mode.
                subprocess.run(['cp', '-a', root / 'com.qti.node.gpu.so', target], check=True)
                target.write_bytes((out / 'hal' / name).read_bytes())
            # Keep the camera-only output independent of optional package inputs.
            source = clvk.build(clvk_dir, out / 'hal') if clvk_dir else out / 'hal'
            if clvk_dir:
                notice = root / 'clvk-NOTICE'
                subprocess.run(['cp', '-a', root / 'hevc-init.rc', notice], check=True)
                notice.write_bytes((source / notice.name).read_bytes())
            for name in ([OPENCL_LIB, *clvk.PACKAGES] if clvk_dir else [OPENCL_LIB]):
                target = root / 'lib64' / name
                # Inherit libSNPE.so's same_process_hal_file label and mode.
                subprocess.run(['cp', '-a', snpe, target], check=True)
                target.write_bytes((source / name).read_bytes())
        install_modules(root, sources, out / "vendor-modules")
        expected_labels = labels(root)
        image = root.parent / dest.name
        pack_overlay(root, image)
        subprocess.run(["fsck.erofs", image], check=True)
        verify_labels(image, expected_labels)
        if not dest.exists() or not filecmp.cmp(image, dest, shallow=False):
            image.replace(dest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("out", type=Path)
    parser.add_argument("--composer", type=Path, required=True)
    parser.add_argument("--displayfeature", type=Path)
    parser.add_argument("--wifi-hal", type=Path)
    parser.add_argument("--bt-shim", type=Path)
    parser.add_argument("--btaudio-fix", type=Path)
    parser.add_argument("--aod", type=Path, required=True)
    parser.add_argument("--qc2", type=Path, required=True)
    parser.add_argument("--vendor-image", type=Path)
    parser.add_argument("--clvk-dir", type=Path)
    parser.add_argument("--turnip-dir", type=Path)
    parser.add_argument("--rom-layout", action="store_true")
    parser.add_argument("--userdata-fscompress", action="store_true",
                        help="Request F2FS compression when Android creates userdata")
    parser.add_argument("modules", nargs="+")
    main(**vars(parser.parse_args()))
