# SPDX-License-Identifier: GPL-2.0-only
"""Build Vermeer's arm64 Android nl80211 libwifi-hal.so without an external NDK."""
import argparse
import filecmp
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

TARGET = "aarch64-linux-android35"

STUBS = (
    ("libc.so", "LIBC", (
        "__cxa_finalize", "__cxa_atexit", "__register_atfork",
        "if_nametoindex", "usleep", "calloc", "malloc", "free",
        "pthread_once", "pthread_mutex_init", "pthread_mutex_lock", "pthread_mutex_unlock",
        "pthread_mutex_destroy", "socket", "setsockopt", "bind", "__errno",
        "open", "close", "pipe2", "write", "read", "poll", "snprintf", "strlen",
        "memcpy", "memset", "strcmp", "sendto", "recv",
    )),
    ("libcutils.so", "", ("property_set",)),
    ("liblog.so", "", ("__android_log_print",)),
    ("libc++.so", "", ("_ZdlPv",)),
    ("libm.so", "", ("__vermeer_stub_m",)),
    ("libdl.so", "LIBC", ("dlopen", "dlsym", "dlclose", "dlerror")),
)

REQUIRED_EXPORTS = (
    "init_wifi_vendor_hal_func_table",
    "wifi_load_driver",
    "wifi_unload_driver",
    "is_wifi_driver_loaded",
    "wifi_reinstall_driver",
    "wifi_get_fw_path",
    "wifi_change_fw_path",
    "_ZTVN7android8wifi_hal10DriverToolE",
    "_ZN7android8wifi_hal10DriverTool16kFirmwareModeStaE",
    "_ZN7android8wifi_hal10DriverTool15kFirmwareModeApE",
    "_ZN7android8wifi_hal10DriverTool16kFirmwareModeP2pE",
)


def build_stub(stubs_dir, soname, version_tag, symbols):
    cfile = stubs_dir / f"{soname}.c"
    cfile.write_text("".join(f"void {sym}(void) {{}}\n" for sym in symbols))
    cmd = [
        "clang", f"--target={TARGET}", "-O2", "-fPIC", "-fno-builtin",
        "-nostdlib", "-shared", "-fuse-ld=lld", f"-Wl,-soname,{soname}",
    ]
    if version_tag:
        verfile = stubs_dir / f"{soname}.map"
        body = "".join(f"    {sym};\n" for sym in symbols)
        verfile.write_text(f"{version_tag} {{\n  global:\n{body}}};\n")
        cmd.append(f"-Wl,--version-script={verfile}")
    cmd.extend([str(cfile), "-o", str(stubs_dir / soname)])
    subprocess.run(cmd, check=True)


def verify_abi(library):
    dynamic = subprocess.check_output(["llvm-readelf", "-d", str(library)], text=True)
    if "Library soname: [libwifi-hal.so]" not in dynamic:
        raise ValueError(f"{library}: missing SONAME libwifi-hal.so")
    dynsyms = subprocess.check_output(["llvm-readelf", "--dyn-syms", str(library)], text=True)
    for line in dynsyms.splitlines():
        if " NOTYPE  GLOBAL " in line:
            raise ValueError(f"{library}: unexpected global NOTYPE symbol: {line.strip()}")
    exported = {line.split()[-1] for line in dynsyms.splitlines() if line.split()}
    missing = [sym for sym in REQUIRED_EXPORTS if sym not in exported]
    if missing:
        raise ValueError(f"{library}: missing exported symbols: {', '.join(missing)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--kernel-version", required=True)
    args = parser.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)

    with TemporaryDirectory(dir=args.output.parent, prefix=".wifi-hal.") as tmp:
        work = Path(tmp)
        stubs = work / "stubs"
        stubs.mkdir()
        for soname, version_tag, symbols in STUBS:
            build_stub(stubs, soname, version_tag, symbols)

        obj = work / "vermeer_wifi_hal.o"
        unstripped = work / "libwifi-hal.unstripped.so"
        stripped = work / "libwifi-hal.so"

        subprocess.run([
            "clang++", f"--target={TARGET}", "-ffreestanding", "-O2", "-fPIC",
            "-fno-exceptions", "-fno-rtti", "-fno-sized-deallocation",
            "-mbranch-protection=standard", "-Wall", "-Wextra", "-Werror",
            f'-DVERMEER_KERNEL_VERSION="{args.kernel_version}"',
            "-c", str(args.source), "-o", str(obj),
        ], check=True)
        subprocess.run([
            "clang++", f"--target={TARGET}", "-fuse-ld=lld", "-nostdlib", "-shared",
            "-Wl,-soname,libwifi-hal.so", "-Wl,-z,now", "-Wl,-z,relro",
            "-Wl,--no-undefined", "-Wl,--build-id=sha1", "-Wl,--no-as-needed",
            f"-L{stubs}", str(obj),
            "-lcutils", "-llog", "-lc++", "-lm", "-ldl", "-lc",
            "-o", str(unstripped),
        ], check=True)
        subprocess.run(["llvm-strip", "--strip-debug", "-o", str(stripped), str(unstripped)],
                       check=True)
        verify_abi(stripped)
        if not args.output.exists() or not filecmp.cmp(stripped, args.output, shallow=False):
            stripped.replace(args.output)


if __name__ == "__main__":
    main()
