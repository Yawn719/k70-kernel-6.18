# EROFS tools for the Vermeer vendor overlay

The [board build](../../vendor/xiaomi/vermeer/build/toolchain.mk) appends `$(EROFS_TOOLS)/bin` to `PATH` and prepends its `lib` directory to `LD_LIBRARY_PATH` when present. The default is this directory when its binaries are available. An earlier system executable in `PATH` wins. Use `EROFS_TOOLS=/path/to/prefix` with a prefix containing `bin/` and, if needed, `lib/`.

| Program | Use in this repository |
| --- | --- |
| `bin/dump.erofs` | Read stock init files, vendor declarations and modules from packed images with `--cat --path=…` |
| `bin/fsck.erofs` | Extract the base overlay with `--xattrs` and check the rebuilt filesystem |
| `bin/mkfs.erofs` | Compress the overlay with Zstandard level 3, a fixed UUID and timestamp zero |

The included x86-64 Linux binaries came from Ubuntu's `erofs-utils` package and require glibc 2.38 or newer. `lib/libdeflate.so.0` is included for decompression. For other environments install compatible native tools with Zstandard and xattr support. If `fsck.erofs` or `mkfs.erofs` is missing, `make -f build.mk erofs-tools` can invoke `apt-get`.

Build on a Linux filesystem that can preserve file owners, modes and `security.selinux` attributes. Failures to restore metadata can make Android services unusable. Check the tool versions and build filesystem before retrying. Never discard the labels to make extraction succeed.

From the repository root, run `make -f build.mk OUT_DIR=out/os402 verify-modules` after a default DDK build. See [the board guide](../../vendor/xiaomi/vermeer/README.zh-CN.md) for packaging and [AGENTS.md](../../AGENTS.md) for change and validation rules.

[erofs-utils sources](https://git.kernel.org/pub/scm/linux/kernel/git/xiang/erofs-utils.git) are distributed under GPL-2.0. [libdeflate](https://github.com/ebiggers/libdeflate) has its own MIT license. Preserve the applicable license and distribution requirements when replacing binaries.
