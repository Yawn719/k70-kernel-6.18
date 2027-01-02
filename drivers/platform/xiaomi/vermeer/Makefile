# SPDX-License-Identifier: GPL-2.0-only
obj-$(CONFIG_SND_SOC_QDSP6_APM_DAI) += audio.o
obj-y += boot.o mount.o storage.o display.o reboot.o compat.o probe.o
ifeq ($(CONFIG_ARM_SMMU)$(CONFIG_ARM_SMMU_QCOM)$(CONFIG_QCOM_SCM)$(CONFIG_DMABUF_HEAPS_SYSTEM),yyyy)
obj-y += gpu-secure.o
endif
ifeq ($(CONFIG_DMABUF_HEAPS_SYSTEM),y)
obj-y += dma-heap.o
endif
ifeq ($(CONFIG_F2FS_FS),y)
obj-y += mifs.o
endif
ifeq ($(CONFIG_DRM_MSM)$(CONFIG_DRM_MSM_KMS)$(CONFIG_DRM_CLIENT)$(CONFIG_FONT_8x16),yyyy)
obj-y += bootscreen.o
endif
obj-$(CONFIG_XIAOMI_VERMEER_DEBUG) += debug.o
ifeq ($(CONFIG_REGULATOR)$(CONFIG_TRACEPOINTS),yy)
obj-$(CONFIG_XIAOMI_VERMEER_DEBUG) += wcn-supply.o
endif
ifeq ($(CONFIG_TIMERFD)$(CONFIG_TRACEPOINTS)$(CONFIG_PM_SLEEP),yyy)
obj-$(CONFIG_XIAOMI_VERMEER_DEBUG) += timerfd.o
endif
ifeq ($(CONFIG_XIAOMI_VERMEER_DCVS),y)
obj-$(CONFIG_XIAOMI_VERMEER_DEBUG) += dcvs-debug.o
endif
obj-$(CONFIG_XIAOMI_VERMEER_DEBUG) += sleep-stats.o
ifeq ($(CONFIG_QCOM_SCM),y)
obj-$(CONFIG_XIAOMI_VERMEER_DEBUG) += cpuss-stats.o
endif
ifneq ($(filter y,$(CONFIG_XIAOMI_VERMEER_BOOT_LOG) $(CONFIG_XIAOMI_VERMEER_ALT_PSTORE)),)
obj-y += bootlog.o
endif
ifeq ($(VERMEER_KIWI_MODE1),1)
CFLAGS_bootlog.o += -DVERMEER_KIWI_MODE1
endif
ifneq ($(CONFIG_XIAOMI_VERMEER_VENDOR_BOOT),y)
$(obj)/mount.o: $(objtree)/vermeer-assets/vendor-overlay.erofs
$(obj)/boot.o: $(objtree)/vermeer-assets/vermeer.dtb
endif

obj-$(CONFIG_QCOM_SMCINVOKE) += smcinvoke/
obj-$(CONFIG_GOODIX_FOD) += goodix_fod.o
obj-$(CONFIG_XIAOMI_VERMEER_ADSPRPC_COMPAT) += adsprpc_compat.o
obj-$(CONFIG_XIAOMI_VERMEER_ADSPRPC_COMPAT) += cdsprm.o
obj-$(CONFIG_XIAOMI_VERMEER_PCIE) += pwrctrl.o
obj-$(CONFIG_PCIE_QCOM_VERMEER_DRV) += pcie-qcom-vermeer.o pcie-rc0.o tcsrcc.o
ifeq ($(VERMEER_KIWI_FAST_PM),1)
CFLAGS_pcie-qcom-vermeer.o += -DVERMEER_KIWI_FAST_PM=1
endif
obj-$(CONFIG_COMMON_CLK) += clock.o
ifneq ($(CONFIG_CFG80211),)
obj-y += wifi.o
endif
obj-$(CONFIG_SUSPEND) += suspend.o
ifeq ($(CONFIG_USB_F_FS),y)
obj-$(CONFIG_SUSPEND) += adb.o
endif
obj-$(CONFIG_XIAOMI_VERMEER_IR) += vermeer-ir.o
ifeq ($(CONFIG_QCOM_STATS),y)
obj-y += stats-pm.o
ifeq ($(CONFIG_QCOM_RPMHPD),y)
obj-y += stats-domain.o
endif
obj-$(CONFIG_SUSPEND) += lpass.o
endif
obj-$(CONFIG_XIAOMI_VERMEER_NFC) += nxp/
obj-$(CONFIG_ANDROID_VENDOR_HOOKS) += iorap.o
obj-$(CONFIG_XIAOMI_VERMEER_MILLET) += millet.o
ifeq ($(CONFIG_NF_SOCKET_IPV4)$(CONFIG_NF_SOCKET_IPV6),yy)
obj-y += minet.o
endif
obj-$(CONFIG_CPU_FREQ_GOV_WALT) += perf.o
obj-$(CONFIG_XIAOMI_VERMEER_THERMAL) += thermal.o
obj-$(CONFIG_MEMCG_V1) += perf_helper.o
ifeq ($(CONFIG_INET)$(CONFIG_NETFILTER),yy)
obj-y += miicmp.o
endif
ifeq ($(CONFIG_CPU_FREQ_GOV_WALT)$(CONFIG_CPUSETS),yy)
obj-y += migt.o metis.o
endif
obj-y += exception.o
obj-$(CONFIG_PROC_FS) += mi_log.o
ifeq ($(CONFIG_ANDROID_VENDOR_HOOKS)$(CONFIG_PROC_FS),yy)
obj-y += mi_freqwdg.o
endif
ifeq ($(CONFIG_SCSI_UFSHCD)$(CONFIG_ANDROID_VENDOR_HOOKS),yy)
obj-y += mi_memory.o
endif
ifeq ($(CONFIG_GUNYAH)$(CONFIG_QCOM_SCM)$(CONFIG_QCOM_MDT_LOADER),yyy)
obj-y += cpusys_vm.o cpusys_device.o
obj-$(CONFIG_XIAOMI_VERMEER_DEBUG) += guest_log.o
endif
ifeq ($(CONFIG_GUNYAH),y)
obj-y += gh_legacy.o gh_call.o
endif
ifeq ($(CONFIG_TOUCHSCREEN_GOODIX_BERLIN_CORE),y)
obj-y += gt9916.o
endif
ifeq ($(CONFIG_SM_CAMCC_8550),y)
obj-y += camcc.o
endif
ifeq ($(CONFIG_SM_VIDEOCC_8550),y)
obj-y += videocc.o
endif
ifeq ($(CONFIG_QCOM_RPMH),y)
obj-$(CONFIG_XIAOMI_VERMEER_DEBUG) += rpmh-debug.o
endif
ifeq ($(CONFIG_SM_GCC_8550),y)
obj-y += gcc.o
endif
ifeq ($(CONFIG_ARM_SMMU),y)
obj-y += smmu-window.o
endif
ifeq ($(CONFIG_ARM_SMMU)$(CONFIG_ARM_SMMU_QCOM)$(CONFIG_QCOM_SCM),yyy)
obj-y += smmu-pool.o
endif
ifeq ($(CONFIG_DRM_MSM)$(CONFIG_DRM_MSM_KMS),yy)
obj-y += sde.o
endif
ifeq ($(CONFIG_USB_DWC3_QCOM),y)
obj-y += usb-session.o
endif
ifeq ($(CONFIG_QCOM_IPA)$(CONFIG_RMNET),yy)
obj-y += ipa.o
endif
obj-$(CONFIG_VERMEER_EARLY_FB) += vermeer_earlyfb.o
