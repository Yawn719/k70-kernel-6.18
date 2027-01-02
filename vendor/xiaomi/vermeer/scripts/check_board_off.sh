#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Use a private object directory so a check cannot switch the release config.
set -euo pipefail
config=$(realpath "$1")
if [[ ! -s $config ]]; then
    echo "Missing $config. Run the config target with the same OUT_DIR first." >&2
    exit 1
fi
cd "$(dirname "$0")/../../../.."
tmp=$(mktemp -d "$(dirname "$config")/.board-off.XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
cp "$config" "$tmp/.config"
scripts/config --file "$tmp/.config" -d XIAOMI_VERMEER
make -s O="$tmp" ARCH=arm64 LLVM=1 olddefconfig
if grep -E '^CONFIG_(QCOM_SPMI_ADC5_GEN3|INPUT_QCOM_HV_HAPTICS|LEDS_QTI_FLASH|REGULATOR_WL2868C|QCOM_SMP2P_SLEEPSTATE|QCOM_TME_HWKM)=[ym]' "$tmp/.config"; then
    echo 'Vermeer peripheral options remained active with XIAOMI_VERMEER disabled' >&2
    exit 1
fi
if grep -E '^CONFIG_(.*VERMEER.*|CPU_FREQ_(DEFAULT_)?GOV_WALT|GOODIX_FOD|QCOM_SMCINVOKE)=[ym]' "$tmp/.config"; then
    echo 'Board options remained active with XIAOMI_VERMEER disabled' >&2
    exit 1
fi
objects=(
    drivers/power/reset/nvmem-reboot-mode.o drivers/i2c/busses/i2c-qcom-cci.o drivers/remoteproc/{qcom_q6v5,qcom_q6v5_pas}.o
    drivers/soc/qcom/{mdt_loader,llcc-qcom}.o drivers/gpu/drm/msm/adreno/adreno_gpu.o
    drivers/gpu/drm/drm_atomic_uapi.o drivers/gpu/drm/msm/adreno/adreno_device.o
    drivers/soundwire/qcom.o drivers/media/platform/qcom/camss/camss.o drivers/media/platform/qcom/camss/camss-{csiphy,csid,vfe,vfe-gen3,video}.o
    drivers/of/platform.o lib/kobject_uevent.o drivers/dma-buf/heaps/cma_heap.o
    drivers/net/ethernet/qualcomm/rmnet/{rmnet_handlers,rmnet_config,rmnet_vnd}.o drivers/pci/pwrctrl/core.o
    drivers/misc/fastrpc.o drivers/firmware/qcom/qcom_scm-smc.o
    drivers/scsi/{scsi_error,scsi_lib}.o drivers/usb/gadget/android_configfs_uevent.o
    drivers/bus/mhi/host/{init,main,pm,boot}.o net/qrtr/mhi.o
    arch/arm64/gunyah/gunyah_hypercall.o drivers/virt/gunyah/{rsc_mgr,rsc_mgr_rpc}.o
    arch/arm64/kernel/setup.o fs/namespace.o kernel/time/alarmtimer.o drivers/phy/qualcomm/phy-qcom-qmp-pcie.o fs/timerfd.o drivers/base/power/wakeup.o drivers/power/sequencing/pwrseq-qcom-wcn.o kernel/sys.o
    drivers/pci/pcie/aspm.o drivers/pci/controller/dwc/pcie-qcom.o
    drivers/pci/pwrctrl/pci-pwrctrl-pwrseq.o
    drivers/pmdomain/core.o drivers/clk/clk.o drivers/clk/qcom/gdsc.o
    drivers/irqchip/qcom-pdc.o
    drivers/pmdomain/qcom/rpmhpd.o drivers/soc/qcom/rpmh.o drivers/soc/qcom/rpmh-rsc.o drivers/soc/qcom/qcom_stats.o
    drivers/soc/qcom/{smp2p,socinfo}.o
    drivers/thermal/thermal_core.o drivers/firmware/qcom/{qcom_scm,qcom_tzmem}.o
    drivers/interconnect/debugfs-client.o drivers/interconnect/core.o
    drivers/clk/qcom/{gcc,dispcc,gpucc,camcc,videocc,tcsrcc}-sm8550.o
    drivers/cpufreq/freq_table.o
    drivers/gpu/drm/msm/{msm_kms,msm_gpu,msm_gpu_devfreq,msm_ringbuffer,msm_fb,msm_gem,msm_gem_submit,msm_gem_vma}.o
    drivers/iommu/arm/arm-smmu/arm-smmu.o
    drivers/iommu/arm/arm-smmu/arm-smmu-qcom.o drivers/usb/dwc3/{dwc3-qcom,gadget}.o drivers/net/ipa/ipa_modem.o
    drivers/gpu/drm/msm/adreno/{a6xx_gpu,a6xx_preempt}.o
    drivers/gpu/drm/drm_atomic_helper.o drivers/gpu/drm/msm/disp/dpu1/{dpu_encoder_phys_cmd,dpu_plane}.o
    drivers/gpu/drm/msm/disp/dpu1/{dpu_crtc,dpu_kms,dpu_hw_catalog,dpu_hw_ctl,dpu_hw_dspp}.o
    drivers/md/dm.o drivers/gpu/drm/msm/dsi/dsi_host.o
    drivers/gpu/drm/msm/dsi/phy/dsi_phy_7nm.o
    block/blk-core.o block/partitions/core.o drivers/block/brd.o drivers/dma-buf/heaps/system_heap.o
    drivers/input/touchscreen/goodix_berlin_{core,spi}.o
    drivers/media/platform/qcom/camss/camss-csid-gen3.o
    drivers/media/platform/qcom/camss/camss-csiphy-3ph-1-0.o
    drivers/base/firmware_loader/main.o drivers/bluetooth/hci_qca.o drivers/bluetooth/btqca.o
    net/ipv4/inet_connection_sock.o
    net/mac80211/{mlme,pm}.o net/bluetooth/hci_sock.o net/netfilter/xt_TCPMSS.o
    drivers/net/wireless/ath/ath12k/pci.o
    drivers/net/wireless/ath/ath12k/{mhi,wow,mac,wmi,dp_tx}.o sound/soc/qcom/sc8280xp.o
    sound/soc/qcom/qdsp6/q6apm-dai.o
    sound/soc/qcom/qdsp6/topology.o sound/soc/codecs/aw88261.o kernel/sched/{build_utility,fair}.o
)
make -s O="$tmp" ARCH=arm64 LLVM=1 "${objects[@]}"
llvm-nm -A -u "${objects[@]/#/$tmp/}" > "$tmp/imports"
if grep -E '[[:space:]]U (vermeer_|k70_dmabuf_|k70_trace_suspend_uevent|__tracepoint_vermeer_)' "$tmp/imports"; then
    echo 'Shared objects reference a Vermeer driver while the board is disabled' >&2
    exit 1
fi
printf 'Built %s shared objects with XIAOMI_VERMEER disabled\n' "${#objects[@]}"
