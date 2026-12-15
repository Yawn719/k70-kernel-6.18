# SPDX-License-Identifier: GPL-2.0-only
TOOLCHAIN_ROOT ?= $(HOME)/toolchains
clang_name := clang-$(subst ",,$(CLANG_VERSION))
clang_dir := $(TOOLCHAIN_ROOT)/$(clang_name)
clang_repo := https://android.googlesource.com/platform/prebuilts/clang/host/linux-x86
EROFS_TOOLS ?= $(if $(wildcard $(root)/tools/erofs/bin/fsck.erofs),$(root)/tools/erofs,/root/tools/erofs)
export PATH := $(clang_dir)/bin:$(PATH):$(EROFS_TOOLS)/bin
ifneq ($(wildcard $(EROFS_TOOLS)/lib),)
export LD_LIBRARY_PATH := $(EROFS_TOOLS)/lib$(if $(LD_LIBRARY_PATH),:$(LD_LIBRARY_PATH))
endif
ifneq ($(shell command -v ccache),)
export CCACHE_COMPRESS := 1
export CC := ccache clang
export CXX := ccache clang++
export LD := ccache ld.lld
endif

.PHONY: toolchain erofs-tools
toolchain:
	@if ! clang --version 2>/dev/null | grep -Eq 'clang version (2[2-9]|[3-9][0-9])\.'; then \
		set -eu; mkdir -p "$(TOOLCHAIN_ROOT)"; \
		tmp=$$(mktemp -d "$(TOOLCHAIN_ROOT)/.clang.XXXXXXXX"); \
		trap 'rm -rf -- "$$tmp"' EXIT; \
		git clone --depth 1 --filter=tree:0 --sparse "$(clang_repo)" "$$tmp"; \
		git -C "$$tmp" sparse-checkout set "$(clang_name)"; \
		test -x "$$tmp/$(clang_name)/bin/clang"; \
		mv -T "$$tmp/$(clang_name)" "$(clang_dir)"; \
	fi
	@clang --version | head -1

erofs-tools:
	@if ! command -v fsck.erofs >/dev/null || ! command -v mkfs.erofs >/dev/null; then \
		apt-get update -qq && apt-get install -y -qq erofs-utils; \
	fi
