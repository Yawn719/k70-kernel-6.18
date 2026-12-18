#!/usr/bin/env python3
"""Split reference/original.config into arch/arm64/configs/vermeer_defconfig
plus per-subsystem fragments under arch/arm64/configs/fragments/."""
import os
import re
import sys

root = os.path.abspath(os.path.join(os.path.dirname(__file__)))
src = os.path.join(root, "reference", "original.config")
cfgdir = os.path.join(root, "arch", "arm64", "configs")
fragdir = os.path.join(cfgdir, "fragments")
os.makedirs(fragdir, exist_ok=True)

# (fragment, regex) in priority order; first match wins
RULES = [
    ("vermeer_tee.config",          r"CONFIG_(QCOM_SCM|QCOM_SMCINVOKE|SMCINVOKE|TEE|OPTEE|QSEECOM|QCOM_HWKM|HWKM|QCOM_ICE|QCOM_TME|TRUSTY|QCOM_QSEE|KEYSTORE|DM_VERITY|QCOM_SEC)"),
    ("vermeer_display.config",      r"CONFIG_(DRM|FB|BACKLIGHT|PANEL|MIPI|DSI|DPU|GPU|MSM_|QCOM_.*(DISP|MDSS|ADRP|SDE))"),
    ("vermeer_camera.config",       r"CONFIG_(CAMERA|CAM_|VIDEO|MEDIA|ISP|CCI|CSIPHY|EVA|SYNX|IPA|QCOM_.*CAM)"),
    ("vermeer_audio.config",        r"CONFIG_(SND|SOUND|SLIMBUS|Q6|AUDIO|AW88261|WCD|MBHC|QCOM_.*AUDIO|QCOM_.*ADSP|QCOM_.*LPASS)"),
    ("vermeer_connectivity.config", r"CONFIG_(WLAN|WIRELESS|ATH|BT_|BLUETOOTH|NFC|RFKILL|MAC80211|CFG80211|CNSS|QCA|WCN|MTK|QRTR|RPMSG|REMOTEPROC|RPMSG_QCOM|GLINK)"),
    ("vermeer_storage.config",      r"CONFIG_(UFS|MMC|SCSI|F2FS|EROFS|FUSE|DM_|BLK_DEV|VERITY|PARTITION|SDHCI|NVME|ZRAM|ZSMALLOC|LZ4|ZSTD|CRYPTO_LZO)"),
    ("vermeer_input.config",        r"CONFIG_(INPUT|TOUCH|KEYBOARD|HID|VIBRATOR|GPIO_KEYS|SENSORS|IIO|HALL)"),
    ("vermeer_power.config",        r"CONFIG_(REGULATOR|MFD|THERMAL|CLK|INTERCONNECT|PMIC|RPMH|CPU_FREQ|DEVFREQ|PM_|SUSPEND|OPP|ENERGY_MODEL|QCOM_.*(CLK|RPMH|PDC|SPMI|GENI|PD))"),
    ("vermeer_usb.config",          r"CONFIG_(USB|TYPEC|EXTCON|CHARGER|POWER_SUPPLY|DWC3|U_SERIAL|GADGET)"),
    ("vermeer_net.config",          r"CONFIG_(NET|INET|IPV6|PACKET|BRIDGE|TUN|VETH|XFRM|NF_|IP_NF|IP6_NF|VSOCK|UNIX|BT=|CAN=|PPP)"),
]

buckets = {name: [] for name, _ in RULES}
buckets["BASE"] = []
skipped = []

with open(src, "r", encoding="utf-8", errors="replace") as fh:
    lines = fh.read().splitlines()

for line in lines:
    s = line.strip()
    if not s:
        continue
    if not s.startswith("CONFIG_"):
        if s.startswith("#"):
            sym = re.search(r"CONFIG_[A-Za-z0-9_]+", s)
            s = sym.group(0) + " is not set" if sym else s
        else:
            skipped.append(line)
            continue
    placed = False
    for name, rx in RULES:
        if re.search(rx, s):
            buckets[name].append(line)
            placed = True
            break
    if not placed:
        buckets["BASE"].append(line)

HDR = (
    "#\n"
    "# {title}\n"
    "#\n"
    "# Split out of reference/original.config for vermeer (Redmi K70 / SM8550).\n"
    "# Applied automatically by build.sh after vermeer_defconfig.\n"
    "#\n\n"
)

with open(os.path.join(cfgdir, "vermeer_defconfig"), "w", encoding="utf-8") as fh:
    fh.write(HDR.format(title="Vermeer base defconfig (generic + everything not owned by a driver fragment)"))
    fh.write("\n".join(buckets["BASE"]) + "\n")

names = []
for name, _ in RULES:
    body = buckets[name]
    if not body:
        continue
    names.append(name)
    with open(os.path.join(fragdir, name), "w", encoding="utf-8") as fh:
        fh.write(HDR.format(title="Vermeer driver fragment: " + name))
        fh.write("\n".join(body) + "\n")

total = sum(len(v) for v in buckets.values())
print(f"source lines: {len(lines)}  placed: {total}  skipped: {len(skipped)}")
for k in ["BASE"] + names:
    print(f"  {k:30s} {len(buckets[k]) if k != 'BASE' else len(buckets['BASE'])}")
if skipped:
    print("skipped sample:", skipped[:5])
