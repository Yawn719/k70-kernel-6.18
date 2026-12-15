#!/usr/bin/env bash
# Compatibility entry point for existing build commands and logs.
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")" && pwd -P)
make -f "$root/build.mk" -j"${JOBS:-$(nproc)}" "$@" 2>&1 | tee "${BUILD_LOG:-$root/build.log}"
