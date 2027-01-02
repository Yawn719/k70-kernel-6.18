# Vermeer 外部模块、HAL 和厂商覆盖层

[ACK android17-6.18-lts @ 9a2b741e3933](https://android.googlesource.com/kernel/common/+/9a2b741e393318774a1b39b2dbc293e0415e9219) · [AGENTS.md](../../../AGENTS.md)

升级后用同一轮 Module.symvers 重建 DDK 模块。FastRPC 回归覆盖普通和兼容入口、中断重试、关闭后迟到回包以及 DSP 重启。

[项目构建指南](../../../README.zh-CN.md) · [维护规则](../../../AGENTS.md) · [模块构建清单](build/modules.mk) · [镜像构建规则](build/images.mk)

本目录把 ROM 提供的固件、外部驱动、HAL 和启动配置组合为 Vermeer 的厂商覆盖层。内核中的设备策略见[平台驱动](../../../drivers/platform/xiaomi/vermeer/)。构建从仓库根目录发起，默认 `GKI_DDK_COMPAT=1`。

| 检查对象 | 先查什么 |
| --- | --- |
| 外部模块 | [模块规则](build/modules.mk)中的依赖顺序、当轮 Module.symvers 和下方 22 个模块的来源 |
| 覆盖层 | [镜像规则](build/images.mk)、EROFS 标签、模块路径和 init 加载顺序 |
| Recovery 安装包 | [AnyKernel3](anykernel/README.md) 的槽位检查、载荷摘要和回退条件 |
| HAL 或待机回归 | 下方服务验证清单、[采集脚本](scripts/README.zh-CN.md)和[Kiwi 诊断](kiwi-fast-pm.zh-CN.md) |

调试版 Kiwi 的 `VERMEER_KIWI_FAST_PM=1` 同时传给 CNSS 与 qcacld。板级 DRV 下，RX 投递线程在 WoW 应答后、HIF 挂起前停止。快速路径收到 DRV_ENABLE 应答后沿用挂起前的 1 ms L1SS 等待预算，出现唤醒请求或硬件禁止条件即退出。回退时将 FAST_PM 和 MODE1 均设为 0，使用同轮内核和模块。详见[挂起时序](kiwi-fast-pm.zh-CN.md)。

Kiwi 共存与恢复测试要使用同轮内核、CNSS2 和 qcacld 模块。Wi-Fi 已绑定并允许运行时电源管理时，检查 WCN7850 初始化前后是否出现配对的 `KiwiCoex BT setup runtime get=0` 和 `runtime put`。Wi-Fi 关闭时单独开启蓝牙不应启动 WLAN。若出现 RDDM，保留 `Kiwi RDDM before reset`、`WLAN reset returned` 的 stage、重初始化结果及下一次 phy0 挂起记录。确认 Wi-Fi 重连、蓝牙音频、联网待机、闹钟及唤醒。

## 显示颜色与启动时钟

- [DSPP 颜色处理](../../../drivers/platform/xiaomi/vermeer/dpu-color.h)只匹配 Vermeer 和 SM8550 DPU。原子提交检查 1024 项 Gamma LUT，每两个样本组成一个 32 位字，按绿、蓝、红顺序写入 10 位值。PCC 回调设置顶层刷新后，同一 DSPP 的 Gamma 使用子块位 5。测试负数 CTM、清除 LUT、双混合器、息屏恢复和运行时掉电后的首次提交。面板 DDIC 的自动 Gamma 独立于 DSPP。
- [GPU 和显示分支](../../../drivers/platform/xiaomi/vermeer/clk-boot.h)在注册前使用各自的初始化副本。GPU HUB AON 不保留固件引用。其他选定分支只有在 CBCR 读取成功、使能位置位、时钟停止且 FSM 非 ON 时才跳过启动引用。[显示同步](../../../drivers/platform/xiaomi/vermeer/dispcc.h)先释放时钟引用，再同步电源域。排查黑屏时同时检查首次点亮和休眠恢复。
- [RC0 参考时钟](../../../drivers/platform/xiaomi/vermeer/tcsrcc.c)要求内建 TCSR 和 RPMh 时钟提供者。核对 `CONFIG_PCIE_QCOM_VERMEER_DRV`、控制器匹配及原始父时钟。仅 RC0 CLKREF 改用活动 XO，RC1 和其他输出继续使用原父时钟。检查提供者延迟探测、WLAN 挂起交接及恢复。

## 唤醒与休眠统计

- `qcom_smp2p` 绑定后，[平台通知回调](../../../drivers/platform/xiaomi/vermeer/probe.c)只处理带 `wakeup-source` 的 `qcom,smp2p` 节点。当前 DT 只标记 ADSP。解绑时撤销板级启用的唤醒源。复测时检查 ADSP 重绑、CDSP 与 modem 默认状态以及传感器唤醒。
- 内建 `QCOM_STATS` 时，[PM 回调](../../../drivers/platform/xiaomi/vermeer/stats-pm.c)负责 LPASS 投票和挂起前后统计。`lpass_auto` 参数仍属于 qcom_stats。调试版在 late/early 阶段采集需要 QMP 中断的记录。挂起中止也会走恢复路径，单凭 post_suspend 不能断言已进入低功耗状态。
- [域统计](../../../drivers/platform/xiaomi/vermeer/stats-domain.c)要求内建 `QCOM_RPMHPD`。ARC 输入代表请求，父子链路状态是分次采样。[PDC 路由](../../../drivers/platform/xiaomi/vermeer/pdc.h)只读检查映射与触发类型，不清除 pending 位。
- [SE9 红外驱动](../../../drivers/platform/xiaomi/vermeer/vermeer-ir.c)通过 SPI 回调接收 HAL 编码的波形。排障时检查节点匹配、驱动绑定和字符设备。

## 树内驱动匹配与诊断

- CAMSS 的 C-PHY 表、时钟上限处理和 `hf_0_mnoc` 带宽覆盖要求根节点匹配 `xiaomi,vermeer`，控制器匹配 `qcom,sm8550-camss`。核对实际加载的 DT 和相机驱动，再检查流启停、运行时恢复和 IRQ 屏蔽。DDK 相机使用独立路径。
- RMNET 在注册前选择 RTNL 校验策略。创建链路必须带 MUX ID，Vermeer 更新已有链路时允许只传 flags。检查第二条链路是否保留端口格式、桥接断开是否释放对端。虚拟网卡和 IPA 共用私有 ioctl 定义。
- GT9916 在配置输入设备时读取专家参数，数组长度必须匹配且每项不超过 7。SoC 平台属性通过 `custom_attr_group` 注册，字段缺失时检查 SMEM 长度和机器匹配。

## 驱动回调与回归检查

| 路径 | 调用边界与复测 |
| --- | --- |
| [GT9916](../../../drivers/platform/xiaomi/vermeer/gt9916.c) | 内建 Berlin 核心同时匹配 Vermeer 和 GT9916 后提供小米触控接口。确认 `goodix_ts`、十倍坐标、指纹区多指抬起、息屏单双击、复位后模式恢复及异步唤醒。IRQ 校验和挂起锁存仍由核心处理 |
| [GCC](../../../drivers/platform/xiaomi/vermeer/gcc.c)、[CAMCC](../../../drivers/platform/xiaomi/vermeer/camcc.c)、[VIDEOCC](../../../drivers/platform/xiaomi/vermeer/videocc.c) | 使用内建控制器。GCC 注册前核对 USB、UART、PCIe 和 UFS 的交接条件。相机和视频在注册前选择 RCG2 硬件控制，注册后用 CCF notifier 调压。复测预览、录像、编解码、升降频及中止回滚。可对照 `clk:clk_set_rate` 与 `video_last_err` |
| [RPMh 诊断](../../../drivers/platform/xiaomi/vermeer/rpmh-debug.c) 和 [PM 重试](../../../drivers/soc/qcom/rpmh-vermeer.c) | RSC 在 prepare 停止定时器和工作，suspend_late、resume_early 与 complete 处理已锁存中断。调试版在缓存锁内取样，恢复后输出。核对 MC0 投票、挂起中止、迟到 IRQ 和解冻重投。槽位等待、超时命令副本和控制寄存器限时回读由 rpmh-vermeer.c 管理。RSC 持锁认领槽位并处理触发、完成和回滚。复测竞争者先取得槽位时的剩余超时 |
| [adsprpc](../../../drivers/platform/xiaomi/vermeer/adsprpc_compat.c) | 原生和兼容入口共用会话创建。Vermeer 用户态请求允许原地冻结，其他机器使用可中断等待。核对解冻后监听调用未重发，CDSP 发送失败与回包竞争时只归还一次传输引用。测试会话耗尽和 CDSP 关闭时的客户端 ID。测试 ADD_PAGES 的分配和 fd 两条路径。只有本地缓冲区未命中才查 fd 映射。DSP 返回错误后确认能重试，覆盖重复映射、关闭和远端重启 |
| [IPA](../../../drivers/platform/xiaomi/vermeer/ipa.c) | 仅在 Vermeer 和内建 IPA、RMNET 组合启用 netmgrd 接口。启动时检查 17 条静态链路，复测重复 ADD_MUX、QMAP v5 校验和、调制解调器重启及 DMA 超时。ioctl 沿用调用方的 RTNL，启动建链自行加锁 |
| [DWC3 会话](../../../drivers/platform/xiaomi/vermeer/usb-session.c) | 内建 QCOM 控制器匹配 SM8550 和 Vermeer。核对六路时钟顺序、已配置设备与 PMIC 在线状态。s2idle 在 suspend 再次确认在线并设置唤醒 IRQ。核对其他设备中止挂起后解除唤醒，设置失败时不保留 IRQ。分别测试拔线、恢复失败后重新绑定和角色切换 |
| [SMMU 窗口](../../../drivers/platform/xiaomi/vermeer/smmu-window.c) 与[安全页表](../../../drivers/platform/xiaomi/vermeer/smmu-pool.c) | 检查上下文节点、VMID 和 DMA 地址池。复测 CVP、4K P010 并发解码和安全播放。检查页表预分配、补充失败与映射回收，禁止以关闭隔离排障 |
| [安全显示](../../../drivers/platform/xiaomi/vermeer/sde.c) | 通过 DPU 提交前后回调跟踪各 CRTC 的相机与像素状态。禁止普通、安全像素与安全相机平面混用。安全相机地址上界允许最后一个字节为 0xffffffff。测试预览切换、SCM 失败后 SID 恢复、退出与重新绑定。解绑后 attach 应返回 `-ENODEV` |
| [平台通知](../../../drivers/platform/xiaomi/vermeer/probe.c) | LLCC 绑定成功时记录早期摘要。仅原生 `i2c-qcom-cci` 绑定后请求自动挂起，厂商 `qcom,cci` 节点不保证绑定该驱动。调试版通过 `android_vh_rproc_recovery` 采样，需结合最终运行状态判断恢复结果 |

重启模式通过 Vermeer 的 `reboot-mode` 节点选择单字节写入回调。更换 PMIC 或 DT 时先确认 NVMEM 单元长度、位域及通知优先级。设备重启验证需要单独授权。

## 构建与核验

打包覆盖层时，erofs-utils 1.9 的 Zstd 初始化会固定输出两条关于 fitblk 和未对齐压缩的提示。`overlay.py` 仅在 mkfs 成功时略去这两条原文，其他诊断照常输出。失败时保留完整标准错误。含可选 SurfaceFlinger 库或 clvk 时使用 256 KiB Zstd 压缩簇。生成后报告 ram15 剩余容量，超过 64 MiB 时终止打包。

在仓库根目录执行，替换为对应的官方全量 OTA。每个版本使用独立输出目录。

```bash
ROM=/path/to/vermeer-full-ota.zip
OUT=out/os402-debug
args=(ROM_ZIP="$ROM" OUT_DIR="$OUT")
make -f build.mk -j"$(nproc)" "${args[@]}"
make -f build.mk "${args[@]}" verify-boot verify-modules
```

仅编译模块可指定 `vendor-modules`，仅生成覆盖层可指定 `overlay`。这两步不会替你重新打包已有启动镜像。发布前运行上面的完整构建和校验。

1. `kernel` 生成 `vmlinux.symvers`，默认构建还将其复制为 `Module.symvers`。单独运行 `modules_prepare` 无法提供导入符号的 CRC。
2. `build/modules.mk` 通过 `M=` 指向源码，`MO=` 指向 `OUT_DIR/vendor-modules/<目录名>`。`cam_generated_h` 也在输出目录内生成。模块间通过 `KBUILD_EXTRA_SYMBOLS` 使用本轮依赖的 `Module.symvers`。
3. [overlay.py](scripts/overlay.py) 在临时目录提取基础 EROFS，按 `release_modules` 选择并去除模块调试段，更新 HAL、属性、挂载表和 init 配置，再生成 `OUT_DIR/gki-ddk-assets/vendor-overlay.erofs`。
4. [verify_modules.py](scripts/verify_modules.py) 从 EROFS 逐个读回 `.ko`，与同一构建使用 `llvm-strip --strip-debug` 处理后的文件逐字节比对。随后检查 `vermagic` 的内核版本、`aarch64`、`modversions` 和导入符号 CRC，拒绝重复提供者或找不到的导入。`verify-boot` 再核对启动镜像携带的 DTB 和覆盖层。

有配套 `vendor.img` 时，`overlay.py` 逐条读取 `/etc/fstab.qcom` 的 `/data` 挂载选项。仅从第四列导入 `discard` 或 `nodiscard`、`gc_merge` 或 `nogc_merge` 及 `atgc`，缺省时沿用板级值。重复、冲突或带值的同名开关会导致构建失败。加密、配额、检查点和格式化权限由第五列的独立校验控制。`verify-boot` 将覆盖层中的 `/data` 条目与同版输入生成的结果逐项比对。

## 十个构建目录与二十二个发布模块

表中省略 `.ko` 后缀。两份 IPA 快照能分别生成同名模块，打包清单指定每个文件的来源。不要把两个构建目录的产物简单合并。

| 源码目录 | 放入 EROFS 的模块 | 构建依赖 |
| --- | --- | --- |
| [network/wlan/platform](modules/network/wlan/platform/) | `wlan_firmware_service`、`cnss_plat_ipc_qmi_svc`、`cnss_utils`、`cnss_prealloc`、`cnss_nl`、`cnss2` | 内核 |
| [network/wlan/qcacld-3.0](modules/network/wlan/qcacld-3.0/) | `kiwi_v2` | platform |
| [network/ipa-nov28](modules/network/ipa-nov28/) | `ipa_fmwk`、`ipa_clientsm`、`ipanetm`、`rmnet_ctl`、`rndisipam` | 内核 |
| [network/ipa-dec04](modules/network/ipa-dec04/) | `gsim`、`ipam`、`rmnet_core` | 内核 |
| [media/synx](modules/media/synx/) | `qcom_ipc_lite`、`synx-driver` | 内核 |
| [media/cameralog](modules/media/cameralog/) | `cameralog` | 内核 |
| [media/mmrm](modules/media/mmrm/) | `msm-mmrm` | 内核 |
| [media/camera](modules/media/camera/) | `camera` | MMRM、Synx、CameraLog |
| [media/eva](modules/media/eva/) | `msm-eva` | MMRM、Synx |
| [media/video](modules/media/video/) | `msm_video` | MMRM |

IPA 安装到 `/ipa_modules`，相机与多媒体模块安装到 `/camera_modules`。Camera 使用 `CONFIG_ARCH_KALAMA=y`、`BOARD_PLATFORM=kalama`、`CAM_VERMEER_ONLY` 和项目的兼容头。`check-camera` 还会检查 Synx 注册与注销的实际导入。Camera 与 EVA 沿用 `-fstrict-flex-arrays=0` 和局部 sanitizer 兼容参数。不要把外部模块的编译例外扩展到公共内核。

历史 IPA 输入来自 [LineageOS SM8550 modules](https://github.com/LineageOS/android_kernel_xiaomi_sm8550-modules/tree/92a9fde479d3262da080cfd28bab0775b0da500a) 与 [MiCode Vermeer](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/tree/53ef33eacdc4f7ac737451e4cfc91963d59e3956)。相机组源自早期 #267 构建源码，#270 r4 使用该组模块。[历史清单](reference/release-modules.tsv) 保留 6.18.32 的文件、依赖和哈希，当前发布以本轮符号表和 EROFS 回读结果为准。

### OS4 启动时序

在 OS4.0.2.0.XNKCNXM 上，正常启动在 `fs` 挂载固件后，由 `post-fs` 执行 `exec_start vendor.modprobe`。关机充电在挂载充电固件后执行同一命令。充电转正常启动时，若 `vendor.all.modules.ready=1` 则跳过重复加载。init 直接等待这项一次性服务结束，服务超时设为 45 秒。若内核中的模块初始化陷入不可中断等待，超时不能保证立即退出。

加载脚本最多等待 IPA 固件 200 次，每次 100 毫秒。固件可见后先加载 IPA，再加载媒体模块。检查 `VERMEER MODPROBE` 的逐项返回码。IPA 失败后仍尝试加载媒体模块，但不发布就绪属性，依赖该属性的 WLAN 等服务可能不可用。单个媒体模块失败不阻止后续加载。

IPC Lite 和 EVA 在工作队列注册 RPMSG 驱动。模块插入成功后还要检查 /sys/bus/rpmsg/devices/ 下 ipcliteglink-apps-dsp 和 cvp-glink-apps-dsp 的 driver 链接。用 init 日志分别核对 vendor.modprobe、restorecon 和 vendor.vermeer-wlan 时长，并实测蜂窝数据、相机、录像、Wi-Fi 和关机充电。

使用 OS4.0.2.0.XNKCNXM 的 system-init.rc 和配套 vendor 覆盖层时，保留原厂 post-fs-data 的 `restorecon --recursive --skip-ce /data` 和子目录专项处理。启动镜像校验要求该递归命令恰好出现一次。开机检查 /proc/1/cgroup 和 vendor.ipacm 各线程的 cgroup，核对移动数据和解锁后的应用访问。

### Kiwi v2

7 个 WLAN 模块包含在 22 个发布模块中。固件诊断默认 `VERMEER_KIWI_MODE1=0`。调试版默认 `VERMEER_KIWI_FAST_PM=1`，普通版为 0。此项同时选择 RC0 和 CNSS 的初值，参见[快速挂起预设](kiwi-fast-pm.zh-CN.md#快速挂起预设)。诊断包另建目录，沿用同一 ROM、构建号和调试开关执行镜像校验。验证时区分内核中的 RC0 参数、CNSS 挂起策略和 Kiwi 固件上报，三者分别记录。系统进入 s2idle 后，以 WAKE# 中断、RTC 和电源键记录判断唤醒来源，随后再关联 WMI 事件。


调试版用 KiwiRefs 对照 HIF 停止、CNSS 投票和 MHI 队列。恢复遇到 PRE_DETECT_QUIET 时检查 KiwiLink 的稳定失联判定及 PERST 后验证，详见[时钟对照与恢复诊断](kiwi-fast-pm.zh-CN.md#v10-时钟对照与恢复诊断)。

WCN7850 优先使用已配置的蓝牙地址。缺少地址属性且没有次级固件节点时，板级代码通过软件节点提供 `local-bd-address`，由 HCI 初始化流程处理默认地址。缺少序列号时固定回退地址可能重复，多机测试需确认地址唯一。调试版可按时间对齐 KiwiCoex 的运行时投票、KiwiSupply 供电事件和 RDDM 回调，并核对 WAKE# 状态。运行时 M3 发生故障时，恢复工作线程在链路可访问且系统未挂起时只读 BHI 执行环境和 BHIe 接收状态，轮询窗口为 500 ms，不主动请求 M0。

Vermeer RC0 的 LINK_DOWN 可与 RDDM 共用一次自动恢复机会。失联时先用根端本地状态确认链路丢失，保持旧映射并用 PERST 尝试恢复配置访问，详见 [隔离条件](kiwi-fast-pm.zh-CN.md#v9-链路失联与独立恢复)。

Vermeer RC0 的一次性自动恢复在主机停机、MHI 关闭和 DMA 停止复核后请求端点复位。缺少转储或 ELF 生成失败不阻断复位，停止 DMA 失败则中止恢复。RC0 保持 PERST 有效并确认链路断开，PCI 电源控制器借用原有 wlan 描述符释放并重新申请 WLAN 投票。pwrseq 通过引用计数保留蓝牙持有的共享单元。复位期间禁止总线主控，重新训练后校验 PCI 配置与 BAR，待 MHI 上下文与转储缓冲区就绪且执行环境为 PBL，才允许总线主控并启动 MHI。复位或训练失败会停止恢复，可能留下隔离的端点。不得单独替换不同轮次的 cnss2.ko。

使用本地 ELF 转储路径时，由 pwrseq 管理的 Kiwi 在自动恢复期间将独立的固件转储副本交给 devcoredump，随后继续恢复。请及时保存 devcd 数据，旧转储未释放时新副本可能被丢弃。主机转储仍按原路径等待。

模式 1 调试镜像使用 `VERMEER_DEBUG=1 VERMEER_KIWI_MODE1=1`，同时编入 Kiwi 发送和唤醒诊断以及内核保留区校验。使用同一轮的 boot 和 vendor_boot，具体字段见[中文构建指南](../../../README.zh-CN.md#wi-fi-启动与待机)。原 256 KiB 区域末尾的 16 字节用于启动标记、反码及阶段确认，新 panic 载荷上限相应减少 16 字节。恢复旧版满长记录时先还原启动时暂存的末尾字节，再检查原 CRC。

[OnePlusOSS SM8975](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8975/tree/b1a6ffbfd3a9feebc904fcbfbfd1226d2cd2b437/vendor/qcom/opensource/wlan)（分支 `oneplus/sm8975_c_17.0_oneplus_16`，固定提交 `b1a6ffbfd3a9feebc904fcbfbfd1226d2cd2b437`） 提供 platform、qcacld-3.0、qca-wifi-host-cmn、fw-api/fw 和 fw-api/hw/kiwi/v2。保留官方 api、cmn 相对链接，使用 Kbuild，不导入 Bazel 文件。用同一组构建参数执行 `make -f build.mk wlan` 会先构建平台模块。打包后由 `vendor_modprobe.sh vermeer-wlan` 依次加载 `/wlan_modules` 下的七个模块。Android 默认在 `vendor.all.modules.ready=1` 后启动，Skyward 等待固件目录就绪。

构建沿用 `MODNAME=kiwi_v2 DEVNAME=kiwi_v2 WLAN_CTRL_NAME=wlan WLAN_PROFILE=kiwi_v2`。本板沿用 DMA API，不接入厂商 IPA 数据通路或 WLAN 专用 SMMU S1 映射。除 IPA offload 外，`build/modules.mk` 也显式关闭 `IPA_OPT_WIFI_DP` 及其 CTRL、LOGGING 分支和 `ENABLE_SMMU_S1_TRANSLATION`、`SMMU_S1_UNMAP`。不启用 OnePlus 私有功能宏。

Vermeer Kiwi 的 DT `power-ctrl-mode = <2>` 由 PCI pwrseq 管理共享电源，CNSS 继续按 HOST 处理链路并注册恢复通知。系统 WoW 挂起时 RC0 跳过 MHI M3，noirq 保存 PCI 状态，恢复后清除临时标记。runtime PM 仍可使用 M3。主机测试不验证固件、WAKE#、漫游或耗电，需拔 USB 熄屏实测。

模块名映射为 `qca_cld3_kiwi_v2=kiwi_v2`。配置和 MAC 文件为 `wlan/qca_cld/kiwi_v2/WCNSS_qcom_cfg.ini`、`wlan/qca_cld/kiwi_v2/wlan_mac.bin`。CNSS 使用同一 ROM 的 modem 分区，默认请求 `kiwi/bd_n11.elf` 和 `kiwi/regdb_xiaomi.bin`。其他 SKU 需核对校准文件和地区法规。首次插入 cnss2 时传入 `bdf_name=<ELF 文件名> regdb_name=<数据库文件名>`，只填文件名，驱动添加 `kiwi/`。自动加载时在 [wlan.py](scripts/wlan.py) 的加载循环仅对 cnss2 添加参数，重新构建并校验镜像。参数加载后只读。

RC0 使用 SM8550 DesignWare 分离窗口，DBI 从 `0x60000000` 开始，ATU 从 `0x60001000` 开始，配置空间为 `0x60100000` 起的 1 MiB。使用时钟提供者和 OPP，不拼接 dm_core 或虚构 clock-frequency。端点通过 iommu-map 映射到 SID `0x1401`，沿用 DMA API。低地址 32 MiB 可复用 CMA 池用于固件内存，并非 IOVA 窗口。仅有旧式 iommu-group 的设备可回退读取 `qcom,iommu-dma-addr-pool`。

## ROM 与数据策略

配套的原厂 `init_boot.img` 和 `vendor_boot.img` 启用原厂挂载布局并保留 Boot Control 服务。提供同版本 `vendor.img` 时检查 Composer 和 Boot Control 服务路径及 VINTF。其同目录的 `system-init.rc` 用于保留原厂 APEX 激活次序。OS4.0.2.0 使用原厂版本属性、SELinux 类型与上下文，并补充本板的显示等规则。其他版本若出现服务声明或加密配置不匹配，应先核对目标 ROM 的实际内容。

- F2FS `/data` 必须使用预期的 userdata 设备和 `inlinecrypt`。`fileencryption`、`metadata_encryption`、`keydirectory` 逐项对照 ROM，并引入 `check`、`quota`、`checkpoint=fs`。普通挂载表不含 `formattable`。仅在 Android 首次挂载 vendor 且密钥目录为空或不存在、userdata 的前 1 MiB、2 MiB 处的 4 KiB 和末尾 4 KiB 均为零时，选择含此标志的 `fstab.blank`。metadata 必须是已挂载可写的同名 F2FS 分区。
- 拆分 DDK 的 `USERDATA_FSCOMPRESS=1` 只在配套 vendor 覆盖层的 `/data` 记录中请求 `fscompress`。该项属于第五列的 Android 文件系统管理标志，第四列仍按原厂的回收策略生成。`verify-boot` 检查两条记录及内置 F2FS 压缩和 LZ4 支持。该开关默认关闭，不授予格式化权限。现有卷和 Recovery 的独立 fstab 不会因此改变。
- EROFS 解包需要保留属主、权限及 `security.selinux`。脚本在已有 inode 上更新文件，新增文件继承同类文件标签，最后由 `fsck.erofs` 检查。依赖见 [工具说明](../../../tools/erofs/README.md)。
- 拆分模式把覆盖层加入 vendor_boot 的 platform ramdisk。独立模式在最后一次链接时嵌入内核。内核将其暂存到 `ram15`，当前容量上限为 64 MiB。`GKI_DDK_COMPAT=0` 使用基础 EROFS，无法代表当前模块组合。

## Android 服务与硬件验证

| 组件 | 构建和运行关系 | 需要实机检查 |
| --- | --- | --- |
| [Composer3](prebuilts/composer3-service) | 预编译 ARM64 PIE，来自旧 Route-B 覆盖层，保留缩放、60/90/120 Hz 适配，并修正自定义色轮 `0xFFRRGGBB` 色温的无符号判断。仓库没有服务的 C++ 源码，默认文件校验 SHA-256。`COMPOSER3_SERVICE` 可指定兼容的 AIDL Composer3 服务 | 首屏、旋转、三档刷新率、色温预设与色轮调节、熄屏恢复 |
| [DisplayFeature](prebuilts/displayfeature-service) | 预编译 ARM64 PIE，来自基础覆盖层，同步色彩模式与色温状态，并修正切换色彩风格（`mode=0/1/2`）时忽略负值 `0xFFRRGGBB` 色轮色温的问题。默认文件校验 SHA-256，可通过 `DISPLAYFEATURE_SERVICE` 覆盖 | 色彩风格切换、自定义色轮色温同步与重启恢复 |
| [N11 面板驱动](../../../drivers/gpu/drm/panel/panel-xiaomi-vermeer-n11.c) | 刷新率切换后按 ≥ 1 帧间隔恢复 Novatek 自动 Gamma 更新（`0xCC=0x00`），并在 `DBV <= 0x62`（98）边界切换 32-pulse 3840 Hz PWM 与 16-pulse EM 周期（含 LHBM 退出恢复） | 高/中/低亮度连续拖动色彩一致性、60/90/120 Hz 切换后低亮度 Gamma 与指纹 LHBM 恢复 |
| [Wi-Fi HAL](hal/wifi/vermeer_wifi_hal.cpp) | 通过 /dev/wlan 控制 Kiwi v2，匹配 ROM 哈希时加载厂商 HAL，否则使用 nl80211 回退。`WIFI_HAL_LIB` 可覆盖自动生成的 `libwifi-hal.so` | 双 WLAN、热点、MAC 随机化和待机重连 |
| [蓝牙与音频](hal/bluetooth/) | 生成 A2DP 软件编码适配库及 `audio.primary.kalama.so` 包装库，保留原始音频 HAL。使用 `BT_SHIM_LIB`、`BTAUDIO_FIX_LIB` 选择自定义输入 | 音频路由、通话切换、LHDC/LDAC 播放和重连 |
| [视频适配](hal/video/qc2.cpp) | `libvermeer_qc2.so` 使用当次内核导出的 DMA-BUF UAPI，配合线性 NV12，统一编码器预处理插件路径 | 编解码、首帧和长时间录制 |

[Kalama 启动加速](../../../drivers/platform/xiaomi/vermeer/perf.c) 按 `OS4.0.2.0.XNKCNXM` 的 `/vendor/etc/perf/targetresourceconfigs.xml` 提供三个节点。仅在 Vermeer 启用 WALT 时注册，初始没有加速请求。

- `/proc/sys/walt/sched_boost` 接受 `1`、`2`、`3`，相应负数释放一次请求，`0` 清空，读回当前优先级最高的模式（1 优先）。这是本板的兼容映射。模式 1 作用于 `top-app`，模式 2 只处理其中有近期 WALT 负载的线程，模式 3 只处理该组进程主线程。启用 `sched_walt_wakeup` 时，EAS 唤醒选核用小核容量作为这些线程的最低需求，保留更高的实测需求和原有亲和性。
- `/sys/kernel/msm_performance/parameters/` 下的 `cpu_min_freq` 和 `cpu_max_freq` 接受空格分隔的 `CPU:频率`（kHz），允许只更新部分 CPU。共享策略通过频率 QoS 聚合下限最大值和上限最小值。`0` 释放对应请求，上限也接受 `4294967295`。频率限制作用于整个簇，仍受热控上限约束。

通常由 perf HAL 管理请求持续时间。实机验证要在启动前、启动中和结束后分别检查三个节点、`policy*/scaling_{min,max}_freq` 和 `sched_switch`，确认有请求且及时释放，并比较同温度下的冷启动首帧。服务日志中的启动提示本身不能证明写入成功。

在 `OS4.0.2.0.XNKCNXM` 上，USB 文件传输模式的 `0x1086` 会持续请求 `sched_boost=1`、小核和中核下限 1400/1800 MHz、两簇上限和后台 CPU 0–5。保留原厂传输加速配置。测量日常调度时先用无线 ADB 连接，拔线并用 `dumpsys usb` 确认 `connected=false` 和 `configured=false`。仅切换 ADB 连接方式仍可能保留 MTP 请求。实测拔线后后台组恢复为 0–2，调度加速和两簇下限请求均归零。

返回桌面时还观察到独立的 `[2, 0]` 重置失败。板级驱动识别 `PERFD-SERVER` 同一线程整组三颗小核写入 1555200 kHz 后两秒内将中核从 1536000 kHz 释放到 0 的序列。仅当超大核下限为零、上限均为默认值且无调度加速时，延迟五秒复核并释放这三笔小核请求。等待期间任何新的频率或加速写入、策略重建都会取消回收。此判断依据投票序列，无法识别发起请求的应用。验证时分别在返回桌面和随后息屏场景检查，空闲时三个小核请求应归零，独立的同频请求应保留。

`OS4.0.2.0.XNKCNXM` 的 `init.kernel.post_boot-kalama.sh` 在设置 cpuset 前用 `/proc/sys/walt/sched_upmigrate` 和 `sched_downmigrate` 做除法。读取两组百分比后，脚本用首项计算 early 阈值。板级实现只接入常规迁移阈值，未实现独立的 early、group 和 coloc 策略。Vermeer 的系统 init 覆盖层在 `boot` 阶段一次性写入该版本的三项默认值。后台应用 `background` 使用 CPU 0–2，系统后台 `system-background` 使用 0–3，前台加速子组 `foreground/boost` 使用 4–7。普通前台和 `top-app` 保留全核范围，Android 仍负责切换任务组，后续 Power HAL 可以调整范围。脚本继续执行时还会尝试清除启动加速、设置 RT 默认下限、将三个簇的 WALT 升降频延迟设为 0 并请求 556800、537600、748800 kHz 最低频率。以启动后的策略节点读数为准。

启动后检查 `/dev/cpuset/<组名>/cpus`，切换应用时对照 `/proc/<pid>/task/<tid>/cpuset` 与 `status` 的 `Cpus_allowed_list`。范围只限定可选 CPU，实际放置还要查看 `sched_switch`。若 cpuset 已生效而频率不符，检查脚本能否读取两个迁移节点、`policy0/scaling_max_freq` 和相关 SELinux 拒绝记录。

该脚本末尾的 `vendor.post_boot.parsed` 也是高通 perf HAL 的启动条件。系统 init 覆盖层仅在 Vermeer、Kalama、系统和 vendor 均匹配 `OS4.0.2.0.XNKCNXM`，且 `sys.boot_completed=1` 和 `init.svc.kernel-post-boot=stopped` 时补齐缺失的信号，保留已有非空值。此操作不重跑脚本，不写持久属性。通过 `getprop vendor.post_boot.parsed` 和 `getprop vendor.mpctl.init.complete` 区分启动信号与 HAL 自行上报的初始化结果，两者预期均为 `1`。仅进程存活不足以确认初始化成功。

排查最低频率时，在独立 ftrace 实例中对照 `power:pm_qos_update_target` 和 `power:cpu_frequency_limits`。记录返回桌面与息屏时间，区分启动请求的释放和桌面重新提交的下限。`cpu_min_freq` 是 HAL 请求，`scaling_min_freq` 是策略合并后的下限，均不能直接代表 CPU 实际运行频率。

[N11 驱动](../../../drivers/gpu/drm/panel/panel-xiaomi-vermeer-n11.c) 对照 [小米 Vermeer 显示驱动](https://github.com/MiCode/vendor_opensource_display-drivers/tree/c696b28150245a9ddd1f2701f071e4b580b44ce2/msm/mi_disp) 和 OS4.0.2.0.XNKCNXM DTBO 53、54 的三档时序实现低功耗命令。亮度使用 `disp_feature` 的 SET/GET_DOZE_BRIGHTNESS 和 `doze_brightness`。OS4 的 `libmisurfaceflinger.so` 通过 DFMessageThread 的 48 字节 `0xc030440d` 请求发送电源状态，0/1/2/3 分别对应 OFF、ON、DOZE、DOZE_SUSPEND。该编号与另一版厂商信息查询重叠，驱动仅处理主屏且无附加缓冲区的标量电源通知。仅收到进入低功耗通知时默认低亮，显式亮度请求可覆盖。更换 ROM 需核实接口和实机通知计数。Composer3 和 SELinux 策略保持不变。

使用 OS4.0.2.0.XNKCNXM 的 vendor 镜像构建 DDK 覆盖层时，[vermeer-aod](hal/display/aod.c) 在系统启动完成后由 init 启动，沿用 DisplayFeature 的可执行文件标签和 system 身份。它通过 `doze_state` 的 sysfs 通知跟踪会话，仅在 DOZE 和 DOZE_SUSPEND 期间通过厂商传感器桥订阅标准光线与距离事件。0 至 300 lux 按分段曲线映射到 AOD 亮度码 341 至 4095（`0→341, 5→900, 20→1800, 70→3000, 150→3700, 300→4095`），超过 300 lux 保持上限。相对上次成功写入的变化不足 48 个码值时抑制抖动，端点和遮挡切换除外。距离小于 1 cm 且 500 毫秒内没有远距事件时隐藏。移开后立即请求恢复到最新光照对应的亮度。亮度或遮挡写入失败后每隔 250 毫秒按当前目标补试，最多 3 次。会话变化取消待处理事件。映射范围为板级初值，面板实际发光亮度与码值的关系尚未标定。

在同一 AOD 会话内保持标准距离订阅（唤醒型），光照下降时不重启距离传感器。跳过正时间戳重复或倒退的距离样本。光感优先按类型和完整名称订阅 `TCS3720ALSPRX Ambient Light Sensor Non-wakeup`（20 毫秒采样间隔、批处理延时为零，跨 `s2idle` 保留完整 FIFO 序列；缺少时回退默认非唤醒光感），仅在非唤醒光感不可用或注册失败时回退到 `TCS3720ALSPRX Ambient Light Sensor Wakeup`，避免稳态室内闪烁（约 30 Hz）持续触发 `SensorsHAL_WAKEUP`、`SensorService_wakelock` 和 `userspace-abort` 中止 `s2idle` 冻结。代价是在虚拟距离未报近距的纯光学手掌遮挡场景下，深睡期间不会仅靠光感立即唤醒 AP，而是在下一次唤醒后按 FIFO 补判。处理事件时先清空非唤醒光感队列再处理距离事件，使用传感器的启动时间戳，读完一批后再判断是否需要关屏。客户端仅在存在待执行的遮挡（500/800 ms）、解除遮挡（350 ms）、失败重试（250 ms）或码值变化不少于 256 的大跨度亮度窗口定时时，通过 `doze_brightness` 向内核申请受限唤醒锁（`vermeer-aod`，上限 1500 ms），定时结束或退出会话时立即释放，稳态室内闪烁不持有唤醒锁。

Vermeer 设备树仅在 ADSP 的 SMP2P 通道声明 `wakeup-source`。该通道承载 `sleepstate_see` 的嵌套中断。启用板级配置且机型匹配时，驱动默认打开此通道的唤醒能力，沿用内核的唤醒中断管理。此开关不限制在 AOD 会话中，需核对正常关屏时的唤醒和功耗。CDSP 和调制解调器的默认策略不变。

光感从至少 12 lux 直接跳到不超过 1.5 lux 或反向跳变时，清除旧平均值并立即更新亮度。普通调光窗口内，最后一个样本高于均值两倍或低于均值一半时采用末值。丢弃时间倒退的光照样本，同批数据只下发最后的有效目标。

距离没有报告近距时，光感可补判快速贴住顶部的动作。对于降至近全暗的情况，参考照度至少为 12 lux，下降前至少为参考值的 85%。从降到 95% 及以下开始，在 60 至 650 毫秒内满足以下一种条件。

- 至少连续下降 4 次，至少两次落在参考值的 10% 至 85% 之间。
- 只经过一次中间值时，60 毫秒内从至少 25% 降至 10% 及以下，之后还需两次下降，整个过程至少下降 5 次。

最终照度不高于 1.5 lux 且不高于参考值的十二分之一。直接降至零时，前一个样本也须在参考值的八分之一以内。满足步数后在参考值八分之一以内允许不超过 0.75 lux 的向上波动，不增加步数或延长时间窗口。达到终点后保持在参考值的八分之一及以下 800 毫秒才关屏。

手掌漏光时，另按密集采样判定。参考照度至少 20 lux，从参考值的 85% 以上降至 85% 及以下后，在 100 至 1100 毫秒内至少 7 次刷新最低值，依次经过参考值的 60% 至 85%、40% 至 60%、终点阈值至 40% 三段。相邻采样间隔不超过 250 毫秒，允许相对最低值回升参考照度的 8%，但至少一次在 50 毫秒内下降参考照度的 5% 或更多。终点阈值为参考值的 20% 加 0.5 lux。终点需大于零、不超过该阈值且不高于 12 lux，随后保持在参考值的 30% 以内 800 毫秒。单步关灯和暗处启动不会触发光感补判。灯光变化与手掌遮挡相似时仍可能误判，漏光较多或采样不足时仍可能漏判。

确认遮挡后无自动恢复时限。新远距事件立即解除遮挡。没有远距事件时，照度回升到遮挡前参考值的 60% 以上（仅光感补判时为 30%）、达到最低值的两倍且至少增加 2 lux，保持 350 毫秒也可恢复。静止、全暗或系统已休眠时需单独验证距离唤醒。

构建脚本仅对 OS4.0.2.0.XNKCNXM 的已知 `/vendor/lib64/sensors.ssc.so` 生成兼容副本。构建检查输入和输出 SHA-256，启动时核对目标大小、原文件哈希和 SELinux 标签后绑定。专用 `xiaomi.sensor.aod` 事件的首个值为 3 时按低亮档 5 上报，避免全天显示被暗光计时暂停。所有订阅该传感器的客户端都能看到这个变化。标准光感、距离、NonUi 和其他档位保持原样。真实暗处的息屏显示可能增加耗电。更新息屏应用后需重新验证档位语义。

客户端向 `doze_brightness` 写入 `ambient <session> <level>` 或 `hold <session> <ms>`，只接受当前奇数会话。`hold` 以毫秒为单位申请内核 `vermeer-aod` 唤醒源（上限 1500 ms，`0` 立即释放，退出 AOD 会话时自动释放）。341 至 4095 直接写入七字节 0x51 的 AOD 字段，3 是独立的遮挡命令，退出 AOD 后将普通亮度清零并发送 Display Off。已显示 AOD 时，连续调光只发一条七字节 0x51，不重复进入空闲模式。首次进入、移开遮挡和调光失败后的重试使用完整序列。指纹高亮结束后若仍需遮挡，发送关屏序列，成功后才记录为遮挡。兼容旧客户端的 1、2 高低亮命令。移开后先发送 Display On，再恢复 AOD。`aod_dbv` 记录发送成功的码值，指纹和退出低功耗仍选用最接近的原有高低亮配置。指纹临时切换和普通亮屏不受遮挡写入控制。排查时同时核对 `dumpsys sensorservice` 中该客户端的订阅是否随退出 AOD 释放，注意系统其他服务也可能使用光感。直接使用基础覆盖层的构建没有此客户端。

MSM 在系统进入 s2idle 时会临时停用显示桥。若 N11 已稳定进入 AOD，驱动保留面板供电、最近显示的画面或遮挡时的 Display Off 状态，暂停 DSI 访问，保留 AOD 会话及传感器订阅。对应恢复时跳过面板复位和初始化，`doze_state` 的 `aod_resumes` 增加一次。正常 OFF、指纹高亮和待重试的切换仍按原流程处理。未配对的保留供电在下一次冷启动面板或拆除设备时释放。此路径独立于普通关屏的 350 ms 延后下电，需实测跨休眠画面、指纹唤醒和待机功耗。

普通亮屏转 OFF 时，收到过电源通知且关屏命令成功后，N11 驱动从 Sleep In 起延后 350 ms 下电。Sleep In 满 100 ms 后，延迟工作拉低复位脚并按原截止时间安排下电。窗口内重新准备面板时复用供电，补足 100 ms 睡眠和 12 ms 复位保持时间，再执行 11/1/11 ms 复位及完整初始化。计时从实际拉低 GPIO 开始。命令后等待使用高精度定时器，保留初始化表中的 20 ms、Sleep Out 后 120 ms、Display On 后 20 ms 和 PPS 后 28 ms。复用时若发送命令失败，断电后按冷启动流程重试一次。超时工作只处理复位与电源，不访问 DSI。AOD、指纹高亮及系统休眠等路径不启用延后下电。系统休眠和关机前处理待执行的下电工作。

在该版 vendor 上，`composer.rc` 将负责逐帧提交的 Composer3 放入普通 `foreground` 组。它可以使用 0–7 核，避免受 `system-background` 的 0–3 核限制。只改服务启动时的 cpuset，保留原有调度优先级和分配器配置。用 `pidof vendor.qti.hardware.display.composer-service` 获取进程号，检查各线程的 `cpuset`。实机对照中合成准备耗时降低，平均帧率没有明显提高。

在 `xiaomi,vermeer` 上，`qcom,sm8550-dpu` 的非阻塞 DRM 原子提交使用 `vermeer_dpu` 工作队列。它使用 `WQ_UNBOUND | WQ_HIGHPRI`，允许提交和清理并行，不指定 CPU，也不修改实时调度、同步栅栏或面板时序。其他设备及队列分配失败时继续使用 `system_unbound_wq`。关闭板级配置时由 `check-board-off` 检查公共 DRM 对象没有板级引用。

复测时用 `workqueue_queue_work` 确认 `commit_work` 的队列名称，用 `workqueue_execute_start` 匹配执行线程。对下一帧已经在等上一帧传输完成的情况，将 `dpu_enc_phys_cmd_pp_tx_done` 到下一次 `dpu_enc_kickoff` 之间的 `sched_waking`、`sched_switch` 与 `dpu_crtc_vblank_cb` 对齐。分别比较可运行等待、实际执行时间及连续传输完成间隔，并复查触控延迟、功耗和息屏唤醒。`dpu_enc_kickoff` 是驱动进入启动流程的时间，实际硬件启动还要查看 `dpu_enc_trigger_start`。

### 开机动画期间的应用优化

系统和 vendor 同为 `OS4.0.2.0.XNKCNXM` 的 Vermeer 在 `on init` 阶段配置 ART。由系统的 `DexOptHelper.performPackageDexOptUpgradeIfNeeded` 判断启动原因，调用 `ArtManagerLocal.onBoot` 和小米的 `ArtPolicyStub.notifyBootDexoptProgress` 进度回调。是否展示进度由 ROM 决定。普通重启、仅更新内核或刷入 AK3 不会因此触发首次安装流程。

- 首次安装系统时，原厂 `pm.dexopt.first-boot=verify` 改为 `speed-profile`。ART 依据有效的配置文件编译热点代码，缺少有效配置时可回退到 `verify`。保留已指定的并发数，未指定时从 ART 默认的 4 降为 2。首次进入桌面可能更晚，编译产物也可能占用更多空间。
- OTA 后保留 `boot-after-ota=verify` 和小米内置的应用筛选、时间与温度限制。默认并发从 4 降为 2，减少六线程编译进程同时运行时的 CPU 竞争。小米选择升级编译的应用可显示 `boot-after-ota-ex`。保留系统的持久开关、后台优化和 Mainline 更新策略。
- ART 和 `odsign` 负责校验及更新编译缓存。没有独立脚本清空应用数据、删除 dalvik-cache、强制全量编译或修改小米完成标记。

用 `getprop pm.dexopt.first-boot` 和 `getprop pm.dexopt.boot-after-ota.concurrency` 验证策略，用 `pm art dump-bgdexopt-ext` 查看小米策略及历史记录，用 `dumpsys package dexopt` 核对具体应用的 `status` 和 `reason`。属性值只说明参数已加载。验证实际执行还需在对应启动时检查 `onBoot: reason=` 日志和编译产物，普通重启不应重复启动批量优化。分享记录前去除应用使用历史等个人信息。

### 设置冷启动诊断

在 OS4 采集 Perfetto 的 `am`、`wm`、`view`、`dalvik` 类别及 `sched_switch`、`sched_waking`，同时启用 `linux.process_stats`。用 `trace_processor query launch.pftrace -f vendor/xiaomi/vermeer/scripts/cold_start.sql` 检查设置冷启动。查询以主线程的 `bindApplication` 匹配新进程，跳过热启动和无法唯一匹配的记录。没有调度记录时 CPU 统计为空。

`before_bind_ms` 包含启动请求到应用绑定前的全部时间，`bind_ms` 是绑定耗时。`main_cpu_ms` 是主线程实际执行时间，其中 `little_cpu_ms` 是在 CPU 0–2 执行的部分。`ready_ms` 是主线程可运行但尚未获得 CPU 的时间。调度统计会跨越多个启动阶段，不能和阶段耗时相加。对照时保持应用编译状态、温度和前台条件一致。

### 短视频切换与 SurfaceTexture

OS4.0.2.0.XNKCNXM 的 DDK 构建在打包时处理现有覆盖层中的 `/libnativedisplay.so`，沿用原有的 `/system/lib64/libnativedisplay.so` 绑定挂载与标签。只有匹配输入 SHA-256 的 ARM64 库可用。构建与 `verify-boot` 都核对结果。更换 ROM 或图形库后需重新检查 ConsumerBase 的锁布局和回调顺序。

在已授权设备上用 `adb shell sha256sum /system/lib64/libnativedisplay.so` 对照 [overlay.py](scripts/overlay.py) 的 `NATIVE_DISPLAY_FIXED_SHA256`。检查多次线程快照中是否同时出现输出线程从 `QueuePresentKHR` 进入 `addAndGetFrameTimestamps` 等锁，以及渲染线程从 `updateTexImage` 进入 `GL_EGLImageTargetTexture2DOES` 等 ANGLE 全局锁。复测还需覆盖相机预览、TextureView、视频切换与断开重连。安装 `qemu-aarch64` 和带静态 libc 的 `aarch64-linux-gnu-gcc` 后，`check-vermeer` 会运行双线程测试，模拟 ANGLE 与纹理锁的竞争。

### 显示合成和滑动诊断

当 EGL 为 ANGLE、Vulkan 为 Freedreno 且 HWUI 启用 Vulkan 时，init 保留显式的 `debug.renderengine.backend`。系统与 vendor 版本同时为 `OS4.0.2.0.XNKCNXM` 时，默认设置 `debug.renderengine.graphite_desktop_optin=true`，用 `backend=default` 让该版 SurfaceFlinger 选择 Vulkan Graphite。其他版本继续使用 `skiavkthreaded`，避免切换到曾在纹理预热时退出的 GL 后端。要明确选回 Vulkan Ganesh，在 init 选择后端之前指定 `debug.renderengine.backend=skiavkthreaded`。

用 `adb shell dumpsys SurfaceFlinger | grep 'RE Vulkan'` 核实实际后端。相同设置列表滑动测试中，Ganesh 在每帧提交 GPU 后调用两次 `ShaderCache::store`，Graphite 消除了这组重复调用。比较 Perfetto 中主屏 `drawLayersInternal` 耗时和设置图层 FrameTimeline 的实际呈现间隔，另测冷启动、模糊、HDR 和投屏。排查预热退出时保留 EGL、纹理分配及 RenderEngine 日志。

在设置主页来回滑动，用 Perfetto 采集 `android.surfaceflinger.frametimeline` 和 `linux.ftrace` 的 `gfx`、`view` 类别。用 `trace_processor query scroll.pftrace -f vendor/xiaomi/vermeer/scripts/scroll_frames.sql` 分别查看跟手滑动 `AppScroll` 和惯性滚动 `AppFling`。查询用 `display_frame_token` 匹配 FrameTimeline 显示帧，排除丢弃帧，按应用开始绘制的时间归入手势，按显示帧结束时间计算帧间隔。只统计至少两帧的手势。比较时保持滑动距离、方向和列表位置一致，避免将回弹或停顿计作连续滚动。

`callbacks`、`touch_events`、`traversals` 分别统计设置主线程的帧回调、触摸事件分发和视图遍历次数。自动滑动可能每秒只分发约 60 次触摸事件，即使每秒有近 120 次帧回调，也可能只有约 60 次遍历。先比较这些计数，再用手滑复核。触摸分发次数不能代表触控硬件采样率。

`ui_wait_ms` 和 `buffer_wait_ms` 分别是主线程 `postAndWait` 和渲染线程 `waitForBufferRelease` 的单次平均耗时，按事件开始时间归入手势。两种等待可能重叠，不能相加。缺少对应等待记录时显示 `NULL`。FrameTimeline 的时间戳可能早于本帧硬件提交，排查单帧延迟时需要对照同一时钟下的 DPU 提交和传输完成事件。

OS4.0.2.0.XNKCNXM 的相机覆盖层保留前置普通视频 HDR 和后置 HDR10+ 档位，移除 CamX 的前置 HDR10+ 显示模式列表（原键拼写为 `VideoHdrAvailableConfigurationsForFontCamera`）。复测前置 1080p/30 时检查普通 HDR 预览、录制、保存和切换镜头，确认没有 HDR10+ 标识。

OS4.0.2.0.XNKCNXM 的相机覆盖层保留 `numPCRsBeforeStreamOn=1` 和 `enablePreviewFusion=TRUE`，并将 DXG、CMS 两组 `wideBinningModeSwitchThre` 的启用字段置零，保留 SAT 变焦阈值，避免后置 4K 录像跨镜头时进入会冻结 SOF 的传感器模式切换。同一份 `camxoverridesettings.txt`（挂载到 ODM 和 vendor 两处）还将 `MIVISuperNightSupportMask` 从 `0x3C1F0F1F` 置为 `0x0`：Route-B 无 `/dev/kgsl-3d0`，`libmi_supernight_raw.so` 无 CPU 回退，屏蔽 stub GPU 后仍会在默认拍照走 RAW 夜景直通（主摄过曝和过量噪点）或 `0.6×` `RAW16` `3280×2464` 步幅越界 fault（`BPS0` `iova=0xfd5f6bcc0`）；若改为清除 `Sat.FeatureMask` 的夜景位（`0x176 → 0x076`），`1.5×`/`1.9×` 又会触发 `miaisll` 空指针崩溃或 `IdealRaw2YuvInstance0` 拒收 YUV 帧。在偏暗室内光线（触发 `AIScene:49`、`luxIndex >= 275`、`darkRatio >= 0.18`）下，`xiaomi.mivi.supernight.mode` 虽保持 `0`，但 `1.5×`/`1.9×`/`2×` 仍会由应用携带 `xiaomi.supernight.enabled=1`，导致 `com.xiaomi.plugin.offlinepostproc.so` 的 `ChiOfflinePlugin::isEnabled()`（`0xb98c`）误启用 `IdealRaw2YuvInstance0` 并在 `validateRequest()` 中拒收 `YUV420_NV12` 帧；构建时在校验输入与输出 SHA-256 后将该处 `ldrb w21, [x8]` 改为 `mov w21, wzr`（仅屏蔽 `xiaomi.supernight.enabled` 分支，保留 `xiaomi.mivi.supernight.mode`、RAW HDR、虚化夜景和 AIUR 检查），并经 `mount.c` 校验原版哈希与 SELinux 标签后绑定至 `/odm/lib64/camera/plugins/com.xiaomi.plugin.offlinepostproc.so`。实机可逆 bind-mount A/B 复测确认偏暗室内 `1.5×`（`AIScene:49`）、`1.9×`（`AIScene:49`）、`2×`（`AIScene:49`）以及 `1×`、`0.6×`、`5×` 均为 `smallPicture:false`、无新增 `validateRequest failed!` 或 tombstone（无 RAW 多帧降噪下 `0.6×` 边缘降噪效果一般属预期权衡）；专用夜景模式（`0x800A`）、HDR 触发、`10×`、前摄及整包刷入后回归待复测。覆盖层在构建时校验 `/lib64/libSNPE.so` 的输入与输出 SHA-256，并将 CPU 线程池两处工作线程构造中的 2000 ms 自旋超时写为零，避免在 Route-B 回退到 SNPE CPU 推理时以 `sched_yield` 持续占满全核，工作线程空闲时直接通过条件变量休眠，`verify-boot` 会校验这些结果。用双指和变焦轮盘分别从 1× 缓慢滑到 0.6× 再返回，检查跨镜头时的最大帧间隔、视角跳变、曝光衔接和录像连续性。

后置 HDR10+ 4K/30 使用的 P010 分配请求仅允许精确 usage `0x10000040430322` 走线性布局，其他格式和受保护缓冲区仍沿用原厂路径。该白名单由 `allocator-service` 的输入与输出 SHA-256 约束，播放所用的 P010 另按下文的两项用途检查。预览 LDC 在输入缓存后按三条横向 stripe 并行处理不小于 640×480 的帧，小帧保留单线程路径，主机测试覆盖均匀大帧和双平面步幅。

后置 4K/30 HDR10+ 的 `Video4kEIS3PreviewEIS2OfflineWithHdr10plus` 管线在 IPE1 到 memcpy 的第 19 号链接上使用线性 P010，使复制格式与编码器输入一致。构建时校验 `com.qti.chiusecaseselector.so` 修改前后的 SHA-256，启动时仅在原厂文件大小、哈希和 SELinux 标签匹配时绑定至 `/odm/lib64/com.qti.chiusecaseselector.so`。有同版选择器输入时，`verify-boot` 核对覆盖层内容及内核中的源路径、目标路径和原厂摘要。

若预览正常而新录视频绿色花屏，在已授权的调试机上用 `adb shell sha256sum /odm/lib64/com.qti.chiusecaseselector.so /vendor/vm-system/lib64/com.qti.chiusecaseselector.so` 核对两处均为 `bbcd6ef7e2679d1862a5b66dba94b2295d5ea55db8c722477cfb5e7ccff94aa1`，并检查相机提供服务的挂载和库映射。后置 1× 依次新录 4K/30 HDR10+、1080p/30 和 1080p/60，检查回放颜色、拖动和音画同步。已按错误布局编码的文件不会随更新修复。

复测时固定光照、取景和倍率，对比开机首次进入拍照、切换录像再回拍照、再次打开相机三次的首帧延迟、前五秒最大帧间隔、`dumpsys media.camera` 帧方差与丢帧以及相机提供程序线程的 CPU 占用。仅 OS4.0.2.0.XNKCNXM 的覆盖层安装 `hal/camera/ldc.c` 构建的 `libalLDC.so` 和 `libalAILDC.so`，在 ODM 挂载后核对标签并绑定到 `/odm/lib64`。两个库分别实现该版预览节点和照片插件使用的缓冲区接口。CPU 先缓存输入，再按传感器裁切范围和 3280×2464 超广角实拍直线拟合的径向曲线，对亮度和交错色度双线性重采样。仅支持等尺寸双平面输入输出，保留插件的开关和调用时机。校正针对镜头几何，未实现原厂 AI 人脸及主体形变补偿。

`verify-boot` 将两个库与本轮编译结果逐字节比较。同一版本的 `camera.xiaomi.so` 在构建时检查输入与输出 SHA-256，保留应用请求的录像防抖参数。小尺寸录像的兼容路径在会话参数 `com.xiaomi.sessionparams.EnableVideoHDR` 非零时保留原始 `0x8004` 模式，其他会话继续按帧率选择模式。校验还会检查 HAL 哈希与本轮 QC2 库。实机检查 0.6× 横竖屏预览、成片四边直线及颜色，切换 1× 和防畸变开关后复测，并检查首次与再次启动的预览帧间隔。

#### OS4.0.2.0 的 CDSP 和 GPU 诊断

默认 [media.config](../../../arch/arm64/configs/vermeer/media.config) 启用 `CONFIG_QCOM_FASTRPC=y` 和 `CONFIG_XIAOMI_VERMEER_ADSPRPC_COMPAT=y`。两项都要核对 `OUT_DIR/vermeer.requested` 和 `.config`。[兼容桥](../../../drivers/platform/xiaomi/vermeer/adsprpc_compat.c) 为原厂 `libcdsprpc.so` 提供 `/dev/adsprpc-smd` 和 `/dev/adsprpc-smd-secure`，仅处理 CDSP 域 3。启用时保留原厂 `vendor.qti.cdsprpc-service.rc`，关闭兼容桥时才用禁用脚本覆盖。

在已授权的调试机上核对 `getprop init.svc.vendor.cdsprpcd`、`ls -lZ /dev/adsprpc-smd*` 和 `/vendor/lib/rfsa/adsp` 下的相机 DSP 库。服务运行只能证明进程已启动。复现相机或推理问题时，按客户端检查 `remote_handle64_open` 请求的库、返回值和后续调用。CDSP 可用性、OpenCL 设备枚举和 Vulkan 受保护渲染需分别验证，见[独立探针和回归步骤](scripts/README.zh-CN.md#gpu-探测和回归)。

#### 可选的 Turnip arm64 驱动

OS4.0.2.0 拆分 DDK 构建可以通过 `VERMEER_TURNIP_DIR` 选择[补丁版 HAL 和测试程序](hal/turnip/README.zh-CN.md)。省略时保留预编译驱动。构建与校验须使用相同目录。内核将 GPU 的 SID 2 放入独立的 CP_PIXEL 页表，调试版执行一页映射与解除映射检查。调试版额外的 `gpu_secure.test=1` 只允许一次固定命令，默认关闭。另一个互斥开关 `gpu_secure.submit=1` 可测试单次用户态填充和每环的安全抢占地址，默认关闭。可选驱动镜像按精确用途分配 CP_PIXEL 颜色附件。两项调试功能都不能证明 Vulkan 受保护队列或 SurfaceFlinger 合成可用。候选 HAL 在匹配的 A740 上用 GPU 执行双精度软件运算，使用 `hal_fp64` 检查精度。

#### 可选的 clvk 后端

此选项只供国行 OS4.0.2.0.XNKCNXM、拆分 DDK、arm64 客户端验证。主机需有 `dpkg-deb` 和含 LLVM 许可说明的 ACK 工具链。单独准备 [Termux aarch64 主仓](https://packages.termux.dev/apt/termux-main/) 的两份包，先核对签名索引和包摘要，再分别按下表命名。构建离线进行，[clvk.py](scripts/clvk.py) 固定输入和修改后的 ELF 摘要，找不到该版包或摘要不符时停止，不要直接替换为新版本。

| 输入文件 | 来源文件 | 用途 |
| --- | --- | --- |
| `clvk.deb` | `pool/main/c/clvk/clvk_0.0.20261207.172423_aarch64.deb` | 带 clspv 在线编译的 [clvk](https://github.com/kpet/clvk/tree/4e82a06274786c957b15153e88a57f03f9dd9aaa) |
| `libc++.deb` | `pool/main/libc/libc++/libc++_30_aarch64.deb` | 独立的 C++ 运行库 |

```bash
args=(ROM_DIR=/path/to/os402/rom-inputs OUT_DIR=out/clvk1-debug-sukisu
      VERMEER_CLVK_DIR=/path/to/packages KBUILD_BUILD_VERSION=clvk1
      VERMEER_DEBUG_SU=1 VERMEER_DEBUG=1 VERMEER_BOOT_LOG=1 VERMEER_KASAN=1)
make -f build.mk -j"$(nproc)" "${args[@]}"
make -f build.mk "${args[@]}" verify-boot verify-modules
```

沿用原设备的 `USERDATA_FSCOMPRESS` 等构建参数。每种模式使用独立输出目录。省略 `VERMEER_CLVK_DIR` 使用原适配库。启用时 `OUT_DIR/hal/clvk/` 包含分派库 `libOpenCL.so`、`libclvk.so` 和 `libcvk_cxx.so`。后二者改用独立 SONAME，clvk 通过 `$ORIGIN` 加载配套依赖。三者随覆盖层安装至 `/vendor/lib64`，继承 `libSNPE.so` 标签。覆盖层含 `clvk-NOTICE`。保持 vendor_boot 96 MiB 上限，超限时构建报错。旧版 32 MiB 的 ram15 无法承载含编译器的覆盖层。

[分派库](hal/camera/opencl_dispatch.c) 按进程选择后端。UID 1047、程序名 `com.android.camera` 和可见 KGSL 的进程继续使用原适配库。其他进程在加载成功且核心入口齐备时使用 clvk。专有扩展不可用时拒绝调用，防止两个运行时混用句柄。库加载失败时保留原适配路径。不能用预编译 Adreno 程序、QCOM 私有扩展或应用声明的依赖推断兼容性。实机须另测应用链接器命名空间、SNPE 模型、相机预览、变焦拍照及切换录像。clvk 不改变 Turnip 的受保护内存、光线追踪管线、网格着色器、渲染通道变换、视频解码和 FP64 支持。

#### OS4.0.2.0 的 OpenCL 枚举和 ArcSoft 超分

覆盖层将适配库绑定到 `/vendor/lib64/libOpenCL.so`，沿用 `libSNPE.so` 的 `same_process_hal_file` 标签。`verify-boot` 将覆盖层中的库与本轮编译产物逐字节比较。能探测到 `/dev/kgsl-3d0` 时，枚举和上下文创建沿用原厂 `libCB.so` 路径。

未启用 clvk 时，在无 KGSL 的 Route-B 上，用普通进程直接加载该库，预期 `clGetPlatformIDs` 和 `clIcdGetPlatformIDsKHR` 返回 `CL_PLATFORM_NOT_FOUND_KHR`（-1001）且平台数为 0。`clGetDeviceIDs` 返回 `CL_DEVICE_NOT_FOUND`（-1）且设备数为 0，`clCreateContext` 和 `clCreateContextFromType` 返回空指针及同一错误。若仍枚举到 Adreno，核对实际加载路径、库的 SHA-256 和启动日志中的 `bound OpenCL MFSR adapter rc=0`。直接调用 `libCB.so` 或 `libgsl.so` 不经过此适配层。

相机适配路径无 KGSL 时，仅允许 `dladdr` 识别出的三个直接调用方初始化原厂运行时。ArcSoft 超分使用 `/odm/lib64/libarcsoft_mf_superresolution.so`。录像管线的 CPU 适配层仍需通过 `/vendor/lib64/com.qti.node.gpu.stock.so` 和 `/vendor/lib64/com.mi.node.gpu3rd.stock.so` 创建 CHI 节点。若切换录像时出现 `CHIGPU` 获取平台失败（-1001）和 `InternalZSLYuv2Jpeg` 节点创建失败，核查相机提供服务映射的这两份原厂库及 OpenCL 适配库。例外仅对直接调用生效，同进程的其他插件仍看不到伪 GPU。

保留 `CameraMode::canDoSr()` 的变焦判断。只有大小和 SHA-256 匹配的两个 MFSR 程序使用 CPU 做 Y 平面金字塔去噪、细节融合与上采样。无 KGSL 时，未识别的 NDRange 提交返回 `CL_INVALID_OPERATION`。转发到 `libCB.so` 时沿用原厂分派层的全局锁约定，三个内核参数设置接口直接转发。实机需对比 1.3×、1.4×、2×、5×、10× 的成片亮度、色彩、细节、Y/UV 对齐与处理时间，并检查白平衡、去模糊、RAW 降噪、HDR、夜景及连拍，留意算法初始化失败、卡处理中和相机服务重启。

OS4.0.2.0 的 `clCreateProgramWithSource` 通过专用入口适配 libCB 的七参数接口。CPU 超分命令同步等待显式前置事件，调用方请求完成事件时使用原厂队列的 marker。该事件的时间戳只反映 marker，不代表 CPU 算法耗时。回归时在原厂相机重复「录像 → 停止 → 拍照」至少五轮，分别记录切换到预览首帧、按快门到相册可打开原图的耗时。先在 5×、10× 连拍，再切回 1× 和 2×，覆盖拍完立即切回录像、连续拍照和重新打开相机。若出现长时间处理中，保留对应时段的相机服务和插件错误，注明时间、倍率、HDR 状态及是否仍能继续取景。有只读 ADB 授权时对照 `adb logcat -b crash -d` 和 `adb shell dumpsys media.camera` 的时间，检查是否出现 `CS_HAL_FRAME_ERROR` 和 `CS_HAL_PROVIDER_DEAD`。相机 ID 不能直接换算成拍摄倍率。

OS4.0.2.0.XNKCNXM 原厂相机后置普通拍照（Sat，`0x8001`）通过同版 ODM 的 `/etc/camera/xiaomi/mivivendorstreamconfig.json` 选择 YUV 多帧 HDR。仅将该模式的 `FeatureMask` 从 `0x1f6` 调为 `0x176`，清除 RAW HDR 位，保留 YUV HDR、超分、HDR-SR 和夜景位。未改曝光补偿和包围曝光值。YUV 合成的高光、暗部和运动表现需与实拍对照。其他使用 `/lib64/libarcsoft_qnnhtp.so` 的路径保留无效 CDSP 句柄释放修复。

构建时分别核对两个 ODM 输入和输出的 SHA-256，`verify-boot` 将覆盖层文件与本次输入生成的结果逐字节比较。启动时核对已挂载 ODM 文件的长度和哈希以及两侧 SELinux 标签后绑定。其他 ROM 版本不安装。回归时用后置 1× 和 1.2× 对准明暗反差大的场景，分别测试 HDR 自动、开启（若可选）和关闭，锁定相同取景和测光位置，连续拍摄并逐张检查窗外亮部纹理、室内阴影及移动主体。检查本轮拍摄时间段的 `MiCam_Debug_MiviErrorInfoDump.txt`，确认普通拍照没有再报 `rawhdr init result: 44`，相机服务没有重启，再复测高倍率及录像切换。

QC2 对已核实的相机线性 NV12 布局先检查尺寸、步幅、偏移和分配长度。输入输出描述符相同或 `fstat` 返回相同设备号和非零 inode 时跳过重复拷贝。无法确认同一缓冲时仍按 Y 和 UV 分平面同步复制。P010 播放转换不使用相机的原样复制或同缓冲跳过逻辑。

录像回归需在原厂相机以 1× 1080p30 轻晃录制并回放，检查颜色、流畅度和防抖，再覆盖 0.6×、前摄、60 fps 和 4K。已授权的 root 调试机可在录制前从仓库根运行 `adb shell sh -s < vendor/xiaomi/vermeer/scripts/camera_buffers.sh`。脚本按 DMA-BUF inode 对照相机服务与硬件编码器，仅读取元数据。`codec-only` 表示该次采样时只有编码器持有该缓冲区，不能据此判断图像内容。

内核就绪标志只表示覆盖层或固件挂载进度。运行时还依赖目标机的固件、设备树、Android HAL、VINTF 和权限策略。模块 CRC 匹配不能证明固件加载、相机出图或无线连接成功。

### OS4.0.2.0.XNKCNXM 小米服务

默认 DDK 拆分版从 `/vendor/vm-system/vermeer-btlinux` 启动蓝牙，保留原厂 MiMD、Boot Control、`minetd` 的 init 声明。蓝牙文件沿用 `hal_bluetooth_btlinux_exec` 标签。OS4.0.2.0 的 `mi_ric.rc` 从匹配的 vendor 镜像读取，包含 PowerKeeper 非驻留运行和上传触发规则，实际运行由 ROM 属性控制。该版由 ueventd 标记 /dev/migt，移除 vendor_init 重复的设备 restorecon，保留 sysfs 标签处理和原访问控制。同版 poweroffm64 仅保留 charger 显式启动，普通启动不随 late_start 运行。充电模式仍依赖 ROM 提供对应 SELinux 域。

| 接口 | 生效条件和范围 |
| --- | --- |
| `thermal_message`、`power_save` | `mi_thermald` 发布虚拟传感器读数及共享策略值。板温从毫摄氏度换算为 0.1 °C 后送到 PMIC，通道未就绪时写入失败。屏幕状态取自 N11，USB 在线状态取自电源驱动。`cpu_limits` 接受 `cpuN kHz` 正整数上限，独立参与频率 QoS。策略字段本身不会强制改变亮度、闪光灯和调制解调器。 |
| MiMD 和 `perf_helper` | 启用 `CONFIG_MEMCG_V1`，实际层级由 ROM 挂载。`memory.reclaim_once` 仅允许 root 触发一次非活跃匿名页目标回收，`/proc/global_reclaim` 接收页数。正数请求超过 256 MiB 时按 256 MiB 执行一次，不保证回收量。并发回收返回忙。`/sys/module/perf_helper/mimd/mimdtrigger` 按先进先出传递最多 11 条事件，读取会消费一条。`/proc/mimdlog` 和 `/proc/perflock_records` 各仅在内存保留最近 64 条短记录。未实现 `dump_set` 和 `memory.process_fg`。 |
| `/dev/migt` | 事件 1 更新前台帧，事件 3 更新渲染线程。默认 `boost_policy=0`。模式 1 按 `migt_thresh` 和 `migt_ms` 提交并撤销 CPU 最低频率请求。开启 `flw_enable` 和 `flw_freq_enable` 后按帧内运行时间加权，`glk_disable=0` 时使用三簇 `glk_minfreq`、`glk_maxfreq` 限制本驱动的投票。开启 `set_render_as_stask` 后，WALT 对最近的前台渲染线程使用限时提示。查看 `/sys/module/migt/parameters/frame_stats`。额外开启 `wake_chain_enable` 后，事件 1 建立同进程唤醒链，最多三跳，含根线程最多 `vip_task_max_num` 个成员，沿用本帧截止时间。默认不注册唤醒回调。事件 4 按管理员配置的 migt_ceiling_freq 临时限制频率，零表示不限制，ceiling_slack_ms 默认 1000 毫秒。切换应用 UID 或关闭策略会撤销投票。不支持跨进程依赖、私有共享内存及完整原厂策略。 |
| MIGT 扩展 | `force_reset_runtime=1` 清空本轮渲染统计与投票。候选线程和有效提示各不超过 8 个，分别由 `stask_candidate_num` 和 `super_task_max_num` 限制。FLW 按 `target_delta`（微秒）和 `fps_variance_ratio`（百分比）调整超时。强制大核提示只影响前台线程。事件 4 可附加 GLK 上限，超时放宽仅对本驱动的 GLK 限制生效。 |
| Metis | `/sys/module/metis/parameters` 和 `/dev/metis` 支持 OS4 的簇选择、VIP 列表、短时提频及图形线程请求。MIGT 的 `mi_freq_enable` 和 `mi_viptask` 与 Metis 共用状态。列表用冒号分隔，VIP 可写 `PID-毫秒`，上限 5000 毫秒。最多 64 项，只优先选择允许范围内的空闲 CPU，不改变线程亲和性或调度等级。默认 `mi_fboost_enable=0`，开启后每次提频默认 40 毫秒。仅实现已核对的 U 类 ioctl 6、7、12、13、15、17。 |
| MIST | `/sys/module/mist/parameters/dflt_bw_enable` 和 `dflt_lat_enable` 默认关闭。开启后随 Metis 提频申请 LLCC 至 DDR 的峰值带宽（2929000 kB/s）和 CPU 延迟上限（100 微秒）。平台驱动 `vermeer-metis` 绑定 `/metis` 后取得 DDR 路径，绑定本身不提频。未绑定时开启带宽返回 `-ENODEV`，CPU 和延迟请求仍可独立使用。解绑会关闭带宽开关。Metis ioctl 联合请求提频和选核时，若带宽投票失败则保留此前的线程提示。 |
| qcrosvm | 仅支持固定的签名 `cpusys_vm`。需引导程序提供有效的 Gunyah 消息队列和中断、RM 与 SCM 就绪、4 MiB 预留区通过检查。Vermeer 的旧版 RM 还须匹配原厂 UID、API v1 和设备树标记。该路径通过权限 0600 的 `/dev/gunyah` 接受 OS4 的固定来宾请求，每次开机只允许一次加载。现代 RM 保留 ACK 设备接口和 `/sys/kernel/load_guestvm_cpusys_vm/boot_guestvm`。调试版可由获授权的 root 只读查看 `/sys/kernel/load_guestvm_cpusys_vm/boot_status`，读取不会发起启动。以 `done=1` 的结果为准。`stage` 标识加载步骤，`event_stage` 标识收到通知时的步骤。`vm_status=8` 表示 RM 初始化失败，结合原始 `os_status`、`app_status` 排查。首次失败通知会保留，之后的 READY 不会重新放行。旧版固定 VMID 分配接受空确认或同一编号的 4 字节回复，若停在 `vmid_reply`，检查回复长度和编号，未交接内存。调试版的 `readback` 记录 SCM 交接前的回读结果。`none` 表示未检查，`unknown` 表示布局未识别，`metadata` 表示元数据副本不符，`header`、`b01`、`b02` 表示对应内容与 MDT 内的摘要不符。`match` 仅表示本地内容一致，仍须检查认证 RPC 的 `rm_error`。该字段与通知的 `vm_status` 独立。旧版依次检查 `assign`、`lend`、`configure`、`auth`、`init` 和 `ready`。配置成功后若启动失败，须先确认来宾复位，再回收内存并恢复主机所有权。任一步失败均保留 VMID。清理结果 `shutdown_rc` 和 `dealloc_rc` 为 0 表示成功，未执行时显示 -61。结合启动阶段和 qcrosvm 崩溃记录判断结果，不能单凭 `vendor.qvirtmgr.cpusys_vm.status=running` 或启动请求获确认判断来宾运行正常。 |
| UFS | `/sys/class/mi_memory/mi_memory_device/ufshcd0/dump_health_desc` 读取标准健康描述符。仅 SK hynix 4.0 支持管理员只读 `hr`。控制器目录下 `ufscld/frag_level` 读取 SK hynix 碎片等级，`ufscld/cld_operation_status` 将原始值 0 映射为 1、1 和 2 映射为 2。此值不能证明主机已启动整理。`ufsfbo/` 读取功能位、范围限制和进度。SK hynix 4.0 的 ufscld/trigger 仅允许有 CAP_SYS_ADMIN 的管理员显式启停，默认关闭，碎片等级为零时不会启动。最长 420 秒，挂起、复位、解绑或查询失败时停止并释放运行时电源引用，检查 trigger_error 判断停止是否成功。尚不提供 FBO LBA 列表写入。 |
| 异常日志 | `/dev/mi_exception_log` 提供内存文本队列和 poll，单次写入最多 1022 字节，最多保留 99 条。读取消费记录，空队列返回 `empty`。访问受 ROM DAC 和 SELinux 限制。`/proc/mi_log/delay` 每次读取返回调用线程的 64 字节快照。阻塞 I/O、换入和内存回收延迟依赖任务延迟统计，未启用时为零。`binder_delay` 返回当前主线程最近一次同步 Binder 调用的 104 字节快照。未选中目标线程时 full 为 1，事务尚未结束或记录已被覆盖时返回 ESRCH。仅有写权限的调用方可清除本进程记录，跨进程清除另需 CAP_SYS_ADMIN。 |
| 频率看门狗 | `/sys/module/mi_freqwdg/parameters/fqos_enable` 默认 0，启用后跟踪最多 128 个新增或更新的非默认频率 QoS 请求。`fqos_wdg_timeout` 默认 10000 个时钟节拍。每秒通过可推迟的工作项检查超时，`fqos_debug` 控制限速日志。仅管理员能读取 `/proc/show_mi_freq_qos`。显示请求值和超时状态，不能代表实际频率。关闭后清空记录，不撤销其他驱动的投票。 |
| `icmp_unreach` | 仅在具备网络管理权限的客户端开启后，向 `events` 组报告 wlan0 或 wlan1 发出的 IPv4 目标不可达消息。只取内嵌 TCP/UDP 目的端口、外层源地址和接口名，不修改报文。 |
| 红外和触控 | SE9 以 1.92 MHz、32 位字发送 HAL 编码的波形，每次最多 512 KiB。GT9916 的 `resolution_factor` 反映当前输入坐标倍率，`touch_finger_status` 提供独立的用户态状态和变更通知。默认关闭 `CONFIG_XIAOMI_VERMEER_TOUCH_MODES`，不暴露掌压节点，也不下发或恢复游戏参数。兼容 ioctl 的缓存值不能证明固件已生效。实验模式下 `palm_sensor` 控制掌压检测，`palm_sensor_data` 报告状态，游戏触控支持模式 0、2 至 8。模式 6 选择设备树中的三组专家预设，0 返回手动模式，修改模式 2 至 5 会退出预设。`switch_report_rate` 使用 0 或 1 切换报点率。未接入原始帧和自动变频策略，未验证实验命令下的触控可靠性。 |

OS4 的旧版 RM 接口只接受 root 调用的创建 VM、设置固定固件名、查询控制 vCPU 数、创建 vCPU 0 和运行请求。无通用内存映射、可选 VMID 或任意固件加载功能。此接口面向由虚拟机监控器调度的固定来宾，不支持代理调度。旧版路径自行执行 SCM 内存交接，拒绝与 `GUNYAH_QCOM_PLATFORM` 重复交接。

- 设置固件名后，工作线程配置、认证、初始化来宾，并等待 READY 和资源查询成功。调用方最多等待 5 秒。提前失败时返回加载错误。
- `stage=vcpu` 表示正在等待运行请求，最多 5 秒。仅在 vCPU 0 发出运行请求后发送 START。准备超时或提前关闭最后一个待运行句柄时取消启动，清理仍需等待 RM 确认。成功启动后，控制线程等待来宾退出通知，关闭句柄不会强制回收运行中来宾的内存。
- 实机核对 `/sys/devices/vermeer_gunyah`、`gunyah_rm_tx` 和 `gunyah_rm_rx` 中断、qcrosvm 进程持有的 VM 与 vCPU 文件描述符。节点存在不能证明来宾已启动。
- 若管理服务报告启动流程完成，但看不到 qcrosvm，用 `logcat -b crash -d` 核对本次开机的命令行、PID 和信号，再用 `logcat -b all -d -s QVirt-Mgr` 检查同一 PID 的退出记录。管理服务可在子进程异常退出后仍将流程标为完成。结合内核的 `stage`、`rc` 及来宾通知判断失败阶段。

旧版路径在 SCM 交接前完成预留区的写入与可选回读。工作线程将 WC 映射保留到 RM 认证返回，交接后不再解引用。解除映射不改变内存归属。

本板使用 `CONFIG_QCOM_TZMEM_MODE_SHMBRIDGE=y`。SCM 探测期间由 TZMem 启用共享内存桥。SMCInvoke 使用独立的缓存池，桥启用时先向 SCM 注册默认池，再调用内存保护初始化。默认池耗尽时返回分配失败。来宾的 4 MiB 借出区和其中的 PIL 元数据仍由 hypervisor 处理，主机不得为它们重复建桥。

调试版在调用 VM_AUTH_IMAGE 前采样两项状态，读取节点不会再发起 SCM 调用。

| 字段 | 解读 |
| --- | --- |
| `shm_bridge_rc` | 0 表示 SMCInvoke 默认池已注册，-95 表示 TZMem 未使用桥模式，-61 表示未取得注册结果。其他值为注册时的错误或服务返回值。 |
| `mem_prot_rc` | 默认池注册成功后才调用。0 表示服务返回成功，-61 表示未取得调用结果，其他值保留调用的错误或服务返回值。初始化返回非零时按原厂行为继续，不改变 RM 认证要求。 |

两项为零只确认默认池与 SCM 初始化路径。若 RM 仍返回错误 8，不能据此推断 hypervisor 对来宾镜像的建桥或认证结果。实机复测同时确认 `/data` 解密、首次解锁、KeyMint、指纹和远端处理器加载。若启动失败，保留原始启动镜像和故障日志，不要格式化数据。

`mem_prot_rc=7` 时按原厂逻辑将这项内存保护视为未启用，不能按 RM 错误码解读。该值可来自多个失败分支。定位时需要覆盖默认池注册后 SCM 调用本身的日志，认证窗口的 `hyp_log=quiet` 无法说明早期初始化情况。不要通过重复发起 SCM 初始化或改写返回值来验证。

若 `stage=start done=1 rc=0` 且 `rpc=56000004 rm_error=00000000`，RM 已接受启动。`vm_status=3` 表示观察窗口内最后收到运行态通知，后续存活仍需复查 qcrosvm 的 PID、进程启动时间及其 VM 和 vCPU 文件描述符。

OS4 固定来宾的 `qcom,vm-config/vdevices` 仅声明 rm-rpc，未配置虚拟 RTC。旧版 RM 路径等待 `VCPU_RUN` 后直接复查启动请求和 READY 状态，不发送 `VM_SET_TIME_BASE`。现代 RM 路径保留该请求。若内核日志出现 `56000030` 的错误 6，先核对内核版本及实际使用的 RM 路径。该请求发生在认证之后，与认证 RPC `5600000a` 分开判读。

首次解锁前后分别检查 `am get-started-user-state 0` 和 `getprop sys.user.0.ce_available`。解锁后应为 `RUNNING_UNLOCKED` 和 `true`，并确认 `/data/user/0/android`、`/data/media/0/Android` 可访问。指纹检查可对比一次实际指纹认证前后 `dumpsys fingerprint` 的成功、拒绝、锁定及 HAL 死亡计数，避免保存完整生物识别转储。

旧版来宾在 `stage=auth` 返回 `-22` 时，读取调试版的 `boot_status`，等 `done=1` 后按以下顺序核对。

1. `mdt_offset` 是签名元数据在预留区中的十六进制偏移，`mdt_size` 是十进制字节数。
2. `rpc` 记录启动线程最后收到完整回复的请求号。只有 `rpc=5600000a` 时，`rm_error` 和 `reply_size` 才属于认证。请求号为零表示没有完整回复。错误码为十六进制，`00000006` 表示参数无效，`00000008` 表示校验失败。错误码为零时认证回复应为空，非空也会返回 `-22`。
3. `auth_log` 仅在旧版 RM 的认证调用前后读取启动设备树提供的日志区。调试版要求原厂 `qcom,tz-log` 的 `rmlog-address` 和 `rmlog-size` 指向两份树共同保留的 Gunyah 区域。状态最多检查认证期间新增的最后 4 KiB，可能包含并发消息，结合 `rm_error` 判断。
   - `pil`、`request`、`parcel`、`elf`、`dtb`、`map` 分别提示 PIL 认证、请求截断、内存借出、镜像段、来宾设备树、镜像映射相关消息。
   - `none` 表示未执行，`absent` 表示缺少日志描述，`invalid` 表示描述无效，`outside` 表示预留区范围校验失败，`unmapped` 表示映射失败，`header` 表示日志头的长度超出映射边界。
   - `quiet` 表示可读长度没有增长，`busy` 表示复制过程中可读长度变化，`nomem` 表示分配失败，`other` 表示新增内容未命中已知类别。
4. `cleanup` 指示最后执行的清理步骤。`cleanup_rpc`、`cleanup_error` 和 `cleanup_size` 单独记录清理期间最后一份完整回复。清理时的 `ffffffff` 表示该请求未实现。清理错误不会覆盖启动结果。
5. `event_stage` 标识目标来宾最后一次启动通知到达的阶段。`configure` 和 `auth` 期间收到失败通知会阻止初始化，提前收到 READY 不会放行。`vm_status=-1` 表示观察窗口内未记录到通知。
6. 仅当认证返回校验失败且复位未实现、VMID 仍保留时，调试版在通知写入方后查询一次原厂 VM_GET_STATUS。`query_rc=-61` 表示未执行，`-115` 表示仍在查询，可稍后重读。`-110` 表示超时，`-71` 表示回复格式错误。只有 `query_rc=0` 时，`query_vm`、`query_os`、`query_app` 才有效。这是清理尝试后的快照，不能据此断定认证失败原因。
7. 当 `auth_log=absent` 且状态查询确认 `query_vm=8` 时，调试版尝试一次 ACK 的只读 GET_LOG。等 `query_rc` 退出 `-115` 后再读 `rm_log`。两次只读调用各自最多等待回复 500 毫秒，查询不改变启动或清理结果。旧版 RM 不保证支持 GET_LOG。
   - `none` 表示未查询，`unsupported`、`timeout`、`invalid` 和 `error` 分别表示未实现、超时、回复格式错误和其他调用错误。
   - 日志必须在引导树和内核树共同保留的 Gunyah 区域内，且大小不超过 256 KiB。只检查最近 4 KiB 中最后一条认证标记之后的内容，要求标记属于 VMID 50。`unrelated` 表示没有匹配的标记，其他分类参见 `auth_log`。分类可能受到并发消息影响，不能代替认证结果。
8. `hyp_log` 独立记录认证期间 hypervisor 环形日志的分类，在 `auth_log=absent` 时仍可用。需原厂 `qcom,tz-log` 启用 hyplog 且 IMEM 描述符匹配，日志区须位于两份设备树共同保留的 Gunyah 或 TZ 统计区。只检查新增内容末尾至多 4 KiB，不输出原文。其他子系统也可能并发加载固件。
   - `metadata_bridge`、`image_bridge`、`segment_map`、`dtb` 分别表示检测到创建元数据共享内存桥失败、创建镜像共享内存桥失败、映射镜像段失败或未找到设备树段的消息。
   - `quiet` 表示日志区通过范围和头部检查，认证请求前后读到的回绕计数和写入位置相同。此时没有新增消息可分类，不能据此排除 PIL 或共享内存桥故障。读取 `boot_status` 只返回已保存的分类，不会扩大采样窗口。
   - `pil_init`、`pil_auth`、`pil` 仅表示出现相应调用的日志，不能判定调用成功或失败。`absent` 表示未满足读取条件，`header` 表示环形区布局异常，`busy` 表示位置变化或回绕导致不能可靠取样，其他状态参见 `auth_log`。

旧版 RM 返回成功时，借出回复必须是有效的 4 字节句柄，配置与回收回复应为空。`stage=lend rc=-71` 且 `cleanup=retain` 表示无法确认借出结果，内核保留 VMID 和预留区。配置回复异常时先尝试复位，复位或回收未获确认时不会把内存交回主机。

调试版的 `boot_status` 只保存本次开机的状态，权限为 0400。`done=1` 时 `rc` 才是工作线程的最终结果。`writer_timeout=1` 表示调用方等待超时，后台操作可能仍在进行。`stage` 显示当前或最后执行的步骤，包括请求固件（`firmware`）、加载分段（`mdt`）、PAS 认证（`auth`）、等待来宾就绪（`ready`）、查询资源（`resources`）和请求启动（`start`）。`vm_status` 是收到的最后一条来宾状态，-1 表示尚未收到，2 为就绪，3 为运行，8 为初始化失败，9 为退出。

### OS4.0.2.0.XNKCNXM 相册播放

DDK 覆盖层的 `media_codecs_sw.xml` 同时挂载到 vendor 的三份媒体清单。构建从同版 `/etc/media_codecs_kalama_vendor.xml` 选取普通 HEVC 解码器和可选的 QTI 杜比视界解码器模板，在 `video_system_specs.json` 启用 `c2.qti.dv.decoder`。配置采用 Kalama 模板的 Profile 5、8、9，实际支持范围以设备注册结果为准。未启用安全解码器和杜比视界编码器。

构建从同版 vendor 提取 `libqcodec2_v4l2codec.so`，核对输入和输出 SHA-256，将缺少 KGSL 时的解码回退格式从 YV12 改为 Venus NV12（0x7fa30c04）。仅对普通杜比视界解码器采用与 HEVC 相同的过滤器匹配标志（0x2），使 QC2 可以加入图像转换器。安全组件和编码器的标志保持原样。GPU 探测、禁用 UBWC 和录像转换配置保持原样。`verify-boot` 检查解码库、媒体清单和 QC2 配置。回归时在相册与动态壁纸之间切换，检查桌面与控制中心的模糊。若壁纸报 `error creating EGLImage`，核对相邻记录中的尺寸、步幅、usage 和格式，`842094169` 表示 YV12，`2141391876` 表示 Venus NV12。另查 FFmpegDecoder 是否接管了播放，软件解码正常不能证明硬件输出已能导入。

构建核对同版 `libqcodec2_imgtxrfilter.so` 的输入和输出哈希。请求输出 Venus NV12 时，过滤器对线性 Venus NV12 输入改选 RGBA8888（1），对 P010（54）输入改选 RGBA1010102（43）。8 位路径用 VNDK 的 `NV12ToABGR`，小端内存顺序为 RGBA，色度从对齐到 32 行的亮度平面之后读取。该转换采用 BT.601 限幅范围，需核对 BT.709 片源的色差和高帧率播放负载。

10 位路径中，QC2 检查线性布局、步幅、扫描行、偏移和容量，按 BT.2020 限幅范围转换为全范围 RGB，保留 PQ 或 HLG 编码值。该路径假定输入使用 BT.2020 限幅范围，其他矩阵或全范围片源需单独验证。显式 NV12 输出仍采用 8 位抖动转换。1080p 和 4K 分别最多使用四和八个线程，每次领取 16 行，ARM64 使用 NEON 连续读取。

动态壁纸检查 1224×2656 图层的 EGL 导入、解锁和息屏唤醒。输入步幅为 2560 字节，RGBA 输出步幅为 5120 字节。用媒体统计检查视频组件、播放时长与掉帧，另用 `dumpsys SurfaceFlinger` 区分视频图层与主屏合成缓冲区的格式。默认保留系统原厂显示库，图层为 10 位时主屏仍可能采用 8 位合成。

#### 可选的 PQ 主屏合成测试

将原厂 `/system_ext/lib64/libsurfaceflinger.so` 放到所选 `vendor.img` 旁。仅支持上述 ROM，文件 SHA-256 为 `ffb46ce362375a795a7960373ce82ed48ef399a36b048c77cc3c3ca28abdfc29`。不提供此文件时使用原有路径，提供了不匹配的文件则停止构建。启用后 EROFS 使用 256 KiB 压缩簇和 Zstd 级别 19，保留 ram15 的 64 MiB 限制。启动时仅当实际 system_ext 目标库的长度、哈希和 SELinux 标签匹配才绑定覆盖文件。不要单独将此显示库用于缺少 AB30 支持的内核。

`Output::pickColorProfile` 使用当前可见图层的 HDR 数据空间。实体屏有 BT.2020 PQ 时请求 RGBA1010102，退出后请求 RGBA8888。虚拟屏和初始化流程保持原样。判断条件适用于所有 PQ 图层，包括使用 PQ 的壁纸。Vermeer 的 SM8550 DPU 仅为原本支持 ARGB2101010 的平面增加线性 ABGR2101010，保留原压缩和旋转限制。

分别在桌面、播放、退出和息屏唤醒后检查 `dumpsys SurfaceFlinger`。主屏 `LegacyFramebufferSurface` 预期依次为格式 1、43、1、1。切换时旧缓冲区可能暂留。确认视频连续更新，并检查 `vermeer-composer3` 的 `presentSlot` 是否报 `atomic commit failed`。封面、已分配的 AB30 缓冲区或着色器运行次数都不能单独证明扫描输出成功。若有异常，使用同版 ROM 未带可选库的完整构建回退。

普通本地播放时，分配器的能力查询与实际分配对 P010（`0x36`）使用相同的判断。杜比视界的 `0x10000020410300` 和 HEVC HDR10+ 的 `0x10000020410b00` 可走线性布局。录像仍单独精确匹配，受保护缓冲区保留原处理。若有 `Rejected allocation`，记录格式、尺寸和完整 usage。

覆盖层保留原厂 `ro.surface_flinger.has_HDR_display=true`。在已授权的调试机上用 `adb shell dumpsys media.metrics` 核对实际组件和首帧，用 `adb shell dumpsys display` 查看 `mSupportedHdrTypes`。属性值本身不能证明 Composer 已上报 HDR10+ 或面板已按动态元数据输出。

### OS4.0.2.0.XNKCNXM 启动预读、网络和图形

- `drivers/platform/xiaomi/vermeer/iorap.c` 对接 ROM 的 `iorapd` v2 顺序预读和 v3 首次访问区间接口。系统用户通过 `/dev/iorap_dev` 控制采样，目标应用 UID 必须至少为 10000。`/proc/iorap_node/collect` 首行必须为 `iorap version: 3.0.0`，第二行显示采样状态和缓存数量。首行无法解析时 OS4 守护进程会回退到 v2。管理员可比较启动前后的 `/proc/iorap_node/stats`，区分版本探测、采样、保存、空记录、过期、查询未命中和成功取回。fetched_v3 增加只证明守护进程取走记录，不能证明页面命中。采样最多持续 10 秒，每次最多记录 64 个文件，内存缓存保留 16 份启动记录。由原厂守护进程执行预读。保留 `persist.sys.stability.PrereadEnable` 原值。每份 v3 记录最多 4096 段。目标 PID 与 UID 匹配且通过进程访问权限检查时，采样结束补查最多 32 MiB 只读文件映射的近期访问页，不清访问位。不会主动更改预读开关。
- 排查空记录时先比较 `starts` 的增量。若为零，先检查守护进程是否对该启动类型发起采样。若 `empty` 增加，再检查 `hot_target_miss`（PID 无效、进程退出或 UID 不符）、`hot_mm_unavailable`（无法取得地址空间）和 `hot_lock_busy`（读锁忙）。`hot_filtered` 统计因路径或文件大小不合格而跳过的映射，不消耗 32 MiB 额度。`hot_walks` 和 `hot_errors` 分别统计成功和失败的页表遍历次数。遍历成功时也可能没有近期访问页。
- `minet.c` 与 `minet_wire.h` 基于 [kurukurunel-xaga 的 GPL-2.0-only 实现](https://github.com/lordkryzen/kurukurunel-xaga/commit/59e5d19da3167df692656921db93e49599cafcea)，按 6.18 套接字接口适配。流量分类消息布局参考 [dada-closed-modules](https://github.com/klarnet2009/dada-closed-modules/tree/052862f0c48b492fccd05a9848f389ce06c7f3b4/ported/minet)。`minet_genl` 配置及 `minet_event` 订阅需要 `CAP_NET_ADMIN`。最多跟踪 64 个 UID 和 256 条流，按需汇报，支持 `wlan0` 活动与 3 秒空闲通知。保留系统开关和原有网络标记，未加载 ROM 内的 5.15 模块。
- `millet.c` 使用 Netlink 31 与原厂 `millet_monitor` 和 `libmillet_comm.so` 通信，仅接受 root 或系统 UID。保留对冻结应用的 Binder 请求与回复通知，补充 SIGQUIT、SIGABRT、SIGKILL、SIGTERM 生成通知。网络通道最多监听 128 个 UID，使用 MiNet 的入站套接字查询，首次匹配 TCP 时移除监听并尝试通知。关闭注册套接字时清空对应订阅。内核不主动解冻进程。模块 3 按 UID 查询 Binder 进程、线程队列和接收中的事务，经模块 2 回复忙闲状态。查看 `/proc/millet/millet_stat` 的 `binder_queries` 计数。
- 这些板级功能是兼容实现。实机分别检查服务注册、冷启动后缓存数量、MiNet 订阅和 Millet Binder 通知。原厂用户态未开启时，节点存在也不会主动采集。
- OS4 覆盖层沿用 ROM 的 SurfaceFlinger 时间预算和背压配置，移除强制跳过超广角防畸变的 `LDC.debug=192` 默认值与基础覆盖层中禁用实况照片的 `ro.product.camera.livephoto.support=5`。已有持久属性仍可覆盖默认值。同时对 OS4.0.2.0 的 `libEGL.so` 做精确哈希校验与补丁，保留驱动的 EGL 1.5 初始化，仅在 `com.android.camera` 已加载 `libEGL_vermeercamera.so` 时让 `eglQueryString(EGL_VERSION)` 返回 `1.4 Android META-EGL`，使原厂 `LiveShotManager` 走内置的 RGBA8888 与 `copyHWBufferRGBAToYUV` 回退路径，避免因缺少 `EGL_YUV_BUFFER_EXT` 在 `YuvEglCore` 失败。其他进程仍看到 `1.5 Android META-EGL`。另外，6.18 AudioReach 主音频 HAL 仅提供 `MultiMedia1..6` PCM 设备（无 `/dev/snd/comprC*` 压缩采集节点），覆盖层将 `vendor.audio.compress_capture.enabled`、`vendor.audio.compress_capture.aac` 与 `vendor.audio.feature.compress_in.enable` 置为 `false`，使实况照片的 `CircularAudioEncoder` 回退到标准 PCM `AudioRecord` + AAC `MediaCodec`，避免直接请求 `AUDIO_FORMAT_AAC_LC` 触发 `AudioFlinger::createRecord_l(-38)` 而中断动态照片录制。用相同亮度和刷新率对比 GPU 错帧增量，检查超广角取景和成片，并实拍验证实况照片开关、成片保存与回放。高亮验证要同时记录环境光、温控、HBM 模式和面板背光，14 位 `brightness_clone` 是反馈值。
- 主线 6.18 无下游 `/dev/qce`（`qcedev-mod_dlkm`）字符设备，`vendor/lib64/liboemcrypto.so` 默认启用 `vendor.wv.oemcrypto.debug.enable_ce_smmu=true` 会导致 `cp_qce_open()` 失败并退回 Widevine L3。覆盖层设置 `vendor.wv.oemcrypto.debug.enable_ce_smmu=false` 以跳过 CE SMMU 虚拟地址映射（保留 `qcom,qseecom` DMA-BUF 与 SMCInvoke 通道）。验证实际级别使用 `dumpsys android.hardware.drm.IDrmFactory/widevine`（而非 `dumpsys media.drm`）；`persist.vendor.sys.pay.widevine` 是持久属性，需由 `MTService::widevine_get_version()` 重新调用 `wv_check_keybox()` 后更新，不要手动改写。`AMediaDrm_getProvisionRequest` 已验证可生成 L1 证书请求（`status=0`、`resourceRatingTier=3`），实际 `decrypt_cenc` 与安全视频播放待 L1 证书在线下发后实测。另 `OS4.0.2.0.XNKCNXM` 的 `vendor`、`odm` 与 `vendor_dlkm` 均未提供 StrongBox KeyMint HAL，`SpuKeymasterUtils::is_spu_km_enabled()` 固定返回 `false`，`keystore2` 启动打印 `No StrongBox Keymint available, so no RoT transfer` 属预期行为；早期 `keymint_set_version ret: -40` 与 `abort_operation ret: -28` 均为无害提示。
- 人脸安全链路在 SHM Bridge 模式下要求按缓冲实际 ACL（`k70_dmabuf_copy_vmperm()` / `pack_shmbridge_acl()`）调用 `qcom_scm_shm_bridge_create()`，且 Kalama hypervisor 策略表禁止 `{CP_CAMERA=0xd: RWX, CP_CAMERA_PREVIEW=0x1d: R}`（`id=18`、`flag14=0`）建桥（返回 `ret=92`）。`face_unlock.py` 现仅在 `GRALLOC_USAGE_HW_COMPOSER`（`0x800`）置位时给 `allocator-service` 附加 `CP_CAMERA_PREVIEW`（`0x30`），否则保持 `CP_CAMERA`（`0x10`）。人脸解锁已实机验证通过；人脸录入预览路径的 `0x800` 门控日志尚未复测，且预览框顺时针旋转 90° 仍属已知限制（需 UBWC 安全缓冲配合 SM8550 DPU9 inline rotation 及 `k70_c3_shim.c` 解析 `transform`）。
- QC2 对大帧按完整色度行分块，CPU 将 RGBA 转为线性 NV12。录像中，Route-B 分配器将相机的灵活 YUV 420（`0x23`）按线性 NV12 排布。转换为 Venus NV12（`0x7fa30c04`）时，仅在尺寸、步幅、扫描行、分配大小和偏移符合该布局时直接复制亮度及交错色度。1080p 的色度从第 1088 行后开始。其他布局交给原厂转换器。妙享回归时核对硬件 HEVC 编码器、帧率与 CPU 占用。HDR10+ 另需验证 10 位输入和成片动态元数据。
