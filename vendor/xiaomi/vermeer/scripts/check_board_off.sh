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
if grep -E '^CONFIG_(.*VERMEER.*|CPU_FREQ_(DEFAULT_)?GOV_WALT|GOODIX_FOD|QCOM_SMCINVOKE)=[ym]' "$tmp/.config"; then
    echo 'Board options remained active with XIAOMI_VERMEER disabled' >&2
    exit 1
fi
if grep -qx 'CONFIG_FW_DEVLINK_SYNC_STATE_TIMEOUT=y' "$tmp/.config"; then
    echo 'Vermeer fw_devlink timeout remained active with XIAOMI_VERMEER disabled' >&2
    exit 1
fi
objects=(
    arch/arm64/gunyah/gunyah_hypercall.o drivers/virt/gunyah/{rsc_mgr,rsc_mgr_rpc}.o
    arch/arm64/kernel/setup.o fs/namespace.o fs/pstore/ram.o kernel/sys.o
    drivers/remoteproc/qcom_q6v5_pas.o drivers/usb/dwc3/{core,dwc3-qcom}.o
    drivers/pci/controller/dwc/pcie-qcom.o drivers/phy/qualcomm/phy-qcom-qmp-pcie.o
    drivers/clk/qcom/tcsrcc-sm8550.o drivers/interconnect/qcom/{bcm-voter,icc-rpmh,sm8550}.o
    drivers/soc/qcom/{rpmh,rpmh-rsc,qcom_stats}.o
    drivers/thermal/thermal_core.o drivers/firmware/qcom/qcom_scm.o
    drivers/interconnect/debugfs-client.o
    drivers/clk/qcom/{dispcc,gpucc}-sm8550.o
    drivers/cpufreq/freq_table.o
    drivers/gpu/drm/msm/{msm_kms,msm_gpu,msm_gpu_devfreq,msm_ringbuffer,msm_gem_submit,msm_gem_vma}.o
    drivers/gpu/drm/msm/adreno/a6xx_gpu.o
    drivers/gpu/drm/drm_atomic_helper.o drivers/gpu/drm/msm/disp/dpu1/{dpu_encoder_phys_cmd,dpu_plane}.o
    drivers/md/dm.o drivers/gpu/drm/msm/dsi/dsi_host.o
    drivers/gpu/drm/msm/dsi/phy/dsi_phy_7nm.o
    block/blk-core.o block/partitions/core.o drivers/block/brd.o
    drivers/input/touchscreen/goodix_berlin_core.o
    drivers/media/platform/qcom/camss/camss-csid-gen3.o
    drivers/media/platform/qcom/camss/camss-csiphy-3ph-1-0.o
    drivers/base/firmware_loader/main.o drivers/bluetooth/hci_qca.o
    net/qrtr/mhi.o net/ipv4/inet_connection_sock.o
    net/mac80211/{mlme,pm}.o net/bluetooth/hci_sock.o net/netfilter/xt_TCPMSS.o
    drivers/net/wireless/ath/ath12k/pci.o
    drivers/net/wireless/ath/ath12k/{mhi,wow,mac,wmi,dp_tx}.o sound/soc/qcom/sc8280xp.o
    sound/soc/qcom/qdsp6/q6apm-dai.o
    sound/soc/qcom/qdsp6/topology.o sound/soc/codecs/aw88261.o kernel/sched/{build_utility,fair}.o
)
make -s O="$tmp" ARCH=arm64 LLVM=1 "${objects[@]}"
llvm-nm -A -u "${objects[@]/#/$tmp/}" > "$tmp/imports"
if grep -E '[[:space:]]U vermeer_' "$tmp/imports"; then
    echo 'Shared objects reference a Vermeer driver while the board is disabled' >&2
    exit 1
fi
printf 'Built %s shared objects with XIAOMI_VERMEER disabled\n' "${#objects[@]}"
