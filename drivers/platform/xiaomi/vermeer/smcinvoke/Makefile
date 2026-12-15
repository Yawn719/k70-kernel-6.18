# SPDX-License-Identifier: GPL-2.0-only
obj-$(CONFIG_QCOM_SMCINVOKE) += smcinvoke_dlkm.o
smcinvoke_dlkm-objs := smcinvoke.o compat.o client_object.o
ccflags-y += -I$(src)/include -I$(src)/compat -I$(src)
ccflags-y += -Wno-error
