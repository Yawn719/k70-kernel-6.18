# SPDX-License-Identifier: GPL-2.0-only
ccflags-y += -I$(src)/uapi -I$(srctree)/drivers/misc/smcinvoke
ccflags-y += -I$(srctree)/drivers/misc/smcinvoke/compat
ccflags-y += -DCONFIG_NXP_NFC_I2C=1
obj-y += vermeer-nxp-nfc.o
vermeer-nxp-nfc-y := nfc/ese_cold_reset.o nfc/common.o nfc/common_nxp.o nfc/common_qcom.o nfc/i2c_drv.o
