# SPDX-License-Identifier: GPL-2.0-only
# Explicit inputs keep unrelated arm64 fragments out of the board build.
config_dir := $(root)/arch/arm64/configs
fragments := $(addprefix $(config_dir)/vermeer/,board.config soc.config power.config \
	storage.config connectivity.config usb.config input.config audio.config media.config \
	droidspace.config)
config := $(out)/.config
configure := $(root)/scripts/config --file $(config)

LTO ?= thin
ifneq ($(LTO),thin)
ifneq ($(LTO),none)
$(error LTO must be thin or none)
endif
endif

config: prepare-config
	@python3 "$(board)/scripts/config.py" merge "$(config)" "$(config_dir)/gki_defconfig" $(fragments)
ifeq ($(LTO),none)
	@$(configure) -d LTO_CLANG_THIN -e LTO_NONE
endif
ifeq ($(GKI_DDK_COMPAT),1)
	@$(configure) -e KASAN -e KASAN_HW_TAGS -e CFI_ICALL_NORMALIZE_INTEGERS \
		--set-val LOG_BUF_SHIFT $(LOG_BUF_SHIFT) --set-str LOCALVERSION "$(DDK_LOCALVERSION)"
	@cmdline=$$(sed -n 's/^CONFIG_CMDLINE="\(.*\)"$$/\1/p' "$(config)"); \
		case "$$cmdline" in *kasan=off*) ;; *) $(configure) --set-str CMDLINE "$$cmdline kasan=off";; esac
endif
ifneq ($(rom_layout),)
	@sed -i '/^CONFIG_CMDLINE=/s/ androidboot.fstab_suffix=vermeer / /' "$(config)"
endif
	@$(configure) $(if $(filter 1,$(split)),-e,-d) XIAOMI_VERMEER_VENDOR_BOOT
	@$(configure) $(if $(filter 1,$(VERMEER_DEBUG)),-e,-d) XIAOMI_VERMEER_DEBUG
	@$(configure) $(if $(filter 1,$(VERMEER_BOOT_LOG)),-e,-d) XIAOMI_VERMEER_BOOT_LOG
	@cp "$(config)" "$(out)/vermeer.requested"
	+$(kbuild) -s olddefconfig
	@python3 "$(board)/scripts/config.py" verify "$(config)" "$(out)/vermeer.requested" $(fragments)
ifeq ($(GKI_DDK_COMPAT),1)
	@grep -qx 'CONFIG_KASAN_HW_TAGS=y' "$(config)"
	@grep -qx 'CONFIG_CFI_ICALL_NORMALIZE_INTEGERS=y' "$(config)"
	@grep -qx 'CONFIG_LOG_BUF_SHIFT=$(LOG_BUF_SHIFT)' "$(config)"
	@grep -qxF 'CONFIG_LOCALVERSION="$(DDK_LOCALVERSION)"' "$(config)"
endif

.PHONY: check-board-off check-vermeer
check-board-off: toolchain
	+@bash "$(board)/scripts/check_board_off.sh" "$(config)"

# No device, ROM, toolchain download or build output required.
check-vermeer:
	@python3 -m unittest discover -b -s "$(board)/scripts"
	@bash "$(board)/scripts/test_walt_margin.sh"
	@bash "$(board)/scripts/test_wifi_wow.sh"
	@bash "$(board)/scripts/test_alt_pstore.sh"
	@bash "$(board)/scripts/test_perf.sh"
	@bash "$(board)/scripts/test_recovery_misc.sh"
	@bash "$(board)/scripts/test_bootscreen.sh"
	@bash "$(board)/scripts/test_speaker.sh"
	@python3 "$(board)/scripts/check_tree.py" $(fragments)
