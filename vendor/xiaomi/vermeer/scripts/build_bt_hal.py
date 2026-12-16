# SPDX-License-Identifier: GPL-2.0-only
"""Build Vermeer's arm64 Android Bluetooth A2DP LHDCv5/LDAC shim & BT Audio HAL fix without an external NDK."""
import argparse
import filecmp
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

TARGET = "aarch64-linux-android35"

LHDCV5_SRCS = (
    "lhdcv5_api.c",
    "lhdcv5_arith.c",
    "lhdcv5_bitout.c",
    "lhdcv5_cirbuf.c",
    "lhdcv5_fft.c",
    "lhdcv5_freq.c",
    "lhdcv5_header.c",
    "lhdcv5_level.c",
    "lhdcv5_math.c",
    "lhdcv5_process.c",
    "lhdcv5_tables.c",
    "lhdcv5_workspace.c",
)

FREESTANDING_HEADERS = {
    "string.h": """#pragma once
#include <stddef.h>
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *s1, const void *s2, size_t n);
""",
    "stdlib.h": """#pragma once
#include <stddef.h>
void *malloc(size_t size);
void free(void *ptr);
""",
    "math.h": """#pragma once
double cos(double x);
double sin(double x);
double floor(double x);
float cosf(float x);
float sinf(float x);
float floorf(float x);
""",
}

STUBS = (
    ("libc.so", "LIBC", (
        "__cxa_finalize", "__cxa_atexit", "__register_atfork",
        "malloc", "free", "memcpy", "memmove", "memset", "memcmp", "strstr",
        "mprotect", "sysconf",
        "pthread_mutex_lock", "pthread_mutex_unlock", "pthread_once",
    )),
    ("libm.so", "LIBC", (
        "cos", "sin", "floor", "cosf", "sinf", "floorf",
    )),
    ("libdl.so", "LIBC", (
        "dlopen", "dlsym", "dlerror", "dl_iterate_phdr",
    )),
    ("liblog.so", "", (
        "__android_log_print",
    )),
    ("libc++.so", "", (
        "_Znwm", "_ZdlPv",
    )),
)

BT_SHIM_SONAME = "vendor.qti.hardware.btconfigstore@1.0.so"
BT_SHIM_EXPORTS = (
    "_ZN6vendor3qti8hardware13btconfigstore4V1_014IBTConfigStore10getServiceERKNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEEb",
)

BTAUDIO_FIX_SONAME = "audio.primary.kalama.so"
BTAUDIO_FIX_EXPORTS = (
    "HMI",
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


def verify_abi(library, expected_soname, required_exports):
    dynamic = subprocess.check_output(["llvm-readelf", "-d", str(library)], text=True)
    if f"Library soname: [{expected_soname}]" not in dynamic:
        raise ValueError(f"{library}: missing SONAME {expected_soname}")
    dynsyms = subprocess.check_output(["llvm-readelf", "--dyn-syms", str(library)], text=True)
    exported = set()
    for line in dynsyms.splitlines():
        parts = line.split()
        if len(parts) >= 8 and parts[6] != "UND" and parts[4] in ("GLOBAL", "WEAK"):
            exported.add(parts[-1])
    missing = [sym for sym in required_exports if sym not in exported]
    if missing:
        raise ValueError(f"{library}: missing exported symbols: {', '.join(missing)}")


def build_bt_shim(bt_dir, output, work, stubs, sysinc):
    lhdcv5_inc = bt_dir / "lhdcv5/include"
    lhdcv5_src = bt_dir / "lhdcv5/src"
    objs = []
    for name in LHDCV5_SRCS:
        obj = work / f"{name}.o"
        subprocess.run([
            "clang", f"--target={TARGET}", "-std=c99", "-ffreestanding",
            "-DLHDCV5_NO_MALLOC", "-O3", "-fPIC", "-fvisibility=hidden",
            "-ffixed-x18", "-mbranch-protection=standard",
            "-Wall", "-Wextra",
            f"-I{lhdcv5_inc}", f"-I{lhdcv5_src}", f"-isystem", str(sysinc),
            "-c", str(lhdcv5_src / name), "-o", str(obj),
        ], check=True)
        objs.append(str(obj))

    shim_obj = work / "vermeer_bt_a2dp_shim.o"
    subprocess.run([
        "clang++", f"--target={TARGET}", "-std=c++17", "-ffreestanding",
        "-DLHDCV5_NO_MALLOC", "-O2", "-fPIC", "-fno-exceptions", "-fno-rtti",
        "-fno-sized-deallocation", "-ffixed-x18", "-mbranch-protection=standard",
        "-Wall", "-Wextra", "-Werror",
        f"-I{lhdcv5_inc}",
        "-c", str(bt_dir / "vermeer_bt_a2dp_shim.cpp"), "-o", str(shim_obj),
    ], check=True)
    objs.append(str(shim_obj))

    unstripped = work / f"{BT_SHIM_SONAME}.unstripped"
    stripped = work / BT_SHIM_SONAME
    subprocess.run([
        "clang++", f"--target={TARGET}", "-fuse-ld=lld", "-nostdlib", "-shared",
        f"-Wl,-soname,{BT_SHIM_SONAME}", "-Wl,-z,now", "-Wl,-z,relro",
        "-Wl,--no-undefined", "-Wl,--build-id=sha1", "-Wl,--gc-sections",
        f"-L{stubs}", *objs,
        "-llog", "-lm", "-ldl", "-lc",
        "-o", str(unstripped),
    ], check=True)
    subprocess.run(["llvm-strip", "--strip-debug", "-o", str(stripped), str(unstripped)],
                   check=True)
    verify_abi(stripped, BT_SHIM_SONAME, BT_SHIM_EXPORTS)
    if not output.exists() or not filecmp.cmp(stripped, output, shallow=False):
        stripped.replace(output)


def build_btaudio_fix(bt_dir, output, work, stubs):
    obj = work / "vermeer_btaudio_fix.o"
    subprocess.run([
        "clang++", f"--target={TARGET}", "-std=c++17", "-ffreestanding",
        "-O2", "-fPIC", "-fno-exceptions", "-fno-rtti",
        "-fno-sized-deallocation", "-ffixed-x18", "-mbranch-protection=standard",
        "-Wall", "-Wextra", "-Werror",
        "-c", str(bt_dir / "vermeer_btaudio_fix.cpp"), "-o", str(obj),
    ], check=True)

    unstripped = work / f"{BTAUDIO_FIX_SONAME}.unstripped"
    stripped = work / BTAUDIO_FIX_SONAME
    subprocess.run([
        "clang++", f"--target={TARGET}", "-fuse-ld=lld", "-nostdlib", "-shared",
        f"-Wl,-soname,{BTAUDIO_FIX_SONAME}", "-Wl,-z,now", "-Wl,-z,relro",
        "-Wl,--no-undefined", "-Wl,--build-id=sha1",
        f"-L{stubs}", str(obj),
        "-llog", "-lc++", "-ldl", "-lc",
        "-o", str(unstripped),
    ], check=True)
    subprocess.run(["llvm-strip", "--strip-debug", "-o", str(stripped), str(unstripped)],
                   check=True)
    verify_abi(stripped, BTAUDIO_FIX_SONAME, BTAUDIO_FIX_EXPORTS)
    if not output.exists() or not filecmp.cmp(stripped, output, shallow=False):
        stripped.replace(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bt_dir", type=Path)
    parser.add_argument("--bt-shim", type=Path)
    parser.add_argument("--btaudio-fix", type=Path)
    args = parser.parse_args()
    if not args.bt_shim and not args.btaudio_fix:
        parser.error("Specify at least one of --bt-shim or --btaudio-fix")

    out_parent = (args.bt_shim or args.btaudio_fix).parent
    out_parent.mkdir(parents=True, exist_ok=True)
    if args.bt_shim:
        args.bt_shim.parent.mkdir(parents=True, exist_ok=True)
    if args.btaudio_fix:
        args.btaudio_fix.parent.mkdir(parents=True, exist_ok=True)

    with TemporaryDirectory(dir=out_parent, prefix=".bt-hal.") as tmp:
        work = Path(tmp)
        stubs = work / "stubs"
        stubs.mkdir()
        for soname, version_tag, symbols in STUBS:
            build_stub(stubs, soname, version_tag, symbols)

        sysinc = work / "sysinc"
        sysinc.mkdir()
        for name, content in FREESTANDING_HEADERS.items():
            (sysinc / name).write_text(content)

        if args.bt_shim:
            build_bt_shim(args.bt_dir, args.bt_shim, work, stubs, sysinc)
        if args.btaudio_fix:
            build_btaudio_fix(args.bt_dir, args.btaudio_fix, work, stubs)


if __name__ == "__main__":
    main()
