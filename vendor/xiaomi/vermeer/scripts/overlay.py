# SPDX-License-Identifier: GPL-2.0-only
"""Update the Vermeer EROFS in place in a temporary tree, preserving metadata."""
import csv
import filecmp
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


def patch_vendor(root):
    rc = root / "init.qcom.rc"
    mixer = "    setprop vendor.display.mixer_resolution ${persist.sys.miui_resolution}"
    if "enable_fb_scaling 0" not in rc.read_text():
        replace_line(rc, mixer, mixer + "\n    setprop vendor.display.enable_fb_scaling 0", count=1)
    replace_line(rc, "    setprop persist.bluetooth.a2dp_offload.disabled false", "")
    with rc.open("a") as stream:
        stream.write("\n" + (BOARD / "init/restore-wqhd.rc").read_text())

    # This DT exposes the DWC3 directly under soc, without the downstream ssusb bus.
    fstab = root / "fstab.qcom"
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
    for name in ("patch_composer3_scale.py", "patch_composer3_rates.py"):
        patch = BOARD / "scripts" / "display" / name
        subprocess.run([sys.executable, patch, root / "composer3-service"], check=True)


def install_modules(root, sources):
    with (BOARD / "reference/release-modules.tsv").open() as manifest:
        for row in csv.DictReader(manifest, delimiter="\t"):
            name = row["module"]
            target = root / row["group"] / name
            if not target.is_file():
                raise FileNotFoundError(target)
            stripped = root.parent / "module.ko"
            subprocess.run(["llvm-strip", "--strip-debug", "-o", stripped,
                            sources.pop(name)], check=True)
            shutil.copyfile(stripped, target)
    if sources:
        raise ValueError(f"Unlisted modules: {list(sources)}")


def main(out, modules):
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
        patch_vendor(root)
        install_modules(root, sources)
        image = root.parent / dest.name
        # A random filesystem UUID invalidates the kernel .incbin on every run.
        fsid = uuid.uuid5(uuid.NAMESPACE_URL, "android://xiaomi/vermeer/vendor-overlay")
        subprocess.run(["mkfs.erofs", "-zzstd,level=3", "-T0", f"-U{fsid}", image, root],
                       check=True)
        subprocess.run(["fsck.erofs", image], check=True)
        if not dest.exists() or not filecmp.cmp(image, dest, shallow=False):
            image.replace(dest)


if __name__ == "__main__":
    main(Path(sys.argv[1]), sys.argv[2:])
