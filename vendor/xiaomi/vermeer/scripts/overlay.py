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

from camera_compat import (SUPERNIGHT_DISABLED, SUPERNIGHT_MASK, WIDE_FIXED, WIDE_MODES, allow_hdr_video,
                           LIBRARIES, OFFLINEPOSTPROC_LIB, OPENCL_LIB, OS402, QNN_LIB, SNPE_LIB,
                           disable_snpe_spin, fix_hdr_cleanup, fix_offlinepostproc_supernight,
                           offlinepostproc_input, preserve_video_stabilization, qnn_input,
                           STREAM_CONFIG, stream_input, use_sat_yuv_hdr)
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
    return rc.replace(line, b"")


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
    lines = props.splitlines()
    # Keep the ROM HDR declaration independent of protected composition.
    for key in keys | {"ro.surface_flinger.has_HDR_display"}:
        if sum(line.startswith(key + "=") for line in lines) != 1:
            raise ValueError(f"Unexpected OS4 property {key}")
    return ("\n".join(overrides.get(line.partition("=")[0], line)
                       for line in lines) + "\n\n" + marker + graphics_tail(tail))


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
    target.write_text(os402_properties(target.read_text(), props))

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


KALAMA_CODECS = "/etc/media_codecs_kalama_vendor.xml"


DV_DECODER = "c2.qti.dv.decoder"

# OS4.0.2.0 Kalama QC2. Each tuple pins both the ROM library and its output.
# In the no-KGSL path select Venus NV12 (0x7fa30c04) instead of YV12.
# Leave GPU detection, UBWC and the driver-side P010 format alone.
PLAYBACK_LIBS = {
    # In onGetReconfigInfo reuse the output debug-log guard to select
    # RGBA_1010102 only for P010 -> Venus NV12. The driver retains P010.
    "libqcodec2_imgtxrfilter.so": (
        "d55985cbb80298a726d32629ba5ceb288e7f00f985b01ecb71e0b49ac94e4cf0",
        "d617053bce73e2635a0aeb6081f486942f43b9f247168501a013f54ea2b8d0a7",
        ((0x1b7c0, 0xb9400108, 0x7100d81f),  # cmp w0, #54
         (0x1b7c4, 0x53187d09, 0x54000101),  # b.ne 1b7e4
         (0x1b7c8, 0x7100013f, 0x52818089),  # mov w9, #0xc04
         (0x1b7cc, 0x53186109, 0x72aff469),  # movk w9, #0x7fa3, lsl #16
         (0x1b7d0, 0x1a9f17ea, 0x6b0902df),  # cmp w22, w9
         (0x1b7d4, 0x1a8903e9, 0x54000081),  # b.ne 1b7e4
         (0x1b7d8, 0x2a0a0129, 0x52800576),  # mov w22, #43
         (0x1b7dc, 0x34000049, 0xb9001ab6),  # str w22, [x21, #24]
         (0x1b7e0, 0x37000668, 0xd503201f))),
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
    supernight = [line for line in lines if line.startswith("MIVISuperNightSupportMask=")]
    if supernight != [SUPERNIGHT_MASK]:
        raise ValueError(f"{path}: unexpected MIVI SuperNight mask {supernight}")
    replace_line(path, modes[0], "")
    replace_line(path, WIDE_MODES, WIDE_FIXED)
    replace_line(path, SUPERNIGHT_MASK, SUPERNIGHT_DISABLED)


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
    disable_compress_capture(build_prop)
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
            egl = root / "libEGL.so"
            egl.write_bytes(patch_camera_egl_version(egl.read_bytes()))
            pq = pq_surfaceflinger(vendor_image)
            if pq is not None:
                # Inherit the exact system_lib_file label and mode.
                subprocess.run(["cp", "-a", display, root / SF_NAME], check=True)
                (root / SF_NAME).write_bytes(pq)
                os.chown(root / SF_NAME, 0, 0)
            install_aod(root, aod)
            sensor = root / AOD_SENSOR.lstrip("/")
            subprocess.run(["cp", "-a", root / "com.qti.node.gpu.so", sensor], check=True)
            sensor.write_bytes(fix_aod_sensor(read_vendor_file(vendor_image, AOD_SENSOR)))
            os.chown(sensor, 0, 0)
            sensor.chmod(0o644)
            allocator = root / 'allocator-service'
            allocator.write_bytes(allow_hdr_video(allocator.read_bytes()))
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
        # Keep the optional system_ext library inside the 32 MiB ramdisk.
        compression = (["-zzstd,level=19", "-C32768"] if (root / SF_NAME).is_file()
                       else ["-zzstd,level=3"])
        subprocess.run(["mkfs.erofs", *compression, "-T0", f"-U{fsid}", image, root],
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
