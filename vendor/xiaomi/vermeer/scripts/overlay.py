# SPDX-License-Identifier: GPL-2.0-only
"""Update the Vermeer EROFS in place in a temporary tree, preserving metadata."""
import argparse
import filecmp
import hashlib
import os
from functools import partial
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import uuid

from camera_compat import (WIDE_FIXED, WIDE_MODES, allow_hdr_video, LIBRARIES, OPENCL_LIB, OS402, QNN_LIB, SNPE_LIB, disable_snpe_spin,
                           fix_hdr_cleanup, preserve_video_stabilization, qnn_input, STREAM_CONFIG,
                           stream_input, use_sat_yuv_hdr)

BOARD = Path(__file__).resolve().parents[1]
ASSETS = BOARD.parents[2] / "vermeer-assets"
COMPOSER3_SHA256 = "576ea1d57b2bee12dc0613430e56d8a53fbb12036517b71d7b85c3f5d4607049"
DISPLAYFEATURE_SHA256 = "6a03f2c06d4a653a0740f8f240bb90e841a623eb14bb97282a91fec325545cf4"
NATIVE_DISPLAY_SHA256 = "b7ad33342b4e885fa94dd1567e76504ebed9643d42e4ef7ebe9df0d4d4f4d241"
NATIVE_DISPLAY_FIXED_SHA256 = "0e6ed4967f4f9f5e3d19dcbbc37af7a3046d8d7e7d80dd55d07db4cc22ba5d14"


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
    return "".join(line for line in tail.splitlines(keepends=True) if not line.startswith((
        "# Bypass libalAILDC.so ", "persist.vendor.camera.LDC.debug=",
        "debug.sf.disable_backpressure=",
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
    return rc.replace(line, b"")


def configure_os402(root, read, props):
    restore_ric(root, read)
    target = root / "os402-init.target.rc"
    subprocess.run(["cp", "-a", root / "mi_ric.rc", target], check=True)
    target.write_bytes(migt_init(read("/etc/init/hw/init.target.rc")))
    target = root / "os402-minidump.rc"
    subprocess.run(["cp", "-a", root / "mi_ric.rc", target], check=True)
    target.write_bytes(charger_monitor(read("/etc/init/minidump.rc")))
    # Keep the official fingerprint, patch level, radio and recovery properties.
    # Only transplant the Vermeer graphics overrides and board-specific tail.
    target = root / "build.prop"
    base, marker, tail = target.read_text().partition("# Vermeer 6.18 Route-B Graphics Stack")
    if not marker:
        raise ValueError("Missing Vermeer property overrides")
    keys = {
        "ro.hwui.use_vulkan", "ro.surface_flinger.has_HDR_display",
        "ro.surface_flinger.protected_contents", "ro.hardware.vulkan", "ro.hardware.egl",
        "ro.gfx.driver.1", "graphics.gpu.profiler.support",
        "debug.sf.disable_client_composition_cache",
    }
    overrides = {line.partition("=")[0]: line for line in base.splitlines()
                 if line.partition("=")[0] in keys}
    lines = props.splitlines()
    for key in keys:
        if sum(line.startswith(key + "=") for line in lines) != 1:
            raise ValueError(f"Unexpected OS4 property {key}")
    target.write_text("\n".join(overrides.get(line.partition("=")[0], line)
                                for line in lines) + "\n\n" + marker + graphics_tail(tail))

    # Use the ROM's type declarations and versioned attributes. Reuse only
    # the board rules from the bundled overlay, not its OS3 platform policy.
    policy = root / "vendor_sepolicy.cil"
    base = policy.read_text()
    board_rules = base[base.index("; Link lifecycle, address assignment"):]
    stock = read("/etc/selinux/vendor_sepolicy.cil").decode()
    policy.write_text(stock + "\n" + board_rules)

    for name, marker in (("vendor_file_contexts", "# Vermeer 6.18 Route-B Graphics Stack"),
                         ("vendor_service_contexts", "# Vermeer 6.18 Route-B AIMapper")):
        target = root / name
        base = target.read_text()
        extra = base[base.index(marker):]
        stock = read("/etc/selinux/" + name).decode()
        if name == "vendor_file_contexts":
            render = "/dev/dri/renderD128 "
            stock = "\n".join(line for line in stock.splitlines() if not line.startswith(render))
            extra += "\n".join(line for line in base.splitlines() if line.startswith(
                (render, "/sys/devices/platform/soc/6800000.remoteproc/"))) + "\n"
        target.write_text(stock.rstrip() + "\n\n" + extra)


def read_vendor_file(image, path):
    return subprocess.check_output(["dump.erofs", "--cat", "--path=" + path, image])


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


def vendor_config(image, root):
    read = partial(read_vendor_file, image)

    props = read("/build.prop").decode()
    if OS402 in props.splitlines():
        configure_os402(root, read, props)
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


def userdata_policy(text, stock, allow_format):
    def entry(source):
        rows = [line for line in source.splitlines()
                if line.split('#', 1)[0].split()[1:3] == ['/data', 'f2fs']]
        if len(rows) != 1 or len(rows[0].split()) != 5:
            raise ValueError("Expected one unambiguous F2FS /data entry")
        device, _, _, opts, flags = rows[0].split()
        if not device.endswith('/by-name/userdata') or 'inlinecrypt' not in opts.split(','):
            raise ValueError("Unsupported userdata device or mount options")
        return rows[0], flags.split(',')

    line, current = entry(text)
    _, original = entry(stock)
    for key in ('fileencryption', 'metadata_encryption', 'keydirectory'):
        values = [f for f in current if f.startswith(key + '=')]
        if len(values) != 1 or values != [f for f in original if f.startswith(key + '=')]:
            raise ValueError(f"Incompatible userdata {key}")
    # Keep the tested kernel mount options and only import fs_mgr policy.
    policy = ['check', 'quota', 'checkpoint=fs']
    if allow_format:
        policy.append('formattable')
    if 'formattable' in current or 'checkpoint=block' in current:
        raise ValueError("Unexpected base userdata policy")
    if any(original.count(flag) != 1 for flag in policy):
        raise ValueError("Missing or ambiguous ROM userdata policy")
    extra = ''.join(',' + flag for flag in policy if flag not in current)
    return text.replace(line, line.rstrip() + extra, 1)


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
    replace_line(path, modes[0], "")
    replace_line(path, WIDE_MODES, WIDE_FIXED)


def patch_vendor(root, composer, displayfeature, wifi_hal, bt_shim, btaudio_fix, qc2, vendor_image,
                 allow_userdata_format, rom_layout):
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

    if rom_layout:
        with (root / "vendor_file_contexts").open("a") as contexts:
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
        fstab.write_text(userdata_policy(fstab.read_text(), stock, allow_userdata_format))
    else:
        if allow_userdata_format:
            raise ValueError("Formatting requires a matching vendor image")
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
    specs.write_text(text.replace(plugin, '"libvermeer_qc2.so"'))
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
    for name, source in sources.items():
        family = source.relative_to(module_dir).parts[0]
        group = "ipa_modules" if family.startswith("ipa-") else "camera_modules"
        target = root / group / name
        if not target.is_file():
            raise FileNotFoundError(target)
        stripped = root.parent / "module.ko"
        subprocess.run(["llvm-strip", "--strip-debug", "-o", stripped, source], check=True)
        shutil.copyfile(stripped, target)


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


def main(out, aod, composer, displayfeature, wifi_hal, bt_shim, btaudio_fix, qc2, modules, vendor_image,
         allow_userdata_format, rom_layout):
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
        patch_vendor(root, composer, displayfeature, wifi_hal, bt_shim, btaudio_fix, qc2,
                     vendor_image, allow_userdata_format, rom_layout)
        snpe = root / "lib64" / SNPE_LIB
        snpe.write_bytes(disable_snpe_spin(snpe.read_bytes()))
        if vendor_image and OS402 in (root / 'build.prop').read_text().splitlines():
            display = root / "libnativedisplay.so"
            display.write_bytes(split_frame_history_lock(display.read_bytes()))
            install_aod(root, aod)
            allocator = root / 'allocator-service'
            allocator.write_bytes(allow_hdr_video(allocator.read_bytes()))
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
            for name in LIBRARIES:
                target = root / 'lib64' / name
                # Inherit the camera node's vendor_file label and mode.
                subprocess.run(['cp', '-a', root / 'com.qti.node.gpu.so', target], check=True)
                target.write_bytes((out / 'hal' / name).read_bytes())
            opencl = root / 'lib64' / OPENCL_LIB
            # Inherit libSNPE.so's same_process_hal_file label, ownership and mode.
            subprocess.run(['cp', '-a', root / 'lib64/libSNPE.so', opencl], check=True)
            opencl.write_bytes((out / 'hal' / OPENCL_LIB).read_bytes())
        install_modules(root, sources, out / "vendor-modules")
        image = root.parent / dest.name
        # A random filesystem UUID invalidates the kernel .incbin on every run.
        fsid = uuid.uuid5(uuid.NAMESPACE_URL, "android://xiaomi/vermeer/vendor-overlay")
        subprocess.run(["mkfs.erofs", "-zzstd,level=3", "-T0", f"-U{fsid}", image, root],
                       check=True)
        subprocess.run(["fsck.erofs", image], check=True)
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
    parser.add_argument("--rom-layout", action="store_true")
    parser.add_argument("--allow-userdata-format", action="store_true",
                        help="Allow Android to format userdata on mount failure (data loss risk)")
    parser.add_argument("modules", nargs="+")
    main(**vars(parser.parse_args()))
