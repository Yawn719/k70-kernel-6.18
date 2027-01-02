# EROFS tools for Vermeer

[ACK android17-6.18-lts @ 9a2b741e3933](https://android.googlesource.com/kernel/common/+/9a2b741e393318774a1b39b2dbc293e0415e9219) · [AGENTS.md](../../AGENTS.md)

Record the host tool version separately from the kernel revision. Verify the generated overlay with the same ROM and build options.

The [board build](../../vendor/xiaomi/vermeer/build/toolchain.mk) uses the bundled prefix when available. To choose another prefix set `EROFS_TOOLS=/path/to/prefix` with a `bin/` directory and optional `lib/`. The build appends bin to PATH and prepends lib to LD_LIBRARY_PATH. Check for earlier system executables when comparing tool versions.

## Host requirements

Use a Linux filesystem that preserves ownership, modes, extended attributes and SELinux labels. The bundled Ubuntu x86-64 binaries require glibc 2.38 or newer and include libdeflate.so.0. On other hosts use native erofs-utils with Zstandard and xattr support. The `erofs-tools` target can invoke apt-get when required binaries are missing.

## Build and verification

| Tool | Operation |
| --- | --- |
| `dump.erofs` | Read individual init files, vendor declarations and modules with `--cat --path=…` |
| `fsck.erofs` | Extract with `--xattrs` and validate the rebuilt filesystem |
| `mkfs.erofs` | Pack the overlay with Zstandard level 12 and 4 KiB clusters, or level 19 and 256 KiB clusters with the optional SurfaceFlinger library. Both use a fixed UUID and timestamp zero |

After the default DDK build, run `make -f build.mk verify-modules` with the same ROM, output directory and options. If metadata restoration fails, check host permissions and filesystem support before retrying. Preserve `security.selinux` labels. See the [board guide](../../vendor/xiaomi/vermeer/README.zh-CN.md) and [maintenance rules](../../AGENTS.md).

## Redistribution

[erofs-utils sources](https://git.kernel.org/pub/scm/linux/kernel/git/xiang/erofs-utils.git) are distributed under GPL-2.0. [libdeflate](https://github.com/ebiggers/libdeflate) has its own MIT license. Preserve the applicable license and distribution requirements when replacing binaries.
