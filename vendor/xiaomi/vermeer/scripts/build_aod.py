# SPDX-License-Identifier: GPL-2.0-only
"""Link the OS4 AOD sensor client against vendor ABI stubs."""
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from build_bt_hal import TARGET, build_stub

LIBS = {
    "libc.so": ("LIBC", "__libc_init __stack_chk_fail _exit open close pread write "
                "clock_gettime poll strstr sscanf snprintf pthread_create memset"),
    "libhidlbase.so": ("", "_ZN7android8hardware22configureRpcThreadpoolEmb "
                       "_ZN7android8hardware17joinRpcThreadpoolEv"),
    "libsensorndkbridge.so": ("", "ALooper_prepare ALooper_pollOnce ALooper_wake "
                              "ASensorManager_getInstance ASensorManager_getDefaultSensor "
                              "ASensorManager_createEventQueue ASensorManager_destroyEventQueue "
                              "ASensorEventQueue_registerSensor ASensorEventQueue_disableSensor "
                              "ASensorEventQueue_getEvents"),
}


def build(source, output):
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory() as tmp:
        for name, (tag, functions) in LIBS.items():
            build_stub(Path(tmp), name, tag, functions.split())
        subprocess.run([
            "clang", f"--target={TARGET}", "-ffreestanding", "-fPIE", "-pie",
            "-Wall", "-Werror", "-O2", "-fstack-protector-strong", "-nostdlib",
            "-fuse-ld=lld", "-Wl,-z,now,-z,relro,-z,max-page-size=16384",
            source, *(Path(tmp) / lib for lib in LIBS), "-o", output,
        ], check=True)


if __name__ == "__main__":
    build(*map(Path, sys.argv[1:]))
