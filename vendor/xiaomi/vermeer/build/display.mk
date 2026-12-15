# SPDX-License-Identifier: GPL-2.0-only
# Opt-in device maintenance only. Never run as part of image generation.
ADB ?= adb
.PHONY: repair-wqhd
repair-wqhd:
	@$(ADB) shell 'set -e; \
		test "$$(getprop ro.product.device)" = vermeer && \
		test "$$(getprop sys.boot_completed)" = 1 && \
		test "$$(getprop persist.sys.miui_resolution)" = 1440,3200,560 && \
		test "$$(wm size | head -1)" = "Physical size: 1440x3200" || \
			{ echo "Expected a fully booted Vermeer using WQHD+" >&2; exit 1; }; \
		saved=$$(settings get global display_size_forced); \
		case "$$saved" in \
			1080,2400) wm size reset ;; \
			""|null) echo "No saved size override" ;; \
			*) echo "Keeping custom size override" >&2; exit 1 ;; \
		esac; \
		saved=$$(settings get global display_size_forced); \
		case "$$saved" in ""|null) ;; *) exit 1 ;; esac; \
		wm size; wm density'
