erofs-utils binaries for the DDK-compatible build

These are `fsck.erofs`, `mkfs.erofs` and `dump.erofs` from Ubuntu's
`erofs-utils` package (with `libdeflate.so.0`), vendored so `./build.sh`
works without a system-wide install.

- Upstream: https://git.kernel.org/pub/scm/linux/kernel/git/xiang/erofs-utils.git
- License: GPL-2.0
- Requires glibc 2.38 or newer; on older systems install `erofs-utils`
  from the distribution instead, or set `EROFS_TOOLS` to that install.
