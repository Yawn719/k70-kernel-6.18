# Vermeer 外部模块、HAL 和厂商覆盖层

[项目构建指南](../../../README.zh-CN.md) · [维护规则](../../../AGENTS.md) · [模块构建清单](build/modules.mk) · [镜像构建规则](build/images.mk)

本目录管理 Redmi K70 的外部模块和 Android 用户空间适配。默认 `GKI_DDK_COMPAT=1` 会为当前内核编译模块，更新厂商 EROFS 覆盖层，并把它放入配套启动镜像。板级内核代码集中在 [drivers/platform/xiaomi/vermeer](../../../drivers/platform/xiaomi/vermeer/)。

## 构建与核验

在仓库根目录执行，替换为对应的官方全量 OTA。每个版本使用独立输出目录。

```bash
ROM=/path/to/vermeer-full-ota.zip
OUT=out/os402
args=(ROM_ZIP="$ROM" OUT_DIR="$OUT" KBUILD_BUILD_VERSION=v1)
make -f build.mk -j"$(nproc)" "${args[@]}"
make -f build.mk "${args[@]}" verify-boot verify-modules
```

仅编译模块可指定 `vendor-modules`，仅生成覆盖层可指定 `overlay`。这两步不会替你重新打包已有启动镜像。发布前运行上面的完整构建和校验。

1. `kernel` 生成 `vmlinux.symvers`，默认构建还将其复制为 `Module.symvers`。单独运行 `modules_prepare` 无法提供导入符号的 CRC。
2. `build/modules.mk` 通过 `M=` 指向源码，`MO=` 指向 `OUT_DIR/vendor-modules/<目录名>`。`cam_generated_h` 也在输出目录内生成。模块间通过 `KBUILD_EXTRA_SYMBOLS` 使用本轮依赖的 `Module.symvers`。
3. [overlay.py](scripts/overlay.py) 在临时目录提取基础 EROFS，按 `release_modules` 选择并去除模块调试段，更新 HAL、属性、挂载表和 init 配置，再生成 `OUT_DIR/gki-ddk-assets/vendor-overlay.erofs`。
4. [verify_modules.py](scripts/verify_modules.py) 从 EROFS 逐个读回 `.ko`，与同一构建使用 `llvm-strip --strip-debug` 处理后的文件逐字节比对。随后检查 `vermagic` 的内核版本、`aarch64`、`modversions` 和导入符号 CRC，拒绝重复提供者或找不到的导入。`verify-boot` 再核对启动镜像携带的 DTB 和覆盖层。

## 八个目录与十五个发布模块

表中省略 `.ko` 后缀。两份 IPA 快照能分别生成同名模块，打包清单指定每个文件的来源。不要把两个构建目录的产物简单合并。

| 源码目录 | 放入 EROFS 的模块 | 构建依赖 |
| --- | --- | --- |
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

## ROM 与数据策略

配套的原厂 `init_boot.img` 和 `vendor_boot.img` 启用原厂挂载布局并保留 Boot Control 服务。提供同版本 `vendor.img` 时检查 Composer 和 Boot Control 服务路径及 VINTF。其同目录的 `system-init.rc` 用于保留原厂 APEX 激活次序。OS4.0.2.0 使用原厂版本属性、SELinux 类型与上下文，并补充本板的显示等规则。其他版本若出现服务声明或加密配置不匹配，应先核对目标 ROM 的实际内容。

- F2FS `/data` 必须使用预期的 userdata 设备和 `inlinecrypt`。`fileencryption`、`metadata_encryption`、`keydirectory` 逐项对照 ROM，并引入 `check`、`quota`、`checkpoint=fs`。默认不把 `formattable` 加入 `/data`，不要用格式化选项处理挂载故障。
- EROFS 解包需要保留属主、权限及 `security.selinux`。脚本在已有 inode 上更新文件，新增文件继承同类文件标签，最后由 `fsck.erofs` 检查。依赖见 [工具说明](../../../tools/erofs/README.md)。
- 拆分模式把覆盖层加入 vendor_boot 的 platform ramdisk。独立模式在最后一次链接时嵌入内核。内核将其暂存到 `ram15`，当前容量上限为 32 MiB。`GKI_DDK_COMPAT=0` 使用基础 EROFS，无法代表当前模块组合。

## CDSP 启动与待机排查

[CDSP 适配](../../../drivers/platform/xiaomi/vermeer/cdsp.c) 只匹配 Vermeer 的 SM8550 CDSP。普通系统沿用 ROM 的 `early-boot` 动作，由原厂服务向只写节点 `/sys/kernel/boot_cdsp/boot` 写入 `1`。保留 ROM 的 `vendor_sysfs_boot_cdsp` 标签。工作队列异步启动，重复请求不重复持有 remoteproc 引用。未收到请求时，注册约 90 秒后安排一次兼容启动。Recovery 保留原有自动启动路径。ADSP 与调制解调器不使用此节点。

查找 `Vermeer CDSP boot via init rc=0` 或 `via fallback`。结合 `/sys/class/remoteproc/remoteproc*/name` 和 `state` 判断状态，序号可能变化。若见 `sleep_statsi.c:532`，对照首次上电、异常和重新上线时刻，再查整机的启动计数与休眠记录。CDSP 局部恢复不能单独解释整机重启。

板级 PM 日志从 pmsg 区域末尾缩减出独立 4 KiB 页，在页头附近的镜像和两个远距离槽位写入阶段号、序号、开机秒数及 AOSD/CXSD/DDR 计数。pmsg 起始地址不变，console 与 dmesg 边界不变。内核不依据保留数据执行电源操作，校验失败的记录不参与阶段判定；启动时打印清理前的槽位首字用于核对记录是否真的跨复位保留。

## WLAN 模块加载

默认 DDK 覆盖层的 `wlan_modules/` 按 [wlan.py](scripts/wlan.py) 中的顺序加载七个模块。首个加载失败会终止本次序列。Android 构建参数 `WLAN_LOAD=ready` 等待厂商模块就绪，`late` 还等待 `sys.boot_completed=1`，`off` 省略 Android 自动加载服务。三种模式均保留 Recovery 加载入口。构建和校验应使用相同的 `WLAN_LOAD`。

板型匹配 `xiaomi,vermeer`、`androidboot.hardware.sku=vermeer` 且 `androidboot.hwc=CN` 时，[wlan.c](../../../drivers/platform/xiaomi/vermeer/wlan.c) 为 CNSS 指定 `bd_n11.elf` 和 `regdb_xiaomi.bin`。排障时核对实际请求的文件名和固件目录。

Vermeer 的 Kiwi 端点使用 `power-ctrl-mode = <2>`，由 PCI pwrseq 管理 WCN7850 共享供电和 WLAN_EN。CNSS2 保留首次 MHI 启动前的 D0 状态。设备树未选择此模式、机型不匹配或由固件管理供电时，不启用这条路径。

当 CNSS2 成功进入系统挂起 WoW 状态时，会通知板级 WLAN 休眠状态。符合条件的 s2idle 中，PCIe RC0 通过 LPASS 的 `pcie_drv` rpmsg 服务握手，第一次验证后，后续在 `AUX`、`RCHNG`、`PIPE`、`CLKREF` 四路时钟仍由 AP 持有时才执行交接。检查 `DRV handshake mode`、`DRV RC0 handed to LPASS` 和 `DRV RC0 reclaim`；通道缺失、CLKREQ 被占用、存在待处理唤醒或协议失败时，AP 保留时钟并停止本次开机的后续交接。L1SS 睡眠在释放时钟后由 `ENABLE_L1SS_SLEEP` 请求，不要求交接前已进入 L1SS。超时值默认 100000 微秒，可用设备树属性 `qcom,drv-l1ss-timeout-us` 覆盖。动态 TSF 同步未启用时，恢复路径只记录调试信息，不再报告 Host TSF sync 初始化错误。

`/sys/module/cnss2/parameters/boot_status` 在 CNSS2 驻留时提供只读状态。各项可能来自不同的重试，缺项可能表示尚未返回或未走该分支。

| 字段 | 核对内容 |
| --- | --- |
| `platform`、`power` | 平台探测、初始上电调用。平台成功仍需单独确认 PCI 探测 |
| `pci`、`msi`、`controller` | PCI 探测、MSI 分配和 MHI 控制器注册 |
| `register`、`mhi` | QCACLD 向 CNSS2 注册、启动 MHI。注册可能包含异步步骤 |
| `qmi`、`memory` | WLFW 服务到达处理、固件内存分配和应答 |
| `regdb`、`bdf`、`m3` | 监管数据库、板级文件和 PHY 微码。监管数据库失败可继续，需结合后续字段判断 |
| `hdd` | 固件就绪后调用主机驱动探测的结果。另查 `/sys/class/net/wlan0` 确认接口 |

QCACLD 读取 ROM 的 INI 后，仅在 Vermeer 的 Kiwi v2 启用 `qcom,cnss-kiwi` 节点、`power-ctrl-mode = <2>` 且无 `firmware-managed-resources` 时，设置 `shutdown_bootskip=true` 和 `iface_change_wait_time=0`。这样首次注册和最后一个接口关闭后均不安排 PSOC 空闲关机。保留接口关闭和运行时电源管理。通过 `/sys/module/kiwi_v2/parameters/on_status` 核对 `boot_skip=1 keep_fw=1`。DDK 不生成 INI 覆盖副本。不得把 persist 中的设备 MAC 文件打包到覆盖层。

Vermeer 的 PCI pwrseq 模式默认允许每次 CNSS2 探测后最多一次自动恢复。仅在完成注册、HDD 探测及固件就绪后，运行期 RDDM、MHI 致命错误或固件断言触发失败才可进入重启流程。普通启动失败和超时不触发这次重启。卸载、启动、空闲重开、休眠切换和关机均不重试。保留转储和显式禁用恢复的设置。空闲重启失败以 `-EIO` 唤醒等待者。重启完成以固件就绪和主机驱动重新初始化为准，失败后不循环复位。`cnss_set_pci_link()` 本身仍不为 Kiwi 执行复位。在恢复状态关闭链路前，Vermeer 的 RC0 调用 `vermeer_pcie_reset_endpoint()`，仅匹配 domain 0 的 `17cb:1107` 和 `qcom,pcie-sm8550`。该路径先回收可能交给 LPASS 的时钟，再关闭 RC0 主机控制器和 PHY，并保持 PERST，通过现有 PCI pwrseq 消费者将 WLAN 目标断电 100 毫秒后重新上电，然后执行完整主机初始化、核心复位、根端口配置与 LTSSM 启动，并通过 `dw_pcie_wait_for_link()` 等待链路恢复。pwrseq 以引用计数管理共享电源，蓝牙仍使用时只切换 WLAN 使能。CNSS2 对 Kiwi 的恢复事件做原子合并，前一轮 RDDM 产生的重复事件不会在新的 MHI 重启等待 `FW_READY` 时触发中止。失败日志同时输出 LTSSM 和链路状态。检查 `K70PCIE: Kiwi WLAN power cycled`、`K70PCIE: Kiwi endpoint reset over PERST`、`Kiwi MHI restarted, waiting for firmware ready` 和 `K70PCIE: Kiwi PERST recovery failed`。

DP 暂存先于主机 Peer 创建的固件映射。若非 WDS 的 UNMAP 先到，按 SoC、Peer ID、vdev 及可用的 MAC 地址撤销对应映射并清理暂存的 ADDBA。旧格式的全零地址只匹配前三项。已建立的 Peer 仍走正常释放路径。排查 `invalid_peer_unmap` 时核对同一接口的映射、撤销和 ID 复用顺序。

STA 接收路径按包判断是否需要 `qcom_rx_wakelock`。低吞吐下已认证接口的单播或本机 ARP 请求可按 `rx_wakelock_timeout` 持锁，后续 IP 组播不续期。对照 `dumpsys suspend_control_internal` 的事件增量和内核 `Abort` 记录检查休眠中止。此锁与 Android 通信服务的 `QcrilOemhookMsgTunnel` 分开统计。

Kiwi 构建打开 `CONFIG_BUS_AUTO_SUSPEND` 和 `CONFIG_FEATURE_WLAN_EXTSCAN`。在上述保留固件模式下，接受 `ON` 后或仍有打开的接口时，QCACLD 的运行时挂起回调返回 `-EBUSY`。没有开启请求且所有接口都已关闭时才允许总线自动挂起。此限制可能增加 Wi-Fi 开启期间的耗电。运行时挂起仍受 ROM 的 `gRuntimePM`、MSI 数量、工作模式和总线活动约束。系统休眠时，若 Vermeer 的 WCN7850 已进入 MHI M3，QRTR 的晚期挂起和早期恢复回调沿用控制器记录的状态，避免在 PCI D3hot 时读取寄存器或重建 IPCR 通道。CNSS2 恢复期间，PCI 挂起返回 `-EAGAIN`，恢复结束后系统再发起休眠。驱动模块未启用时，cfg80211 挂起和恢复返回成功，HDD 上下文为空时返回 `-ENODEV`。

默认 HAL 保留 DriverTool 的非阻塞开关。DDK 构建只在所选 vendor 的 64 位 Wi-Fi 库和 HIDL 服务摘要均匹配时，才将原厂库原样放入 `/vendor/lib64/libwifi-kiwi.so`。接口表整组加载，句柄和事件线程归同一实现所有。库缺失、入口初始化失败或关键槽位不全时回退到内置 nl80211 实现。回退模式不提供完整链路层统计、后台扫描、APF 和 ND 卸载。不能以接口表加载成功代替功能实测。

## Android 服务与硬件验证

| 组件 | 构建和运行关系 | 需要实机检查 |
| --- | --- | --- |
| [Composer3](prebuilts/composer3-service) | 预编译 ARM64 PIE，来自旧 Route-B 覆盖层，保留缩放、60/90/120 Hz 适配，并修正自定义色轮 `0xFFRRGGBB` 色温的无符号判断。仓库没有服务的 C++ 源码，默认文件校验 SHA-256。`COMPOSER3_SERVICE` 可指定兼容的 AIDL Composer3 服务 | 首屏、旋转、三档刷新率、色温预设与色轮调节、熄屏恢复 |
| [DisplayFeature](prebuilts/displayfeature-service) | 预编译 ARM64 PIE，来自基础覆盖层，同步色彩模式与色温状态，并修正切换色彩风格（`mode=0/1/2`）时忽略负值 `0xFFRRGGBB` 色轮色温的问题。默认文件校验 SHA-256，可通过 `DISPLAYFEATURE_SERVICE` 覆盖 | 色彩风格切换、自定义色轮色温同步与重启恢复 |
| [N11 面板驱动](../../../drivers/gpu/drm/panel/panel-xiaomi-vermeer-n11.c) | 刷新率切换后按 ≥ 1 帧间隔恢复 Novatek 自动 Gamma 更新（`0xCC=0x00`），并在 `DBV <= 0x62`（98）边界切换 32-pulse 3840 Hz PWM 与 16-pulse EM 周期（含 LHBM 退出恢复） | 高/中/低亮度连续拖动色彩一致性、60/90/120 Hz 切换后低亮度 Gamma 与指纹 LHBM 恢复 |
| [Wi-Fi HAL](hal/wifi/vermeer_wifi_hal.cpp) | 匹配的原厂接口表优先，内置 nl80211 实现用于回退。`WIFI_HAL_LIB` 可覆盖自动生成的 `libwifi-hal.so` | 双 WLAN、热点、MAC 随机化和待机重连 |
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

使用 OS4.0.2.0.XNKCNXM 的 vendor 镜像构建 DDK 覆盖层时，[vermeer-aod](hal/display/aod.c) 在系统启动完成后由 init 启动，沿用 DisplayFeature 的可执行文件标签和 system 身份。它通过 `doze_state` 的 sysfs 通知跟踪会话，仅在 DOZE 和 DOZE_SUSPEND 期间通过厂商传感器桥订阅标准光线与距离事件。0 至 300 lux 按分段曲线映射到 AOD 亮度码 341 至 4095（`0→341, 5→900, 20→1800, 70→3000, 150→3700, 300→4095`），超过 300 lux 保持上限。相对上次成功写入的变化不足 48 个码值时抑制抖动，端点和遮挡切换除外。距离小于 1 cm 时优先隐藏，移开后恢复到最新光照对应的亮度。映射范围为板级初值，面板实际发光亮度与码值的关系尚未标定。

客户端向 `doze_brightness` 写入 `ambient <session> <level>`，只接受当前奇数会话。341 至 4095 直接写入七字节 0x51 的 AOD 字段，3 将该字段置零并保留低功耗模式。兼容旧客户端的 1、2 高低亮命令。可见亮度间调节只选第 0 页并更新亮度，遮挡、恢复和失败重试使用完整序列。`aod_dbv` 记录发送成功的码值，指纹和退出低功耗仍选用最接近的原有高低亮配置。指纹临时切换和普通亮屏不受遮挡写入控制。排查时同时核对 `dumpsys sensorservice` 中该客户端的订阅是否随退出 AOD 释放，注意系统其他服务也可能使用光感。直接使用基础覆盖层的构建没有此客户端。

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

OS4.0.2.0.XNKCNXM 的相机覆盖层保留 `numPCRsBeforeStreamOn=1` 和 `enablePreviewFusion=TRUE`，并将 DXG、CMS 两组 `wideBinningModeSwitchThre` 的启用字段置零，保留 SAT 变焦阈值，避免后置 4K 录像跨镜头时进入会冻结 SOF 的传感器模式切换。覆盖层在构建时校验 `/lib64/libSNPE.so` 的输入与输出 SHA-256，并将 CPU 线程池两处工作线程构造中的 2000 ms 自旋超时写为零，避免无 CDSP/KGSL 的 Route-B 回退到 SNPE CPU 推理时以 `sched_yield` 持续占满全核，工作线程空闲时直接通过条件变量休眠，`verify-boot` 会校验这些结果。用双指和变焦轮盘分别从 1× 缓慢滑到 0.6× 再返回，检查跨镜头时的最大帧间隔、视角跳变、曝光衔接和录像连续性。

后置 HDR10+ 4K/30 使用的 P010 分配请求仅允许精确 usage `0x10000040430322` 走线性布局，其他格式和受保护缓冲区仍沿用原厂路径。该白名单由 `allocator-service` 的输入与输出 SHA-256 约束，播放所用的 P010 另按下文的两项用途检查。预览 LDC 在输入缓存后按三条横向 stripe 并行处理不小于 640×480 的帧，小帧保留单线程路径，主机测试覆盖均匀大帧和双平面步幅。

复测时固定光照、取景和倍率，对比开机首次进入拍照、切换录像再回拍照、再次打开相机三次的首帧延迟、前五秒最大帧间隔、`dumpsys media.camera` 帧方差与丢帧以及相机提供程序线程的 CPU 占用。仅 OS4.0.2.0.XNKCNXM 的覆盖层安装 `hal/camera/ldc.c` 构建的 `libalLDC.so` 和 `libalAILDC.so`，在 ODM 挂载后核对标签并绑定到 `/odm/lib64`。两个库分别实现该版预览节点和照片插件使用的缓冲区接口。CPU 先缓存输入，再按传感器裁切范围和 3280×2464 超广角实拍直线拟合的径向曲线，对亮度和交错色度双线性重采样。仅支持等尺寸双平面输入输出，保留插件的开关和调用时机。校正针对镜头几何，未实现原厂 AI 人脸及主体形变补偿。

`verify-boot` 将两个库与本轮编译结果逐字节比较。同一版本的 `camera.xiaomi.so` 在构建时检查输入与输出 SHA-256，保留应用请求的录像防抖参数。小尺寸录像的兼容路径在会话参数 `com.xiaomi.sessionparams.EnableVideoHDR` 非零时保留原始 `0x8004` 模式，其他会话继续按帧率选择模式。校验还会检查 HAL 哈希与本轮 QC2 库。实机检查 0.6× 横竖屏预览、成片四边直线及颜色，切换 1× 和防畸变开关后复测，并检查首次与再次启动的预览帧间隔。

OS4.0.2.0 保留原厂 `CameraMode::canDoSr()` 变焦判断与 ArcSoft 多帧超分插件（`libarcsoft_mf_superresolution.so`）。在无 `/dev/kgsl-3d0` 的 Route-B 内核上，原厂 `libOpenCL.so` 经 `libCB.so`/`libgsl.so` 退化为 stub-GPU 模式，所有 OpenCL kernel 静默空操作并输出全零 Y 平面，而 CPU 侧 UV 正常，导致 1.4× 及以上超分成片极暗且发紫；同时 ArcSoft 先通过 `libvndksupport.so` 加载 `libOpenCL.so`，并在无 GPU 设备时直接返回初始化失败。覆盖层编译并绑定同名 `/vendor/lib64/libOpenCL.so` 适配层（沿用 `libSNPE.so` 的 `same_process_hal_file` 标签）：转发到 `libCB.so` 时沿用该版原厂分派层的全局锁约定，三个内核参数设置接口直接转发，仅对两个校验大小和 SHA-256 精确匹配的 OS4.0.2.0 ArcSoft MFSR 二进制在 CPU 侧执行 Y 平面金字塔去噪、细节融合与上采样。`verify-boot` 会与本轮编译产物逐字节比对。实机需对比 1.3×、1.4×、2×、5×、10× 的成片亮度、色彩、细节、Y/UV 对齐与处理时间，并复测 HDR、夜景及连拍。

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
| MIST | `/sys/module/mist/parameters/dflt_bw_enable` 和 `dflt_lat_enable` 默认关闭。开启后随 Metis 提频申请 LLCC 至 DDR 的峰值带宽（2929000 kB/s）和 CPU 延迟上限（100 微秒）。带宽路径不可用会返回错误。Metis ioctl 联合请求提频和选核时，若带宽投票失败则保留此前的线程提示。 |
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

旧版 RM 返回成功时，借出回复必须是有效的 4 字节句柄，配置与回收回复应为空。`stage=lend rc=-71` 且 `cleanup=retain` 表示无法确认借出结果，内核保留 VMID 和预留区。配置回复异常时先尝试复位，复位或回收未获确认时不会把内存交回主机。

调试版的 `boot_status` 只保存本次开机的状态，权限为 0400。`done=1` 时 `rc` 才是工作线程的最终结果。`writer_timeout=1` 表示调用方等待超时，后台操作可能仍在进行。`stage` 显示当前或最后执行的步骤，包括请求固件（`firmware`）、加载分段（`mdt`）、PAS 认证（`auth`）、等待来宾就绪（`ready`）、查询资源（`resources`）和请求启动（`start`）。`vm_status` 是收到的最后一条来宾状态，-1 表示尚未收到，2 为就绪，3 为运行，8 为初始化失败，9 为退出。

### OS4.0.2.0.XNKCNXM 相册播放

DDK 覆盖层的 `media_codecs_sw.xml` 同时挂载到 vendor 的三份媒体清单。构建从同版 `/etc/media_codecs_kalama_vendor.xml` 选取普通 HEVC 解码器和可选的 QTI 杜比视界解码器模板，在 `video_system_specs.json` 启用 `c2.qti.dv.decoder`。配置采用 Kalama 模板的 Profile 5、8、9，实际支持范围以设备注册结果为准。未启用安全解码器和杜比视界编码器。

构建从同版 vendor 提取 `libqcodec2_v4l2codec.so`，核对输入和输出 SHA-256，将缺少 KGSL 时的解码回退格式从 YV12 改为 Venus NV12（0x7fa30c04）。仅对普通杜比视界解码器采用与 HEVC 相同的过滤器匹配标志（0x2），使 QC2 可以加入图像转换器。安全组件和编码器的标志保持原样。GPU 探测、禁用 UBWC 和录像转换配置保持原样。`verify-boot` 检查解码库、媒体清单和 QC2 配置。回归时在相册与动态壁纸之间切换，检查桌面与控制中心的模糊。若壁纸报 `error creating EGLImage`，核对相邻记录中的尺寸、步幅、usage 和格式，`842094169` 表示 YV12，`2141391876` 表示 Venus NV12。另查 FFmpegDecoder 是否接管了播放，软件解码正常不能证明硬件输出已能导入。

构建核对同版 `libqcodec2_imgtxrfilter.so` 的输入和输出哈希。仅当输入为 P010（54）且请求输出 Venus NV12 时，过滤器改选 RGBA1010102（43）。QC2 检查线性布局、步幅、扫描行、偏移和容量，按 BT.2020 限幅范围转换为全范围 RGB，保留 PQ 或 HLG 编码值。该路径假定输入使用 BT.2020 限幅范围，其他矩阵或全范围片源需单独验证。显式 NV12 输出仍采用 8 位抖动转换。1080p 和 4K 分别最多使用四和八个线程，每次领取 16 行，ARM64 使用 NEON 连续读取。

动态壁纸检查 1224×2656 图层的 EGL 导入、解锁和息屏唤醒。输入步幅为 2560 字节，RGBA 输出步幅为 5120 字节。用媒体统计检查视频组件、播放时长与掉帧，另用 `dumpsys SurfaceFlinger` 区分视频图层与主屏合成缓冲区的格式。默认保留系统原厂显示库，图层为 10 位时主屏仍可能采用 8 位合成。

#### 可选的 PQ 主屏合成测试

将原厂 `/system_ext/lib64/libsurfaceflinger.so` 放到所选 `vendor.img` 旁。仅支持上述 ROM，文件 SHA-256 为 `ffb46ce362375a795a7960373ce82ed48ef399a36b048c77cc3c3ca28abdfc29`。不提供此文件时使用原有路径，提供了不匹配的文件则停止构建。启用后 EROFS 使用 32 KiB 压缩簇和 Zstd 级别 19，保留 ram15 的 32 MiB 限制。启动时仅当实际 system_ext 目标库的长度、哈希和 SELinux 标签匹配才绑定覆盖文件。不要单独将此显示库用于缺少 AB30 支持的内核。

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
- OS4 覆盖层沿用 ROM 的 SurfaceFlinger 时间预算和背压配置，移除强制跳过超广角防畸变的 `LDC.debug=192` 默认值。已有持久属性仍可覆盖默认值。用相同亮度和刷新率对比 GPU 错帧增量，检查超广角取景和成片。高亮验证要同时记录环境光、温控、HBM 模式和面板背光，14 位 `brightness_clone` 是反馈值。
- QC2 对大帧按完整色度行分块，CPU 将 RGBA 转为线性 NV12。录像中，Route-B 分配器将相机的灵活 YUV 420（`0x23`）按线性 NV12 排布。转换为 Venus NV12（`0x7fa30c04`）时，仅在尺寸、步幅、扫描行、分配大小和偏移符合该布局时直接复制亮度及交错色度。1080p 的色度从第 1088 行后开始。其他布局交给原厂转换器。妙享回归时核对硬件 HEVC 编码器、帧率与 CPU 占用。HDR10+ 另需验证 10 位输入和成片动态元数据。
