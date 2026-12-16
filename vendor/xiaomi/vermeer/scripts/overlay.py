# SPDX-License-Identifier: GPL-2.0-only
"""Update the Vermeer EROFS in place in a temporary tree, preserving metadata."""
import argparse
import filecmp
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
import uuid

BOARD = Path(__file__).resolve().parents[1]
ASSETS = BOARD.parents[2] / "vermeer-assets"


def replace_line(path, old, new, count=-1):
    text = path.read_text()
    if old + "\n" not in text:
        raise ValueError(f"{path}: missing {old!r}")
    path.write_text(text.replace(old + "\n", new + "\n" if new else "", count))


def vendor_config(image):
    def read(path):
        return subprocess.check_output(["dump.erofs", "--cat", "--path=" + path, image])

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


def configure_init(text):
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
    if "on property:sys.millet.monitor=2" not in output:
        output.extend(["", "on property:sys.millet.monitor=2", "    stop millet_monitor"])
    restore = (BOARD / "init/restore-wqhd.rc").read_text().strip()
    result = "\n".join(output) + "\n"
    if restore not in result:
        result += "\n" + restore + "\n"
    return result


def patch_vendor(root, composer, wifi_hal, vendor_image, allow_userdata_format):
    # System init owns debug.renderengine.*. Select the default before
    # SurfaceFlinger primes image textures, preserving an explicit backend.
    system_rc = root / "hevc-init.rc"
    action = """on init && property:ro.hardware.egl=angle && property:ro.hardware.vulkan=freedreno && property:ro.hwui.use_vulkan=true
    setprop debug.renderengine.backend ${debug.renderengine.backend:-skiavkthreaded}
"""
    text = system_rc.read_text()
    if action not in text:
        system_rc.write_text(text + "\n\n" + action)

    rc = root / "init.qcom.rc"
    fstab = root / "fstab.qcom"
    if vendor_image:
        init, stock = vendor_config(vendor_image)
        fstab.write_text(userdata_policy(fstab.read_text(), stock, allow_userdata_format))
    else:
        if allow_userdata_format:
            raise ValueError("Formatting requires a matching vendor image")
        init = rc.read_text()
    rc.write_text(configure_init(init))

    # This DT exposes the DWC3 directly under soc, without the downstream ssusb bus.
    old_bus = "/devices/platform/soc/*.ssusb/*.dwc3/"
    otg, = (line for line in fstab.read_text().splitlines()
            if line.startswith(old_bus) and "voldmanaged=usbotg:" in line)
    replace_line(fstab, otg, otg.replace(old_bus, "/devices/platform/soc/a600000.dwc3/"))

    # Prime the 30 fps pipeline before streaming so cold HAL setup has two
    # buffered frame intervals to finish instead of starving the first request.
    replace_line(root / "camxoverridesettings.txt", "numPCRsBeforeStreamOn=1",
                 "numPCRsBeforeStreamOn=3")

    persist = "/dev/block/bootdevice/by-name/persist\t/mnt/vendor/persist\text4\t"
    flags = "noatime,nosuid,nodev,barrier=1"
    replace_line(fstab, persist + "ro," + flags + ",noload\twait",
                 persist + flags + "\twait,check")

    # Inherit vendor_configs_file and ownership from a sibling policy.
    policy = root / "audio_policy_configuration.xml"
    subprocess.run(["cp", "-a", root / "audio_effects.xml", policy], check=True)
    shutil.copyfile(ASSETS / policy.name, policy)
    # Keep the overlay inode, ownership and security.selinux xattr.
    service = composer.read_bytes()
    if (service[:6] != b"\x7fELF\x02\x01" or service[16:20] != b"\x03\0\xb7\0" or
            b"android.hardware.graphics.composer3.IComposer\0" not in service):
        raise ValueError(f"{composer}: expected an arm64 Android Composer3 PIE")
    if composer.resolve() == BOARD / "prebuilts/composer3-service":
        digest = hashlib.sha256(service).hexdigest()
        if digest != "13e6ee48dd3a96c833b8cce4c5ded3fd6f4f8e4685cc6bc3d3b426bd1ef41026":
            raise ValueError("Unexpected bundled Composer3 digest")
    target = root / "composer3-service"
    if not target.is_file() or target.is_symlink():
        raise ValueError("Missing Composer3 service in overlay")
    target.write_bytes(service)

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


def main(out, composer, wifi_hal, modules, vendor_image, allow_userdata_format):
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
        patch_vendor(root, composer, wifi_hal, vendor_image, allow_userdata_format)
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
    parser.add_argument("--wifi-hal", type=Path)
    parser.add_argument("--vendor-image", type=Path)
    parser.add_argument("--allow-userdata-format", action="store_true",
                        help="Allow Android to format userdata on mount failure (data loss risk)")
    parser.add_argument("modules", nargs="+")
    main(**vars(parser.parse_args()))
