# Vermeer 内核变更历史

[当前构建与安装指南](README.zh-CN.md) · [AI 查阅与维护规则](AGENTS.md) · [板级说明](vendor/xiaomi/vermeer/README.zh-CN.md)

这里按 Git 历史从新到旧索引修改过根目录中文指南的提交。日期取自提交作者。排查时先搜索错误原文或组件名，再用提交号查看当时的文档和实现。旧命令、默认值和实机结果只适用于相应版本。

## `896cc552ecf9` · 隔离 SM8550 显示颜色和启动时钟

- 以 `be940aa9e151` 对照 `ec47b3fc4341`，156 个已有路径共 1,143 个零上下文差异块。DPU 硬件目录的源文件与头文件、CTL 和 DSPP 实现共四个文件恢复 ACK，调整六个，保留 146 个。既有路径从 +6961/−1201 降至 +6675/−1131。含板级新增实现的本轮 drivers 差异为 +378/−356。
- 通过原生 CRTC、运行时挂起、时钟注册和 sync_state 回调接入板级策略。Gamma 直接成对写入，取消每次更新的临时分配。使用原生 MSM 参数选择虚拟平面。GPUCC、DISPCC 和 TCSR 恢复上游初始化表，按板级条件复制所需描述符。
- 46 个共享路径及十项非编译测试通过。静态核对 CTM、LUT 顺序、刷新位、时钟引用和同步顺序。合并测试跳过真实 Kbuild。未编译或上机，仍需验证有效启动参数、双管线缩放、色彩恢复、时钟交接和 RC0 唤醒。

## `bb96157c1a3b` · SMP2P 唤醒、红外和休眠诊断

- 从 `714a567f3867` 对照 `ec47b3fc4341`，158 个原有路径共 1,148 个零上下文差异块。恢复 SMP2P 和 rc-core Makefile，调整 qcom_stats、rpmhpd、qcom-pdc，153 个路径保留。公共路径从 +7251/−1201 降至 +6961/−1201，含板级新增实现的本轮 drivers 差异为 +601/−404。
- SMP2P 通过平台绑定通知启用唤醒。失败告警无法回退已完成的绑定。红外源文件原样迁移，仍用 SPI 驱动注册，同阶段初始化顺序可能变化。休眠统计按设备取数，PM 与 syscore 回调仅接入 Vermeer 内建统计驱动。PDC 仍在 IRQ 类型回调内同步写入和回滚。
- 主机静态核对 42 个共享路径、红外源码、PDC 镜像和路由函数、PM 注册及清理顺序。五项基线测试和一项 DT 测试通过。未编译、未上机，仍需验证重绑、挂起中止、实际唤醒以及红外发送。

## `3a003b4f6177`、`cdd10e8b845e` · 板级外设、相机与网络回调

- 从 `dbf94dec6b28` 对照 `ec47b3fc4341`，165 个 ACK 既有驱动路径中，六个 Kconfig 和控制台 Makefile 恢复基线，调整 9 个，保留 149 个。既有路径差异从 +7838/−1221 变为 +7251/−1201。含板级实现和迁移的本轮 drivers 差异为 +793/−687。
- 将专用菜单、早期控制台、GT9916 专家参数、CAMSS 寄存器表、RMNET 策略与 SoC 属性集中到板级目录。恢复其他机器的 Gen2 写入方式与 SM8550 默认带宽，保留原生桥接清理。移除部分重复诊断。
- 仅静态核对两张寄存器表、ioctl 编号与结构、配置定义、40 个共享路径及 Git 差异。未编译或上机，仍需验证实际配置、早期控制台顺序、相机流启停和桥接拆除。

## `83733f89a111` · 缩小 RPMh、FastRPC、USB 和 DRM 的公共差异

- 从 `2db4aab11264` 对照 `ec47b3fc4341`，166 个既有驱动路径中恢复 msm_gem_submit.c，调整 6 个，其余 159 个沿用。既有路径差异从 +7986/−1222 变为 +7838/−1221。含私有实现的本轮 drivers 差异为 +250/−217。
- RSC 将槽位限时等待、命令副本与寄存器回读移交同一组合对象中的 rpmh-vermeer.c。FastRPC 恢复 ACK 的普通消息客户端 ID 与可中断等待，Vermeer 通道保留可冻结等待，兼容 CDSP 在 INIT_RELEASE 使用载荷 PID。
- DWC3 软复位 hook 未覆盖系统挂起中止，USB 会话通过 PM 回调管理唤醒 IRQ。安全相机地址采用减法检查 32 位边界，先校验全部平面再更新准备计数。移除 GPU 提交计数打印，使用原生跟踪事件。
- 主机测试 480 项，跳过 4 项。普通版编译相关对象，关闭板级编译 112 个公共对象。调试版启用 KASAN、启动日志和 SukiSU，生效配置与上轮核验快照一致，19081 个导出符号与 CRC 一致。启动布局、22 个 EROFS 模块及 3044 项 CRC 校验通过，预编译 KernelSU 符号检查跳过。未操作设备，挂起回滚、迟到 IRQ、DSP 重启和安全预览仍待实机验证。

## `dc1ce09c2fb5` · RSC、FastRPC、IPA、USB 和安全显示回调

- 对照 `ec47b3fc4341`，从 `191bd30a17b5` 的 167 个 ACK 既有驱动差异路径中恢复 RMNET 配置头，另调整 14 个，保留 152 个。既有文件差异从 +9281/−1210 变为 +7986/−1222。计入板级新增实现后，本轮 drivers 共 +1484/−1411。
- RPMh 的定时器与 PM 回调移入同一组合驱动的 vermeer 文件。FastRPC 在发布用户前初始化引用，兼容层选择 CDSP。IPA 通过 ndo_siocdevprivate 与 RMNET newlink 建链，消除 ADD_MUX 对 RTNL 的重复加锁。移除部分网络地址日志和 USB 高频日志。
- DWC3 的时钟与供电策略、SMMU 窗口与安全页表池、DRM 安全显示状态迁入板级目录。修正窗口裁剪后上界低于起始地址的情况，在释放安全 VM 前撤销借用引用。板级接口按产品内建配置链接。
- 主机测试 477 项，跳过 4 项。普通版编译相关对象，独立配置编译内建 IPA 和 RMNET。关闭板级编译 112 个公共对象。调试版启用 KASAN、启动日志和 SukiSU，配置及 19081 个导出符号与 CRC 保持一致。启动布局、22 个 EROFS 模块与 3044 项 CRC 校验通过，预编译 KernelSU 符号检查跳过。未操作设备，仍需验证挂起、DSP 重启、蜂窝数据、USB 拔插和安全显示。

## `d9525db22820` · 复核 175 个 ACK 既有驱动路径

- 从 `3946348079d5` 出发，对照 `ec47b3fc4341`。175 个路径中 8 个恢复上游、16 个调整、151 个保留。既有文件差异从 +14178/−1048 变为 +9281/−1210。包含新增实现后，驱动目录本轮为 +3373/−3164。
- GT9916 的设备接口、坐标、异步 PM 与时钟电压策略独立编译。GCC 在注册前应用板级策略。RPMh 诊断与 PM 重试分离，导出声明留在 RSC 编译单元，避免两项类型 CRC 漂移。FastRPC 共用远端映射请求，区分本地未命中和远端返回相同错误码。
- Goodix SPI、CCI、Q6V5、LLCC、MDT、Adreno 两个驱动及 DRM atomic UAPI 恢复 ACK。以平台绑定通知、Android 远端处理器回调和已有 SCM 事件缩小公共诊断。移除部分逐阶段日志和相机寄存器转储。NVMEM 单字节策略限制在板级节点。
- 主机检查 472 项，跳过 4 项。普通版编译相关对象，调试版启用 KASAN、启动日志和 SukiSU。对照调整前 19081 个导出符号与 CRC 一致。未操作设备。关闭板级配置编译 107 个公共对象，启动布局、22 个 EROFS 模块和 3044 项符号 CRC 校验通过。触摸唤醒、相机调压、挂起恢复、DSP 和重启模式仍需实机验证。

## `c33f8e02f58a` · 缩小蓝牙、PCIe 和 DMA 堆的公共驱动差异

- 对照 `5286e61c8c8e` 和 `ec47b3fc4341`，区分 107 个上游驱动变更路径，其中 FastRPC 仍有板级差异。相对新 ACK，改动的既有驱动文件从 177 个降至 175 个。WCN 电源序列器和 rmnet_handlers.c 恢复上游内容，移除报文转储。供电诊断改用 regulator tracepoint，取消原有蓝牙分阶段日志和直接写地址的逻辑。
- PCI 电源控制跳过钩子无法表达 RC0 的复位时序，保留控制器私有接口与 noirq 回调。系统堆通过原生操作表接入板级实现。对照修改前的调试版，修正头文件可见性导致的 7 项 CRC 差异，最终 19081 个导出符号及 CRC 一致。未实机验证。

## `cd4cca398565`、`d641075a3743`、`ec34c924affc` · 同步 android17-6.18-lts 与板级回调

- 以 `d7a831b57143` 为移植起点。上游从 `8591b9b10dc0` 前进到 `9a2b741e3933`，压缩快照 `ec47b3fc4341` 的树为 `0467591cee4abc2fdb4f37422b1cf014243ed2f4`。上游变更的 194 个路径中，192 个与新树一致。`fs/internal.h` 保留板级挂载声明和 ACK 新增的管道接口。
- `drivers/misc/fastrpc.c` 兼容入口沿用新映射参数，初始化 interrupted 队列，和标准入口共用释放流程。用户链表改由最终引用回收，避免沿用旧版关闭时的重复删除。CDSP 释放、应答与远端移除共用传输引用认领机制，释放失败保留告警，移除旧 pending 遍历摘要。
- ACK 固件加载器恢复原样。早期 Adreno 两条路径改由内建参数交给原生回调，覆盖检测需看实际启动参数。SCM 诊断订阅已有完成事件，跳过传输失败，晚期初始化同步注销。只有回调注册期间的调用进入摘要。
- 原先通用 uevent 路径直接依赖高通统计驱动。因广播后无法恢复原调用者与子系统，调试版在广播前增加只读 tracepoint，板级回调同步记录限量摘要。普通版不再输出 K70UEV。SCSI 和 USB 通知仅在板级开启时使用可冻结队列。
- `d641075a3743` 的调试头改变了 genksyms 可见类型，导致 kobject_uevent 与 kobject_uevent_env 两项 CRC 偏移。`ec34c924affc` 仅在生成符号版本时隔离该头，调试版与普通版对象的两项 CRC 重新一致。
- 使用 OS4.0.2.0.XNKCNXM 本地三镜像输入，调试版启用启动日志、KASAN 和 SukiSU。check-vermeer 运行 466 项测试，跳过 4 项。check-board-off 编译 86 个对象。verify-boot、verify-modules 校验通过，覆盖 22 个 EROFS 模块和 3044 项 CRC。与原 out/debug 对比，19080 个既有符号的 CRC 均一致，新增 l2cap_chan_close_unlocked。预编译 SukiSU 无符号版本记录，未验证加载。
- 主机检查覆盖固件参数、SCM 过滤和 FastRPC 引用。普通版在独立目录配置并编译相关对象，未构建普通版整包。未操作设备，FastRPC 中断重试与迟到应答、早期 GPU 固件加载和挂起唤醒仍需实机回归。

## 未提交 · 恢复 `cnd` 与 `citsensorservice@2.0` 并核实 `factory`、`IBlackboxImpl`、`IBtTpi`

- 修复与排查（基于 `4ec95f3e7a40`；涉及 [mount.c](drivers/platform/xiaomi/vermeer/mount.c)、[overlay.py](vendor/xiaomi/vermeer/scripts/overlay.py)、[extract_rom.py](vendor/xiaomi/vermeer/scripts/extract_rom.py)、[verify_boot.py](vendor/xiaomi/vermeer/scripts/verify_boot.py)、[images.mk](vendor/xiaomi/vermeer/build/images.mk) 与 [test_rom_layout.py](vendor/xiaomi/vermeer/scripts/test_rom_layout.py)）：
  - `vendor.qti.hardware.mwqemadapter@1.0::IMwqemAdapter/MwqemAdapter` 与 `vendor.qti.data.factory@2.6::IFactory/default`：二者均由 `/system/vendor/bin/cnd`（`libcne.so`，注册 `@2.0..2.7::IFactory/default` 与 `IMwqemAdapter/MwqemAdapter`）提供；原厂 `/vendor/bin/hw/vendor.qti.hardware.factory@1.0-service` 无关（属高通 FTM 工厂 HAL `vendor.qti.hardware.factory@{1.0,1.1}::IFactory`，原厂 `disabled oneshot`）。此前 `vendor.dpmd` 与 `.qtidataservices` 每秒轮询报错，根因是 `mount.c` 在 `vermeer_route_b_binds[]` 中用 `boot_hal_disabled.rc` 遮蔽了原厂 `/vendor/etc/init/cnd.rc`；`/data/vendor/connectivity` 与原厂 `vendor_cnd` 策略已就绪。移除该遮蔽项。
  - `vendor.xiaomi.sensor.citsensorservice@2.0::ICitSensorService/default`：调用方为 `vendor.xiaomi.sensor.communicate@1.0-service`。第一层根因是 `mount.c` 用 `boot_hal_disabled.rc` 遮蔽原厂 `vendor.xiaomi.sensor.citsensorservice@2.0-service.rc`。首版 `svcfix1` 解除遮蔽后实机暴露第二层根因：`citsensor-hal-2-0` 启动约 11 s 后在 `frameBufferManager::Init()` -> `GrallocHelper::Allocate()` 中因 `hidl_handle::getNativeHandle()` 传入空指针触发 `SIGSEGV`（`SEGV_MAPERR`，地址 `0x0`，`tombstone_00..08`）并崩溃循环；原因是 Route-B Composer3 未在 `vndbinder` 注册 `display.qservice`，`qdutils::getDisplayAttributes()` 返回 `0x0`，`allocator-hidl4` 失败返回空缓冲列表后调用方未判错继续 `importBuffer(nullptr)`。在 `overlay.py` 新增 `fix_citsensor_impl()` 对原厂 `/odm/lib64/hw/vendor.xiaomi.sensor.citsensorservice@2.0-impl.so`（1,055,608 B，SHA-256 `e24098db...`）偏移 `0xf2f80` 处做 4 字节补丁（`cbz w8, 0xf306c` `0x34000768` -> `b 0xf306c` `0x1400003b`，输出 SHA-256 `7c0a8913...`），复用现有失败收尾路径跳过 CWB 帧缓冲初始化；同步接入 `extract_rom.py`、`verify_boot.py`、`images.mk` 与 `test_rom_layout.py`。`mount.c` 仅在核对原厂库长度、`u:object_r:vendor_file:s0` 标签与输入 SHA-256 后绑定补丁库，否则回退绑定 `boot_hal_disabled.rc` 保持 `citsensor` 禁用。
  - `vendor.xiaomi.hardware.blackbox.IBlackboxImpl/default`：非故障。原厂 `blackbox.rc` 为 `disabled` + `oneshot` 的懒加载 AIDL 服务（`AServiceManager_registerLazyService()`），仅由 `android.hardware.dumpstate-service.xiaomi` 按需拉起；未修改 `blackbox.rc`。反汇编确认 `main()` 与构造函数不写入 `/dev/block/by-name/blackbox`。
  - `vendor.qti.hardware.bttpi.IBtTpi/default`：原厂由 `/vendor/bin/hw/android.hardware.bluetooth@1.1-service-qti` 加载 `vendor.qti.hardware.bttpi-impl.so` 注册，后者直接依赖高通闭源 `android.hardware.bluetooth@1.0-impl-qti.so`；Vermeer 6.18 主线 `vermeer-btlinux` 与预编 `bt_qti_aux-service` 无该实现。唯一调用方 `/vendor/bin/qms` 可容忍缺失且无刷屏日志。小米 `compatibility_matrix.device.xml` 未将相关项标为 `optional`，且虚构空实现会误导 RF/SAR 状态，本次不添加桩实现也不遮蔽 `bttpi-saidl.xml`。
- 主机测试与构建校验：
  - `git diff --check` 与 `make -f build.mk check-vermeer` 通过（`Ran 464 tests in 17.474s`，`OK (skipped=7)`，`Checked 185 overrides across 10 fragments`，ACK 基线与 20 个共享路径核验通过）。未运行 `check-board-off` 与普通版（非调试）构建，也未端到端重跑 `extract_rom.py` 全量 OTA 解包路径。
  - 复用 `out/selinuxfix4-debug-sukisu`（OS4.0.2.0、`USERDATA_FSCOMPRESS=1`、`clvk`、`turnip`、`LTO=thin`、KASAN、SukiSU；未改动仓库的外部缓存目录已放入原厂 `vendor.xiaomi.sensor.citsensorservice@2.0-impl.so`）增量构建 `svcfix2`：`Vendor EROFS` 61,591,552 B，`ram15` 余量 5,517,312 B；`verify-boot` 与 `verify-modules` 通过（187 个 SELinux 标签、7 个 WLAN 模块 / 1102 CRC、22 个 EROFS 模块 / 3044 CRC）。
- 实机验证（国行 `OS4.0.2.0.XNKCNXM`、B 槽、`6.18.70-android17-6-4k-vermeer-svcfix2`、`Enforcing`、`boot_count=111`）：
  - 刷前双读备份原 `selinuxfix5` B 槽三分区至 `vermeer-backups/os402-before-svcfix1-b-20270102/`。`svcfix2` 经 Recovery 完成 `VERMEER_DRY_RUN=1` 演练、正式刷入及三分区回读 SHA-256 一致校验（`vermeer-backups/os402-svcfix2-b-20270102/`）。
  - `sys.boot_completed=1`、`lsmod=23`、`vendor.all.modules.ready=1`、`vold.has_compress=1`、无 KASAN/BUG/Oops/panic；`/data/tombstones` 维持 64 个文件（最新为 `svcfix1` 遗留，0 个新增）。
  - `dmesg` 确认 `VERMEER FSTAB: bind /odm/lib64/hw/vendor.xiaomi.sensor.citsensorservice@2.0-impl.so rc=0`，目标路径 SHA-256 为 `7c0a8913...`、标签 `u:object_r:vendor_file:s0`。
  - `lshal` 注册（`DM,FC Y`）：`vendor.qti.data.factory@2.0..2.7::IFactory/default` 与 `vendor.qti.hardware.mwqemadapter@1.0::IMwqemAdapter/MwqemAdapter`（`vendor.cnd` PID `1863`），`vendor.xiaomi.sensor.citsensorservice@{1.1,2.0}::ICitSensorService/default`（`citsensor-hal-2-0` PID `2177`）；两进程均稳定 `running`。`dmesg` 中 `Could not find` 计数：`mwqemadapter=0`、`data.factory@2.6=0`、`citsensorservice@2.0=5`（仅启动早期竞态，之后不再增长）。
  - 按需拉起 `aidl/vendor.xiaomi.hardware.blackbox.IBlackboxImpl/default` 成功注册且无 blackbox AVC，客户端归零后自动回到 `stopped`；`IBtTpi/default` 保持未注册，无刷屏。`wlan0` 与 `rmnet_data1` 均正常工作；`vermeer-aod` 仍仅订阅非唤醒型光感。
  - 既有或未覆盖风险：启动期存在 1 条非致命 `vndservicemanag -> vendor_cnd (binder call)` AVC 与既有 `system_app` `/proc` 扫描拒绝；未覆盖拔线长时待机/唤醒统计回归（新常驻 `cnd` 与 `citsensor-hal-2-0`）、CIT/传感器校准与自动亮度实测、以及缺失 `vendor.xiaomi.sensor.citsensorservice@2.0-impl.so` 输入时的构建/运行回退实机测试。另实机 glob 见 3 个 `u:object_r:sysfs:s0` 的 `remoteproc*/power/wakeup` 属性文件（非 `sysfs_wakeup` 目录），未在本次改动范围。

## `8ca2e2e65588` · Kiwi WoW 应答和 RC0 交接回滚

OS4.0.2.0.XNKCNXM、Vermeer v2 的拔线日志中，三次 reject_rc_ack 均在固件应答后检测到 qcom_rx_wakelock。31e52f33d9ae 的唤醒锁存会拒绝本地交接。另一次 reject_pmo 由固件返回原因 7，对应 WMI_WOW_NON_ACK_REASON_ROAM。两次 arm 返回 -11 和一次 noirq 的 m3_idle 拒绝前均出现 HIF 唤醒中断。小米 5.15 WLAN 2edfe76d2940 同样对单播收包加锁并检查 WoW 拒绝。现有日志不能逐包确定唤醒来源，保留 2da5ca38e109 的逐包策略。

调试版保留 pre-wow 和 system-resume 链路记录，移除 late 阶段额外的两端配置读取。WoW 日志区分本地接受、票据有效性和已锁存唤醒，迟到应答不再借用当前轮的接受状态。另在 DAL 挂起被拒绝时保存错误码，避免 TXRX 等回滚成功后向 PCI 返回成功。未观察到本轮命中 DAL 拒绝，未实测调整后的中止率。

## 未提交 · OS4.0.2.0 最小只读/元数据 SELinux 拒绝修复与排查结论

- 修复（[overlay.py](vendor/xiaomi/vermeer/scripts/overlay.py) 在 `MAINLINE_SYSFS_GENFSCON` 增至 21 条并新增 6 条 `OS402_SEPOLICY_ALLOW` / `apply_os402_sepolicy_allow()`，同步补充 [verify_boot.py](vendor/xiaomi/vermeer/scripts/verify_boot.py) 与 [test_rom_layout.py](vendor/xiaomi/vermeer/scripts/test_rom_layout.py)）：
  - `mi_thermald`（上报 13x `search disp-DSI-0`，`camfix2` 基线 19x）：反汇编 OS4.0.2.0 `vendor.img:/bin/mi_thermald` 确认 `0x9f6e0` 与 `0x9fb68` 调用 `0xa5338()` 以 `fopen(..., "r")` 只读 `/sys/class/mi_display/disp-DSI-0/brightness_clone`（用于 `[dbv_brigntness %d]`，失败时返回 `0`）。原厂 `vendor_file_contexts:913` 将 `disp-DSI-[0-1]` 标为 `vendor_sysfs_displayfeature`，但 `vendor_sepolicy.cil` 漏授 `mi_thermald`（所属属性仅 `domain`、`mlstrustedsubject`）对该类型的只读权限。补齐 `dir (search)` 与 `file (read getattr open)`（不授写权限）。
  - `vold`（上报 10x `getattr /dev/block/sdf7`，`camfix2` 基线 12x；`persist` 节点随枚举可能变为 `sde7`）：原厂 `vendor_file_contexts:747` 将 `1d84000.ufshc/by-name/persist` 标为 `vendor_persist_block_device`，`vendor_sepolicy.cil` 仅授 `fsck_33_0` 与 `vendor_init_33_0`；`plat_pub_versioned.cil` 无禁止 `vold_33_0` `getattr` 的 `neverallow`。仅补齐元数据权限 `(allow vold_33_0 vendor_persist_block_device (blk_file (getattr)))`。
  - `vold` 写 `sysfs_memory/uevent`（上报 30x，`camfix2` 基线 30x）：实机核实 30/30 inode 均对应 `.../1d84000.ufshc/host0/target0:0:0/0:0:0:0/block/sda/uevent` 与 `sda1..sda29/uevent`；原厂 `vendor_sepolicy.cil:163` 将 `0:0:0:0` 标为 `sysfs_memory` 且仅覆写 `scsi_generic`，未覆写 `block`。在 `MAINLINE_SYSFS_GENFSCON` 新增 `(genfscon sysfs "/devices/platform/soc/1d84000.ufshc/host0/target0:0:0/0:0:0:0/block" (u object_r sysfs_devices_block ((s0) (s0))))`（`genfscon` 使用未带版本后缀的类型 `sysfs_devices_block`），保留 `0:0:0:0` 本身为 `sysfs_memory` 供 `hwinfo` 等读取 `device/{model,vendor}`。需注意原厂 `vendor_file_contexts:879-885` 将 `read_ahead_kb` 按固定盘符匹配（`0:0:0:0/block/sda/...`），当 SCSI 异步枚举将 `0:0:0:0` 分配为 `sdb` 时，`sdb/queue/read_ahead_kb` 会保持 `sysfs_devices_block` 而非 `vendor_sysfs_sd`。
  - `init` 与 `swapboost_native`（`selinuxfix4` 实机复测捕获的 2 处回归）：上述 `block` 重标后，`init.qcom.rc:263` 写 `discard_max_bytes` 命中 1x `init -> sysfs_devices_block (file write)`，`swapboost_native` 读取 `block` 命中 1x `dir (search)`。补齐 `(allow init_33_0 sysfs_devices_block_33_0 (file (write)))` 以及 `swapboost_native` 对 `sysfs_devices_block_33_0` 的 `dir (search)` 与 `file (read getattr open)`（对应其原厂对 `sysfs_memory` 的只读授权）。
  - 6.18 wakeup 节点（`camfix2` 基线 `system_suspend` 23x `sysfs` 只读拒绝，20 个 inode 全部位于 `pmic_glink.ucsi.0/wakeup` 与 `pmic_glink.power-supply.0/wakeup`）：在 `MAINLINE_SYSFS_GENFSCON` 新增 2 条 `sysfs_wakeup` 规则（共 19 条 `sysfs_wakeup`），与现网 `ucsi-source-psy` 节点一致。
- 核实为 `neverallow`、原厂设计或待进一步追踪，本次未放宽策略：
  - `cameraserver` `fowner`（上报 600x）：对比 ACK 基线 `5286e61c8c8e87c6ba1116c7b70bfe55185b71e4`，`security/`、`kernel/capability.c`、`fs/open.c`、`fs/attr.c`、`fs/namei.c` 均无改动；源于 `/system/etc/init/cameraserver.rc` 小米 `Camera_MemoryEnhance` 的 `capabilities SYS_NICE FOWNER`，而 `plat_sepolicy.cil` 仅授 `sys_nice`。实机 `camfix2`（382x，16 ms）、`selinuxfix4`（65x，4 ms）与 `selinuxfix5`（364x，seq `311..674`，12 ms）均严格出现在开机阶段单次连续突发，运行期与重启 `cameraserver` 均不复现。未追踪到具体系统调用前不盲授 `fowner`。
  - `system_server` `find IQspmhal/default`（128x）与 `vendor_qti_poweroffalarm_app` `find IAlarm/default`（9x）：原厂 `vendor_hwservice_contexts` 仅登记 HIDL（后者服务为 `disabled`），无 AIDL 条目，不放行 `default_android_service`。
  - `system_server`（51x+16x）、`zygote`（14x+12x）等读 `vendor_default_prop`：命中 `plat_pub_versioned.cil:10294` `neverallow base_typeattr_514_33_0 vendor_default_prop_33_0`。实机 `logcat` 含 `vendor.display.enable_optimal_refresh_rate`、`vendor.gpp.create_frc_extension` 与 Turnip `vendor.mesa.*` 等属性探测。
  - `mi_ric`（32x+16x）、`ffu`（8x）、`vendor_timeservice_app`（10x）、`vendor_qtidataservices_app`（10x）读 `default_prop`：命中 `plat_pub_versioned.cil:10292` `neverallow base_typeattr_221_33_0 default_prop_33_0`。实证 `MI_RIC` 通过 `popen("getprop ...")` 读取 `ro.hardware`、`ro.product.mod_device`、`ro.vendor.build.version.incremental`、`ro.miui.region`、`vendor.mi_ric.dfq.ctrl` 与未登记于 `vendor_property_contexts` 的 `vendor.mi_ric.ddr_freq_monitor`；`ffu` 读取 `ro.board.platform` 与 `ro.product.product.name`。
  - `hal_mtdservice_default` `dac_read_search` / `dac_override`（各 9x）：`mtd@1.3` 递归扫描属主混合的 `/mnt/vendor/persist`，属原厂行为，不授 DAC 绕过能力。
  - `hal_misys_default` / `hal_camera_default` / `hal_miface_default` 读 `system_prop`（各 9x）：原厂仅授 `hal_camera_default` `exported_system_prop_33_0`，不全局开放 `system_prop_33_0`。
  - `system_app` 读 `kernellog` / `hal_misys_default`（各 9x）：实机来自 `com.android.settings` 后台线程扫描 `/proc`，不扩大 `system_app` 权限。
- 主机测试、策略校验与构建（基于 `k70-camfix` `427cff7bbdc9`）：
  - `make -f build.mk check-vermeer` 通过（463 项通过、7 项跳过，185 项配置覆盖与 ACK 基线通过），`git diff --check` 通过。未运行 `check-board-off` 与无缓存冷编。
  - 实机 `secilc` 联合 6 个拆分 CIL 文件编译至 `/dev/null`：第一轮（6 条规则）与第二轮（追加 `init_33_0` / `swapboost_native` 3 条规则）均返回 0，A/B `neverallow` 对比均无差异（`2109 == 2109`）。
  - 在 `out/selinuxfix4-debug-sukisu` 复用 OS4.0.2.0 + `USERDATA_FSCOMPRESS=1` + `clvk` + `turnip` + `LTO=thin` + KASAN + SukiSU 参数增量构建 `selinuxfix5`（`6.18.70-android17-6-4k-vermeer-selinuxfix5`）：`Vendor EROFS` 60,784,640 B，`ram15` 余量 6,324,224 B；`verify-boot` 校验 185 个 SELinux 标签通过；`verify-modules` 校验 7 个 WLAN 模块 / 1102 CRC 与 22 个 EROFS 模块 / 3044 CRC 通过。
- 实机验证（国行 `OS4.0.2.0.XNKCNXM`、B 槽、`Enforcing`）：
  - 刷前双读备份 `camfix2` B 槽三分区至 `vermeer-backups/os402-before-selinuxfix4-b-20270102/`。`selinuxfix4`（启动计数 108）与 `selinuxfix5`（启动计数 109）均经 Recovery 完成 `VERMEER_DRY_RUN=1` 演练、刷入与三分区回读 SHA-256 校验一致（记录于 `vermeer-backups/os402-selinuxfix{4,5}-b-20270102/`）。
  - `selinuxfix5` 启动健康检查：`sys.boot_completed=1`、`Enforcing`、`post_boot=1`、`mpctl=1`、`surfaceflinger` / `mi_thermald` / `cameraserver` 均 `running`、Wi-Fi 已连接、`modules=24`、`ksu=1`、`vold.has_compress=1`、`modules_ready=1`、`BOOTCTL_RC=0`、`UNLABELED_WAKEUP_COUNT=0`、无 KASAN/BUG/Oops/panic；`/data/tombstones` 维持 64 个文件（最新为 1970-01-01 旧记录）。
  - 按 `audit` `seq` 去重的三方 AVC 对照（`camfix2` -> `selinuxfix4` -> `selinuxfix5`）：
    - `mi_thermald -> vendor_sysfs_displayfeature (dir search)`: `19 -> 0 -> 0`（`file read/open/getattr` 均 `0`）
    - `vold -> vendor_persist_block_device (blk_file getattr)`: `12 -> 0 -> 0`（本次启动 `persist -> sde7` 标签正确）
    - `vold -> sysfs_memory (file write)`: `30 -> 0 -> 0`（`sysfs_devices_block file write` 均 `0`）
    - `system_suspend -> sysfs (file read)`: `23 -> 0 -> 0`（`sysfs_wakeup file read` 均 `0`）
    - `init -> sysfs_devices_block (file write)`: `0 -> 1 -> 0`（`sdb/queue/discard_max_bytes` 现为 `134217728`）
    - `swapboost_native -> sysfs_devices_block (dir search)`: `0 -> 1 -> 0`（`file read/open/getattr` 均 `0`）
    - `cameraserver -> cameraserver (capability fowner)`: `382 -> 65 -> 364`（启动突发未处理）
    - 已触及域/类型无新增拒绝；整次启动相对 `camfix2` 仅见 1 条无关新增（`mediaserver -> vendor_turbosched_prop`，`NuPlayerRendere`）。本次启动 `mi_thermald` 另可见既有的 `dac_override`（5x）、`sysfs_cpu0maxfreq` 读与 `vendor.sys.thermal.bcl.boot_completed` 写拒绝，未在本次改动范围。
  - 实机标签复核：`0:0:0:0` 保留 `sysfs_memory`，`0:0:0:0/block` 及本次枚举的 `sdb`、`sdb/uevent`、`sdb/sdb1/uevent`、`sdb/queue/discard_max_bytes`、`sdb/queue/read_ahead_kb` 均为 `sysfs_devices_block`；`pmic_glink.{ucsi,power-supply}.0/wakeup` 均为 `sysfs_wakeup`；`disp-DSI-0/brightness_clone` 为 `vendor_sysfs_displayfeature`。未覆盖开机期 `cameraserver` `fowner` 系统调用追踪、物理拍照回归与拔线长时待机。

## `06d8d91de57b` · 空白 userdata 的首次初始化

- 擦除并重建 metadata 后，Android 先前对空卷调用 `mountFstab`，找不到主密钥或备份后又请求 Recovery。新增第二阶段专用挂载表。仅在首阶段 userdata 仍受板级保护时独占只读检查 Skyward 清零区、首个检查点位置和末尾块，前后各检查一次密钥目录，不再提供无条件开启格式化的构建选项。
- 通过模拟读请求覆盖两份超级块、检查点及末尾残留、异常长度、读错误、密钥目录异常和扫描期间新增密钥。首阶段挂载表保护和 Recovery 的擦除流程不变。
- OS4.0.2.0.XNKCNXM 的 B 槽实测，已擦除 userdata 且已重建 metadata，刷入局部检查版 debug SukiSU 后三份启动镜像回读一致。手机进入系统欢迎页或桌面。此轮未复测保留数据的再次启动。

## `73d5a265e79b` · Skyward 恢复出厂设置

- 已核验的 Skyward 在提交 bio 之前就被 userdata 的板级只读标记拦截，安全擦除不受支持后回退到普通丢弃时返回 EPERM。为分区丢弃和后续写零共用同一授权检查，保留显式只读、整盘和未核验 Recovery 的限制。用模拟块设备覆盖授权条件，未在真机擦除数据。

## `efa233c83a1d` · Skyward 0.7 与 OS4 全量包

- 增加 Vermeer 0.7 专用配置和 init 规则校验，避免与 Skyward 的服务发现重复启动 KeyMint 和 Boot HAL。移除 TWRP 专用写入例外、手动建卷工具和旧版 0.3 的服务注入。Recovery 挂载 vendor 不再解除 userdata 写保护。WLAN 及 OTA 脚本迁至 Skyward，vendor_boot 不再打包恢复环境脚本、清单或 BusyBox。
- 全量包的 system_ext 约 849 MiB。提取启动脚本时原先套用 128 MiB 的小分区上限，现为该分区单独设定 2 GiB 上限并保留分区摘要核对。尚未真机验证。

## `e6add0db66f2`、`08a948ae8378` · AOSS 监视区改为只读，挂起回滚跳过无睡眠的 DDR 查询

f6e0f99bd930 引入 RBSC 请求，小米 5.15 的 7fad87dc178d 在 sys_pm_vx.c 使用 CXPC。AOP.HO.5.0-00411-KAILUA_E-1 文件偏移 0xbc14 调用 0xb978 分配定时器，槽位 1 至 7 用尽且无法复用时经 0xbc46 进入 0x29b4 异常处理。0x6100 写入的 DDR 转储会替换模式字，0xbcd4 读到未知模式时直接返回，绕过 0xbbd8 的计数和停止逻辑。稳定快照不能保证后续独占。移除采样命令与写节点，保留只读解析，既不清空转储也不发送停止命令。

上次启动的首次中止已执行到 RPMh 后置日志，未见 late 边界或有效睡眠增量，没有证据证明定时器异常、DDR 覆盖或恢复查询导致复位。另对经过 late 的回滚，在 TK_OFFS_BOOT 无增量时跳过 drvs_ddr_votes，保留边界记录和原有 freqsync 一秒门槛。主机模拟覆盖无增量回滚、后续正常查询和只读解析。

OS4.0.2.0.XNKCNXM、Vermeer v2 移除主动采样后，拔线约 785 秒，重新插线后启动标识未变。53 对边界共 611.23 秒，AOSD 为 53.68 Hz、驻留 84.06%，CXSD 与 DDR LPM 均为 1.83 Hz、驻留分别为 96.37% 和 96.51%。记录到 4 次无睡眠增量跳过查询。系统统计挂起成功 52 次，失败 28 次。一次未复位不能确定此前故障原因。

### Kiwi 待机关机策略与此前复位

OS4.0.2.0.XNKCNXM、Vermeer v2 刷入后，首次采样前读到空闲。拔线约 91 秒后首次挂起尝试在约 24 毫秒内返回，未见 late 边界，随后在重新插线前复位。上次启动日志没有采样应答、panic 或有效的保留阶段，无法确认固件是否执行采样及复位原因。重启后的插线样本中 APSS XO 睡眠值为 3，不能用于计算拔线基准。

627b8b03db7c 在 PCI pwrseq 管理共享供电的 Vermeer Kiwi 上保留固件，以免下次打开 WLAN 时收不到 FW_READY。重启后实机确认 keep_fw 和 boot_skip 均开启，CNSS 发出 13 条 PDC 命令。小米 5.15 WLAN 2edfe76d2940 与当前 PMO 均根据 LPASS 功能配置选择 WoW。前一轮关闭 Wi-Fi 和扫描的三个区间，RC0 交接和回收均收到应答，APSS 睡眠次数增加 5，AOSD 增加 8003。交接记录不代表 WCN 自主 XO 请求次数。

### AOSS 监视区与 DDR 诊断快照

f6e0f99bd930 的首次采样检查会拒绝非零头部。Vermeer v2 实机单次写入返回 EBUSY，读取返回 ENODATA。两次限定读进程的跟踪均匹配 AOP.HO.5.0-00411-KAILUA_E-1 在文件偏移 0x6100 写入的 DDR 魔数和三个数组边界地址。监视命令会经 0xc068、0xbe70 清空共享区。只读解析测试覆盖空头、逐字破坏快照头和读数变化。

同次启动恢复 Wi-Fi 后，未记录 WLAN 唤醒系统的 4 段共 38.65 秒，AOSD 仍约 50.04 Hz。另 25 段 WLAN 唤醒对应的最后一次 AOSD 退出相位集中在 102.4 毫秒信标周期内。末次退出无法代表区间内全部退出，不能据此归因约 11 Hz 的增量。

## `54bc69e778b9` · Vermeer QMP 应答与 WCN 待机对照

小米 5.15 的 7fad87dc178d 会将 QMP 等待被信号中断的负值返回调用方。ACK 5286e61c8c8e 只判零超时，负值也会报成功。Vermeer 的 SM8550 AOSS 单槽在提交后沿用原有一秒上限，持锁等到远端清空或超时，避免信号中断后连续 PDC 请求覆盖前一条。此行为覆盖该控制器的所有 QMP 请求。保留原有超时清槽路径。主机模拟覆盖信号、应答、超时及板型匹配。尚未在实机复现该竞态。

OS4.0.2.0.XNKCNXM、Vermeer v2、蓝牙本次启动未启用，运行设备树含 ad11768a81a9 的三项属性。修改 QMP 前，同次启动夜间 50 对边界的 AOSD 为 50.05 Hz、驻留 84.07%。关闭 Wi-Fi 和始终允许扫描后 3 对边界共 207.01 秒，AOSD 为 38.66 Hz、驻留 80.91%。恢复两项后 29 对共 179.43 秒，AOSD 为 49.76 Hz、驻留 83.10%。两轮 WMI 深睡增量在包含切换及采样开销的更长区间内分别为 92、374 次，AOSD 分别增加 8003、8929 次。关闭两项仍有 WoW 和 LPASS 交接。APSS 的 XO 睡眠命令均为 0。这些对照无法定位无线侧独立 XO 请求或证明 QMP 异常导致周期性切换。

## `134441995769` · `aodwsfix1` 修复 `vermeer-aod` 唤醒型光感风暴并核实 `timerfd` 与 `PF (58)`

- 刷前在国行 `OS4.0.2.0.XNKCNXM`、B 槽、`6.18.70-android17-6-4k-vermeer-vksec5`（启动计数 102、`Enforcing`、`s2idle`、插线 ADB、AOD `session=1`）只读采样：
  - `suspend_stats` 报告 `last_failed_dev=1c00000.pcie`、`last_failed_errno=-16`、`last_failed_step=freeze` 属三个独立环形缓冲错配（`include/linux/suspend.h`、`kernel/power/main.c`）。`1c00000.pcie` 实为 `suspend_noirq` 返回 `-11`（`-EAGAIN`，4 次，现场为 IRQ 276 先于 `drv_current()` 0.8 ms 触发 `pm_wakeup_pending()`）；`0000:01:00.0` 返回 `-16`（`-EBUSY`，2 次，现场 `KiwiFast 108 noirq=m3_idle err=-16 suspended=1 ready=1 state=6 pending=0 wake=0` 同期 `Pending Wakeup Sources: NETLINK`）。未削弱 PCIe/MHI 唤醒检查。
  - 实时统计 `success=89 / fail=185`（`failed_freeze=83`、`failed_suspend=14`、`failed_suspend_noirq=4`、`max backoff continuations=7`、`FailedSuspendDelay=725047 ms`）。`vermeer-aod` 同时以 `20 ms / latency=0` 订阅唤醒型与非唤醒型光感并在 `light_queue` 可用时丢弃唤醒队列光感样本，稳态室内光下 8.07 s 内 `SensorsHAL_WAKEUP` +267、`SensorService_wakelock` +267、`userspace-abort` +540（约 66.9/s）。
- 修复：`vendor/xiaomi/vermeer/hal/display/aod.c` 新增 `subscribe_aod_lights()`，优先订阅 `TCS3720ALSPRX Ambient Light Sensor Non-wakeup`（传入 `wakeup_light(manager)` 避免默认回退误选唤醒型），仅在其不可用或注册失败时回退到唤醒型光感；保留唤醒型距离传感器与 `vermeer-aod` 受限唤醒锁。同步更新 `vendor/xiaomi/vermeer/README.zh-CN.md` 和 `vendor/xiaomi/vermeer/scripts/test_n11_doze.py`（新增 `test_aod_light_preference`）。
- 同步排查其余两项（基于当时 `21ca1e7fa118` 基线；提交前快进合并 `origin/main` 至 `168ca8c92472` 时，上游已分别合入 `19cae0e8a3e3` 和 `0a5b13d6d87d`）：
  - `[timerfd]`（刷前 94 次中止）：`K70TimerPending` 确认均为 `system_server` `fd=293`（`CLOCK_REALTIME`、`TFD_TIMER_CANCEL_ON_SET`、`canceled=1`、`resume_work=1`、`offsets=1`、`real_delta_ns == boot_delta_ns`），实机 `s2idle` 时间线显示在 IRQ 24（`pm8xxx_rtc_alarm`）唤醒返回、`timekeeping_resume()` 调度 `timerfd_work` 后打印。本提交保留 ACK 语义未修改 `fs/timerfd.c`。
  - `kiwi_v2` `PF (58)`（`WOW_REASON_PAGE_FAULT`）：刷前 700 s 捕获 502 次，均发生在 `RTPM Suspend`（`gRuntimePM=2`、`gRuntimePMDelay=500`）约 1.024 s 周期；系统 `s2idle` 恢复中为 0 次（`vksec5` 0/26、`aodwsfix1` 0/10）。因缺乏固件源码验证，本提交未修改 `gWowWakeupEventMaskH32` 或 `gRuntimePM`。
- 验证（基于 `21ca1e7fa118` 构建与实测）：`git diff --check`、`make -f build.mk check-vermeer`（433 项通过，7 项跳过，184 项配置覆盖与 ACK 基线通过）。以同版 `OS4.0.2.0.XNKCNXM`、`USERDATA_FSCOMPRESS=1`、`clvk`、`turnip`、`LTO=thin` 构建 `out/aodwsfix1-debug-sukisu`（`6.18.70-android17-6-4k-vermeer-aodwsfix1` 调试版 + 启动日志 + KASAN + SukiSU，`Vendor EROFS` 60,751,872 B，`ram15` 余量 6,356,992 B），`verify-boot` 与 `verify-modules` 通过（7 个 WLAN 模块 / 1103 CRC、22 个 EROFS 模块 / 3044 CRC、184 个 SELinux 标签，沿用 `--skip-ksu-symbol-check`）。未改动公共内核，未运行 `check-board-off`。快进合并至 `168ca8c92472` 后，仅重跑 `test_n11_doze.py`（11 项通过）与 `git diff --cached --check`，未基于新基线重打镜像。
- 实机验证（国行 `OS4.0.2.0.XNKCNXM`、B 槽、启动计数 103、`Enforcing`，`21ca1e7fa118` 基线构建产物）：双读核对并备份 B 槽三分区至 `vermeer-backups/os402-before-aodwsfix1-b-20270101/` 后进入 Recovery，完成 `VERMEER_DRY_RUN=1` 演练、正式刷入和三分区回读 SHA-256 校验一致。启动后 `lsmod` 23 项（含 `kernelsu` 与 7 个 WLAN 模块）、`vendor.all.modules.ready=1`、Wi-Fi 已连接、无 KASAN/Oops；`dumpsys sensorservice` 确认 `vermeer-aod` 仅订阅 `Non-wakeup` 光感（20 ms）与唤醒型距离（200 ms）。20 s AOD 静置与 10 轮插线 `rtcwake -m mem -s 3`（7 成功 / 3 失败：1 次早醒、2 次 `alarmtimer.0.auto -16`）加后续自然挂起至运行 236.9 s 累计：`success=17 / fail=10`（`failed_freeze=5`、`failed_suspend=3`、`failed_suspend_late=1`、`failed_suspend_noirq=0`、`max backoff continuations=0`），`SensorService_wakelock` 与 `SensorsHAL_WAKEUP` 始终保持 `5`（+0），`userspace-abort` 由 415 增至 444（未出现 `userspace-abort` 冻结中止），`aod_resumes=21`、`errors=0`。`PF (58)` 在 `RTPM` 下累计 67 次（`s2idle` 增多后频率下降，待机时仍间歇触发）。未覆盖物理手掌遮挡实测、拔线长时待机、普通版构建及快进合并至 `168ca8c92472` 后的联合验证。

## `ad11768a81a9`、`75bfed47f600` · 恢复 WCN7850 的 RF 与 BB 电源控制配置

23d0bbcd1978 增加的 Vermeer CNSS 节点有 QMP 通道，缺少原厂 Kalama 基础设备树 chip_cfg@1（0x1107）的三张表。小米 5.15 配套 CNSS 在探测时读取并下发 PDC 配置，627b8b03db7c 所在驱动也有相应路径。AOP.HO.5.0-00411-KAILUA_E-1 文件偏移 0x765e–0x7672 按 ss 选择 RF 或 BB，0x76c8–0x76d4 更新对应 PDC 的使能位。恢复原厂 13 条命令、PMU 引脚和电源分组映射，保留共享上电时序。主机逐字节比对了三项 DTB 属性，未核实原厂运行时叠加后的最终取值。

CNSS 对初始化表先校验再发送，按设备保存配置状态，限制固定长度的 QMI 引脚名，保留唤醒电压发送的首个错误。AOP 没有提供整组命令的原子回滚，部分下发失败时跳过后续动态电压更新。WCN7850 Data20 的 SetXOPowerMode 记录描述芯片内部模式，未见可对应 AOSS 各次退出来源的计数。尚未验证此配置与蓝牙开关相关的 AOSD 变化是否有因果关系。

## `f6e0f99bd930`、`8afd3a6cb530` · Vermeer AOSS 就绪采样与 WLAN 统计请求

小米 5.15 Kalama 的 sys-pm-vx 使用 0x0c320000 的 1 KiB 监视区。AOP.HO.5.0-00411-KAILUA_E-1 在文件偏移 0xc084 公布地址，0xbf50 选择 rbsc，0xbd06 合并两个就绪寄存器，按 0x10b8c 表映射后对未置位的组计数。调试版按需发一次 log_once，校验模式、采样参数、时间戳、末字和双读一致性。跳过无映射及重复组。该布局仍需新镜像实测。rdsyst 路径未见向该缓冲区导出 ARC 读值。

WLAN power_stats 在寄存器数为零时曾保留 WMA 临时数组地址，现只释放 HDD 拥有的副本。SME 调度失败立即回滚回调，超时清理按请求 cookie 核对归属。固件应答没有请求标识，仍无法据此识别跨请求的迟到应答。

OS4.0.2.0.XNKCNXM、6.18.70 Vermeer v2 修改前镜像，同轮拔线蓝牙开、关、恢复的三个窗口分别约 75、92、81 秒。WMI 芯片深睡次数分别增加 212、141、111，累计睡眠增加 49.755、76.152、70.667 秒。对应的内核环形日志已覆盖。恢复段结束到后续读数之间 WMI 共增加 652 次，其中另一次拔线的 37 对 late/early 合计 139.893 秒，AOSD 增加 8114 次，APSS 增加 37 次。若计数连续，WMI 芯片深睡切换不足以逐次解释 AOSD 变化。该对照未测到 WCN 独立 XO 请求。

## `6366c32d7746` · Vermeer AOSS 准入与 APSS 缓存配对

AOP.HO.5.0-00411-KAILUA_E-1 在文件偏移 0x33a6e、0x33f4c 分别创建 cx_collapse 和 adb_vote 的 /sleep/aoss 客户端。0xb468 处理显式 QMP 睡眠请求。cx_collapse 在 COLLAPSED 回调投 0，RESTORING 回调投 1。0x5e4c 将 0x7f00c0 高 16 位的四个字段逐一与 cx.mol 在 cx.lvl 中的等级比较，任一达到门槛就不走深睡分支。Vermeer v2 实机 CMD-DB 的 cx.mol 为 0x40，对应索引 2。未读取 AOP 内部实时寄存器。

对照 d9fc3001a7a6，K70ARCInput 在 late 记录到 CX 输入 2，交接时 K70ARC 缓存为 0/0，二者采样时点不同。蓝牙关闭时的四条及恢复后拔线的十五条交接快照均为 CX 0/0、XO 0/3。补充报告中缺失的缓存数值，保留不完整标记。该结果无法识别 WCN 自主请求来源。

## `6366c32d7746` · 蓝牙恢复后复核 AOSD 首次更新

同一次启动的 Vermeer v2 恢复蓝牙后再拔线，15 个 late/early 窗口合计 199.12 秒，AOSD 增加 11363 次，累计 166.68 秒。首个 21.35 秒窗口从 53185 增至 54402，累计增加 17.92 秒。若硬件累计值连续且没有复位，前一段蓝牙关闭时的 94.47 秒内不可能一直维持约 85% 的 AOSD 驻留并延迟到本次发布。15 条 APSS xo.lvl 睡眠票均为 0。实际加载的 hmtnv20.bin 标签 27 的深睡位已置位。

AOP.HO.5.0-00411-KAILUA_E-1 在文件偏移 0x11638 查询 /sleep/aoss 聚合状态，0x11640 调用 0x5e4c 核对等级，另检查使能字。深睡返回后 0x93ec 复制硬件累计记录，时间字段左移四位，计数直接读取。无法仅凭共享记录识别 WCN 内部请求方。对照 e4ca32a74baa，离线报告进一步排除时间越界、计数与时长矛盾的更新，保留原始增量。该检查不能识别所有跨窗口更新。

## `0a5b13d6d87d` · Kiwi WoW 页故障订阅、恢复日志与蓝牙拔线对照

Vermeer v2 的同一次拔线中，BT_EN 拉低前 12 对挂起边界共 303.98 秒，AOSD 增加 16373 次，驻留 85.29%。10 次 PF 日志均早于第一次系统挂起。拉低后 5 对边界共 94.47 秒，AOSD 四项未更新，CXSD 与 DDR 分别增加 165、166 次，期间仍收到三条 BPF_ALLOW。两段共 15 条 APSS xo.lvl 的睡眠值均为零。重连 USB 后才恢复蓝牙。该对照能排除插拔是两段之间的切换条件，不能区分 WCN 内部请求与 AOP 统计发布条件，也不能把未更新记作零驻留。

小米 Vermeer 配套 WLAN 2edfe76d2940 识别 PF 原因 58，STA 掩码未订阅事件 48。6ddb7823c9c8 引入的驱动按默认全开掩码订阅该事件。Vermeer Kiwi 在主机不处理 PF 时省去额外订阅，保留固件主动上报和显式恢复策略。修正可选 PF 历史记录的长度、计数、重叠移动和恢复期间的槽位复用。WMA 在事件到达时缓存挂起类型，快速挂起调试版也可对系统 BPF_ALLOW 做限速分类。以上实机结果来自修改前的镜像。

## `42fa22e24427`、`0e4716131070`、`dcce3878012e` · RPMh 解冻顺序、BCM 成对缓存与 ICC 回滚

小米 5.15 `7fad87dc178d` 和 ACK `5286e61c8c8e` 在 PM_POST_SUSPEND 前解冻工作队列。此前时钟关闭补试可能在 RSC 清除冻结标志前执行，再次收到忙错误。现在 RSC 用同一把锁管理冻结状态和待补试列表，正常恢复和挂起中止时先清除标志再派发。时钟重新启用会撤销待补试项，已派发工作持时钟锁复核共享端状态。若另一轮挂起跨过补试窗口，按 PM 后置通知序号判断是否重新派发。同轮持续失败不循环。设备释放时先摘除待补试项，再在锁外同步取消工作。

对照 `8316b689357e` 和 `c228a22a90d6`，原先 BCM 活动请求成功后分两次更新 WAKE 和 SLEEP，分配失败会留下半套缓存。现在先准备两批，再持缓存锁一次替换，保留 MC0 标记。ICC 回滚遇到单个提供方失败时继续尝试其他提供方，向调用方返回原提交错误。AOP 的超时检查无法确认 APSS 请求已经执行，未添加硬件强制回收。

主机模拟覆盖工作队列先解冻、重新启用取消、跨轮补试、共享端变化、两批分配分别失败、空集清除和多提供方回滚。未编译内核或实机验证。

## `42fa22e24427`、`0e4716131070`、`dcce3878012e` · RPMh 冻结冲突与上层投票恢复

小米 5.15 `7fad87dc178d` 的 BCM 驱动将活动批次的 `-EBUSY` 视为 solver 模式下的预期拒绝。Vermeer 新增的同一错误也可能表示清理仍占用 TCS，AOP 固件没有提供该投票已生效的依据。对照 ACK `5286e61c8c8e` 和互连修改 `8316b689357e`，发现 ICC 提交错误被吞掉，旧的批量睡眠和唤醒缓存也已被提前清除。现在 Vermeer 在活动批次成功后才清除旧缓存，失败时保留待聚合节点并向 ICC 返回错误，由核心按旧带宽重新聚合。

时钟活动请求被拒时恢复之前改动的缓存和共享时钟聚合值。无法返回错误的关闭回调只补试一次，持锁确认没有后续启用并按当前共享需求撤票。BCM 时钟调频失败时恢复原值并返回错误。RSC 主动复查允许认领待机期间退避已经到期的清理项，继续保留未完成请求。

主机模拟覆盖挂起中止与解锁交错、退避到期、ICC 提交失败后重新聚合、时钟缓存回滚、重新启用和共享端需求变化。未编译内核或实机验证。

## `42fa22e24427` · RPMh 冻结期间的槽位等待

对照小米 5.15 `7fad87dc178d` 与 ACK `5286e61c8c8e`，时钟 prepare、调压器、BCM 互连及 RPMh 电源域的常规活动投票路径使用可睡眠的锁。原厂也会等待空闲槽位。静态检查未发现这些路径需要绕过原子上下文检查。

仅在睡前检查一次待清理状态会漏掉两种顺序。发送方睡下后，中断可能才把槽位交给冻结中的工作队列。发送方也可能先等清理，随后才开始冻结。新增系统 PM 通知，在冻结前让等待者复查已有清理，冻结期间移交清理时也通知等待者。受影响的发送方在 RSC 锁外复查，再持锁申请槽位。若冲突仍依赖后台清理则返回 `-EBUSY`，并发投票抢先取得槽位时沿用原等待期限。主机模拟覆盖上述顺序、同资源冲突、无关投票和整组待清理。未编译内核或实机验证。

## `42fa22e24427` · RPMh 慢速轮询与工作队列冻结

小米 5.15 `7fad87dc178d` 的发送路径会等待槽位，控制写入使用微秒延迟。对照 ACK `5286e61c8c8e` 的挂起顺序，冻结工作队列先于设备 prepare。原有回收工作一次可认领多个槽位，每次控制写入的 1 秒睡眠轮询会串行推迟其他槽位完成和冻结。现在中断、主动复查和后台清理都只短时读回，后台重试失败仍退避。发送方在进入等待前检查调用上下文，冻结期间主动复查待清理槽位。内建驱动在冻结开始后跳过或结束慢速轮询，保留已成功读回的结果。慢速轮询的睡眠间隔上限由 100 微秒调至 1 毫秒，减少异常期间的定时唤醒。

主机模拟覆盖轮询途中开始冻结、冻结时直接读回成功、超时退出和后台重试不进入睡眠轮询。未编译内核或实机验证。

## `42fa22e24427` · RPMh 控制写入等待和首次清理重试

小米 5.15 `7fad87dc178d` 和 ACK `5286e61c8c8e` 的同步写入最多循环 USEC_PER_SEC 次，每次延迟 1 微秒。AOP 固件的超时检查不能确定 APSS 控制寄存器的最坏响应时间。此前活动路径统一在十次微秒延迟后报错，首次清理重试还可能与调用者的 10 秒超时重合。发送准备和后台清理重试现在可在锁外继续读回，采用每次写入 1 秒的睡眠轮询预算，不重复写入。中断和 PM 复查保留短等待。

首次失败提前可延后定时器，挂起期间允许主动轮询接手尚未退避的清理。后台再次失败后退避 10 秒。屏蔽中断时先记录恢复义务，避免屏蔽延迟生效导致下次触发缺失中断。归还借用的 WAKE 槽位前检查屏蔽状态。主机模拟覆盖读回延迟、首次重试与退避、冻结期间清理及并发投票时的延迟屏蔽。未编译内核或实机校准。

## `42fa22e24427` · RPMh 活动槽位清理失败和复用保护

小米 5.15 `7fad87dc178d` 与 ACK `5286e61c8c8e` 的同步写入辅助函数在超时后仅记录错误。此前 Vermeer 撤销触发后仍会释放槽位，清中断读回也未验证目标位。AOP 超时记录无法证明可撤销无完成位的请求。

Vermeer 活动投票单独验证触发前的控制状态、旧中断清除及必要的中断重新使能，全部成功后才提交缓存并触发。清理时按顺序检查撤销触发、关闭 AMC、清命令和清中断，失败时保留资源冲突保护，只有已完成或从未触发的槽位可重试清理。控制写入采用十次微秒级延迟复查以限制中断中的忙等，阈值尚未实机校准。工作线程和 PM 回调沿用同一认领规则，只有实际释放槽位才唤醒等待者。

主机模拟注入了控制写失败、命令清除失败、完成位持续置位和中断重新使能失败，检查失败期间的槽位占用、回调次数、缓存发布与后台重试。未编译内核或实机验证。

## `42fa22e24427` · RPMh 冻结取消与恢复末尾的完成状态

核对小米 5.15 `7fad87dc178d` 和 ACK `5286e61c8c8e` 的工作队列实现，同步取消先摘除排队项，已运行的回调才需要等待。保留停表后在 RSC 锁外调用 cancel_work_sync 的顺序。中断处理清理未认领状态后增加寄存器读回，避免清除写入未完成就开放跨 CPU 复用。设备 complete 阶段在重建超时检查前再认领已完成槽位，覆盖 resume_early 之后到达的完成位和跳过早期恢复的挂起中止。

主机模拟将清除写入推迟到寄存器读回生效，覆盖恢复撤销触发期间插入中断、下一请求预留期间收到旧中断和未满超时的迟到完成。未编译内核或实机验证。

## `42fa22e24427` · RPMh 冻结期间的回收工作和迟到应答

对照小米 5.15 `7fad87dc178d` 的常开完成中断和 ACK `5286e61c8c8e` 的设备挂起顺序，工作队列冻结到设备 prepare 之间仍可能排入回收工作。此前即使槽位已由中断或挂起回调释放，解冻后仍可能执行空工作。现在先禁止重新挂表，在锁外同步停表并取消该控制器的回收工作，清除旧检查目标，保留请求和原期限。complete 在恢复或挂起中止时重建目标。

挂起后期与恢复早期共用轮询路径，在同一次加锁中检查并认领已触发槽位。超时轮询同样保留其他槽位的状态，仅中断处理路径清理未认领的组内中断位。主机模拟覆盖冻结后取消、迟到中断、同组无关状态保留、槽位复用和中止后重建。未编译内核或实机验证。

## `42fa22e24427` · RPMh 跨待机计时和后台回收

对照小米 5.15 `7fad87dc178d` 和 ACK `5286e61c8c8e`，CPU 下线时定时器核心迁移可延后定时器，s2idle 冻结节拍时按 jiffies 计算的期限可能漏算待机时间。改用 CLOCK_BOOTTIME 判断期限，保留可延后定时器，在设备准备阶段阻止重新挂表并在锁外同步停表。工作队列可冻结，挂起后期复查硬件完成位，恢复和挂起中止时重算剩余延时。AOP 固件中的超时记录不足以证明可以撤销未完成的 APSS 请求。

主机模拟覆盖停表与回调交错、冻结期间槽位复用、长待机和不足一个节拍的剩余时间。未编译内核或实机验证。

## `42fa22e24427` · RPMh 深睡回调与后台回收隔离

对照小米 5.15 `7fad87dc178d` 的 CPU PM 和 genpd 回调、ACK `5286e61c8c8e` 的 s2idle 入口，进入深睡时系统节拍可能已经冻结。上一版在 RSC 锁内从忙检查直接调度工作，已报告的旧槽位还会因其他活动槽位完成而重复调度。本轮改为每控制器一个 TIMER_DEFERRABLE 定时器，释放 RSC 锁后才提交工作。无活动请求时停止续期，持续无应答时只在自然运行机会复查，已报告的槽位仅在自身完成位置位后再次安排工作。驱动释放时先同步关闭定时器，再取消工作。

中断或超时路径认领完成位时同步移除后台目标，槽位重新触发时再次清理。后台只处理已登记的过期槽位，避免旧工作清除新请求、其他槽位及独立 DCVS 的状态。沿用 AOP.HO.5.0-00411-KAILUA_E-1 的证据边界，未根据超时强制撤票。主机模拟覆盖并发回收、同槽复用、跨槽完成、重复调度和无活动时停止续期。未编译内核或实机测量唤醒次数。

## `42fa22e24427` · RPMh 长期占用的活动槽位和异步请求寿命

小米 5.15 `7fad87dc178d` 的 `rpmh_rsc_debug()` 区分控制器忙、命令状态和完成中断，最后对仍占用的槽位执行 `BUG_ON(busy)`。本地 AOP.HO.5.0-00411-KAILUA_E-1 中，文件偏移 `0xa690` 的例程比较计时值并引用 `TIMEOUT!` 记录，未确认可供 APSS 调用的单槽取消接口。既有日志不足以证明手机发生了永久无应答。未采用强制复位、清忙或重发投票。

Vermeer 异步请求在提交期间使用栈上副本，活动槽位在触发前复制命令至控制器固定存储。同步和批量请求超时解绑时也保留命令副本，防止 CMD_ENABLE 读零后丢失资源冲突保护。每台控制器最多使用三个副本。活动投票阻止电源域关断且已达 10 秒时，空闲检查安排工作队列核对完成状态。持续无完成位时每轮占用至多报告一次，不定时轮询，保留深睡否决。主机模拟覆盖无应答、迟到完成、槽位复用及异步副本寿命。未编译内核或实机验证。

## `42fa22e24427` · RPMh 槽位触发、中断回收和并发唤醒投票

对照小米 5.15 `7fad87dc178d` 与 ACK `5286e61c8c8e` 的 RPMh 和 RSC，预留槽位和写入触发位之间存在时间差。上一轮的占用位不足以判定完成状态属于新请求。Vermeer 现在在触发前清除旧状态，单独标记已触发的槽位。中断和超时检查在同一把锁下认领完成位，解除触发时仍保留槽位，最终回收和超时解绑互斥，取消上一轮的整条 IRQ 同步等待。仅当完成位置位才回收，不以超时推断硬件已空闲。独立的 DCVS 轮询槽位不参与分配。

单条活动投票预留成功后才更新唤醒缓存，避免排队超时留下未发送的值。genpd 断电前的忙检查及睡眠和唤醒命令编程与活动槽位分配互斥。批量命令在提交前校验每组长度，部分提交失败时只等待已发送请求，超时解绑的锁内扫描范围受槽位数限制。主机模拟覆盖旧状态、重复回收、缺失中断但存在完成位、批量部分失败、缓存顺序和异步释放。未编译内核或实机验证 IRQ、锁依赖及待机功耗。

## `0c80784b7a33` · 区分 UFS 自身的 VCC 操作和共享供电轨通知

对照小米 5.15 `7fad87dc178d` 与 ACK `5286e61c8c8e` 的 regulator 核心，只有最后一个用户实际关闭和首个用户实际启用时才会发出相应通知。Vermeer DTB 中 ldob17 仅找到 UFS 的供电引用，不能据此排除运行时共享。两版 RPMh 均可异步撤票。现在分别记录 UFS 降功耗和恢复操作的执行线程，调用返回时校验本阶段的同步事件。共享、跳过或其他线程的事件不能补齐本轮序列。主机锁不跨越稳压器调用，通知回调不反查稳压器。

## `42fa22e24427` · RPMh 活动投票冲突和超时后的迟到中断

RSC 在锁内分配 TCS，解锁后才写命令寄存器。Vermeer 从分配时的请求检查资源冲突，避免漏掉尚未写入寄存器的命令。等待空闲槽位使用现有 10 秒超时。单条和批量同步请求超时后在锁内解除请求指针关联，再在锁外同步中断，保留硬件槽位和地址冲突检查直到迟到中断回收。异步提交失败释放未交给硬件的请求。该改动影响 Vermeer 的全部 RPMh 活动投票。主机模拟覆盖共享通知、跨线程恢复、预留冲突、批量超时和迟到中断。未编译内核，未实机验证供电通知及锁依赖。

## `0c80784b7a33` · 用 Vermeer 稳压器事件核对 UFS 供电切换

核对 Vermeer DTB 的 VCC、VCCQ、VDD-HBA 分别对应 ldob17、ldog1、ldog3。小米 5.15 `7fad87dc178d` 的 `rpmh-regulator.c` 与 ACK `5286e61c8c8e` 的 `qcom-rpmh-regulator.c` 均从请求或缓存读取使能状态。RPMh 命令完成和 PMIC 开机原因均不能证明某一路在待机期间持续稳压。当前板级 PON 和 RPMh 路径未提供这三路可与本轮挂起关联的欠压记录。原厂 UFS 的 VCCQ 降压条件要求 Hibern8，未将该策略用于等级 5 断链。

在 UFS 主机初始化后监听三路稳压器通知。只有 VCC 按顺序预关断、关断并重新启用，才允许匹配本轮上电响应。异常通知、乱序和新关断开始均在主机锁内撤销资格。监听注册失败时保留通知。主机模拟覆盖缺失、乱序、强制关断、欠压告警和完成后至 sense 处理前的故障。当前 RPMh 驱动没有逐轨欠压告警来源，模拟不能证明手机发生过瞬断。未编译内核或上机验证。

## `0c80784b7a33` · 从 UFS 系统挂起开始跟踪 UIC 和电源切换异常

对照小米 5.15 `7fad87dc178d` 和 ACK `5286e61c8c8e`，PHY 通道错误及部分 DL 错误能进入事件历史却不触发错误恢复，临时错误位在中断处理结束时清零。链路启动重试成功也可能不留下失败事件。设备电源状态由命令结果和初始化路径更新，无法直接测量供电轨。历史环形缓冲区使用 local_clock()，不与基于 boottime 的通知期限直接比较。

在 Scsi_Host 预留槽内为每台主机记录本轮系统挂起是否正常。只有从活动状态进入等级 5 的新系统挂起可以开启过滤资格。主机锁串行保护异常撤销和恢复发布。PHY 通道、DL、链路启动、设备和控制器供电切换及 PM 回调失败均可撤销资格，计划内复位不会重建已撤销的资格。保持 DME_SET 期间单独的 LINERESET 和纯 DME QoS 通知的原有处理。主机模拟覆盖标记失效和供电失败注入，源码检查覆盖错误分支。未编译内核或实测供电轨。

## `0c80784b7a33` · UFS 错误恢复排队和逻辑单元复位时撤销通知过滤

对照小米 5.15 `7fad87dc178d` 与 ACK `5286e61c8c8e`，UFS 自行调度错误恢复、直接恢复链路和下发逻辑单元复位均有独立路径。SCSI 主机恢复状态不能覆盖全部窗口。现在还要求恢复入口的主机、设备电源和链路状态符合正常等级 5 挂起。UFS 在错误恢复排队、直接链路恢复及发出逻辑单元复位前撤销本轮标记，避免等到复位成功报告才处理。匹配时仅尝试获取主机锁，锁忙则保留通知。

派发时仅在存在标记时用粗粒度时钟清理过期状态，完成时避免对已关闭批次重复执行原子比较交换。最终匹配仍按精确时间判断。主机测试覆盖异常入口、锁竞争、匹配前撤销和恢复调用顺序。未编译内核，未实测吞吐、时延或挂起失败率。

## `0c80784b7a33` · UFS 恢复后按命令匹配并发完成的复位通知

小米 5.15 `7fad87dc178d` 和 ACK `5286e61c8c8e` 的 `scsi_complete()` 都在分析 sense 前递增每个逻辑单元共享的 `iodone_cnt`。同批正常响应先完成，或在复位响应完成后抢先进入 sense 处理前的计数阶段，都会让上一版的序号判断失效。旧请求迟到的 sense 还可能清掉下一轮标记。

改用 SCSI 派发、完成和超时跟踪点，在命令的 KABI 预留槽保存恢复时间戳。首次完成后停止接纳新请求，已派发的命令允许乱序完成。仅匹配的命令能原子消费本轮通知标记。主机模拟覆盖两种乱序、跨轮迟到、超时、命令复用和冲突错误。此前实机跟踪确认了限定码，未证明实际发生了乱序。相同时间窗内若真实复位也仅返回相同的 06/29/01 且无其他故障信号，仍无法仅靠 sense 区分。未编译内核或实机验证本轮修改。

## `0c80784b7a33` · 实测 UFS 的 29/01 并收紧正常复位的通知过滤

国行 OS4.0.2.0.XNKCNXM、6.18.70 Vermeer v2 调试内核，插线熄屏的独立 SCSI 跟踪捕获 24 次 Unit Attention，全部为 06/29/01。LUN 0 的 6 次缓存同步和 2 次写入、LUN 5 的 8 次缓存同步、设备管理逻辑单元 49488 的 8 次 START STOP 均返回该值。7 组有前序 UFS 恢复的普通磁盘样本距恢复完成约 134～2132 毫秒。其中一次同步开始后约 3.8 毫秒出现写入 UA，随后约 1.2 毫秒激活 NETLINK，再过约 0.3 毫秒激活 eventpoll。以上为修改前的实机证据。

对照小米 5.15 `7fad87dc178d` 和 ACK `5286e61c8c8e`，SCSI 先上报 sense 再处理预期 UA 重试。旧过滤逻辑在报告总线复位并释放主机锁后另行写入标记，可能覆盖其间的新复位。现在在同一主机锁内同时记录期限和预期的下一次完成序号，硬件复位前清理，链路恢复不再沿用旧标记。仅在干净的系统断链恢复首次成功时允许例外。若完成序号、命令来源、状态或限定码不符，仍上报。主机模拟覆盖并发完成、序号回绕、直通、延迟错误、恢复重试及故障分支。未编译或上机验证修改后的过滤效果。

## `0c80784b7a33` · 避免 UFS 正常恢复的复位通知中断下一次挂起

国行 OS4.0.2.0.XNKCNXM、6.18.70 Vermeer v2 调试内核，插线熄屏采集 80 条设备事件，其中 54 条来自 UFS。对齐启动时钟后，12 次以 eventpoll 为最后活动源的早退（含 2 次冻结中止）均在尝试开始后 8～29 毫秒内观察到普通磁盘 change，8 次对应 LUN 5，4 次对应 LUN 0。独立抽样读到 SCSI 的 POWER_ON_RESET_OCCURRED。带 EPOLLWAKEUP 的 NETLINK 监听器对应高通 Health 服务的 KOBJECT_UEVENT 套接字。监听程序在用户空间取时，不能当作内核发包时间，且未验证拔线对照。

小米 5.15 `7fad87dc178d` 与 ACK `5286e61c8c8e` 均在 epoll 交付时转移唤醒锁，SCSI 遇到复位 Unit Attention 时会发通知。`801ece2b6ac4` 将事件放入可冻结队列，无法阻止恢复后首笔同步 I/O 才触发的通知。`2384a1abcf5d` 记录了断链复位后的 29/01 和 RPMB 处理。本轮按该限定码处理普通磁盘，uevent 本身不包含限定码。每个逻辑单元使用一个 Android KABI 预留槽记录有限期限。实测 LUN 5 的首次通知可晚约 2.5 秒，选取 5 秒上限。主机模拟覆盖单次消费、过期、其他限定码、后续复位和错误恢复。未编译内核，未确认新内核命中率和待机效果。

## `19cae0e8a3e3` · 区分睡眠补时与 timerfd 校时取消，记录早期挂起竞争

国行 OS4.0.2.0.XNKCNXM、6.18.70 Vermeer v2 调试内核本次启动累计成功 95 次、失败 114 次。内核环形日志仅覆盖其中 108 个完整尝试。48 条 system_server 校时监听器的恢复取消均比对应 RSC ON 晚 713 至 1175 微秒，两种偏移增量之差全为零。37 条同轮出现 timerfd 中止记录。40 个设备准备前的短窗口中有 38 个最后活动源为 eventpoll，另有 12 个冻结中止窗口。既有日志不能把前一轮的取消直接归为下一轮失败的起因。

对照小米 5.15 `7fad87dc178d`、ACK `5286e61c8c8e` 和此前诊断 `a25e2c745b85`，两版 timerfd 均以实时时钟相对单调时钟的偏移检查校时，正常睡眠补时也会改变该值。Vermeer 仅在恢复时对未设到期时间的普通实时时钟监听器排除纯睡眠补时，保留待消费取消和闹钟。5.15 同步文件系统使用同步调用，当前 ACK 在等待同步工作期间可因新唤醒事件提前返回。新增调试版早期激活记录，不跳过同步或屏蔽唤醒源。主机模拟覆盖连续睡眠、校时、闹钟和早期事件归属，未编译或实机回归。

## `985968b81da9` · GLINK 应答丢失后主动恢复 UCSI

小米 5.15 `7fad87dc178d09489b74a714e4a525d56f546855` 的 ucsi_glink.c 分开等待读写应答，超时为 5 秒，报文没有事务编号。上一轮隔离逻辑在服务在线且应答永久丢失时无法恢复。Vermeer 现在等待 250 毫秒后拆除旧端口。读超时用关闭通知命令探测，写超时用读取探测并丢弃数据。恢复后由 UCSI 核心复位 PPM 并重新枚举，不重放角色或供电命令。反向探测可以区分探测期间的旧应答，无法排除重新启用同方向请求后才到达的乱序旧包。

驱动移除时先中断等待并阻止重新上线。修复端口注册失败时的错误指针清理、工作队列和固件节点引用泄漏，补齐 USB 角色开关引用释放。主机模拟覆盖读写应答丢失、旧应答在探测期间到达且探测超时、重试上限和探测期间服务重连。未编译内核或实机验证重启原因。

## `985968b81da9`、`d316e1d3fbef` · 隔离 GLINK 超时应答，处理 UCSI 快速重连和 DWC3 恢复失败

小米 5.15 `7fad87dc178d09489b74a714e4a525d56f546855` 的 ucsi_glink.c 在服务下线时拆除 UCSI 实例，上线后重新建立。ACK 5286e61c8c8e 的注册工作只看最新在线状态。Vermeer 改为记住下线事件，合并的 DOWN/UP 仍先清理旧连接器。掉线同时中断 GLINK 请求和已写入后等待完成的 UCSI 命令。服务在线时注册调用失败最多延迟重试三次。已提交到传输层的请求超时后暂停后续传输，等原方向应答被丢弃后重新注册，或等服务下线再上线。无应答且服务没有重启时会一直暂停，未假设定时等待能消除旧包。

DWC3 设备端系统恢复及其运行时补救路径在暂时性错误后延迟 2 至 3 毫秒重试一次。下一轮系统准备阶段对仍处于挂起且重试失败的控制器清理运行时错误，避免 direct-complete 略过恢复。主机模拟覆盖超时隔离、异常应答、快速掉线上线、注册重试上限和恢复阶段的瞬时错误。未用新内核复测待机插线。

## `985968b81da9`、`d316e1d3fbef` · USB 运行时恢复与系统恢复交接、UCSI 错误应答

对照小米 5.15 `7fad87dc178d09489b74a714e4a525d56f546855` 的 dwc3-msm-core.c、ucsi_glink.c 和 ACK 5286e61c8c8e。Vermeer 在设备端非 direct-complete 的系统挂起回调中先等待运行时恢复完成，避免跳过设备端中断保护，并让已有延迟中断的 PM 引用和中断屏蔽由运行时恢复配对释放。系统恢复时先阻止新的运行时回调，发布恢复结果和重试标志后再开放运行时 PM。已保留的 USB 会话仍走原有唤醒路径。

PMIC GLINK 在 Vermeer 上按读写方向跟踪当前传输。短应答、固件报错和传输中服务掉线分别返回 EMSGSIZE、EIO 和 ECONNRESET。只在状态锁内更新结果和完成应答，发送与等待均在锁外。协议缺少事务编号，单靠读写方向无法区分新请求期间迟到的同方向旧应答，超时隔离处理见上。主机模拟不能复现硬件中断时序，尚无实机证据确认上次重启的触发点。

## `985968b81da9`、`d316e1d3fbef` · Vermeer PMIC USB 通知与 Type-C 角色切换

小米 5.15 `7fad87dc178d09489b74a714e4a525d56f546855` 的 `qti_battery_charger.c` 在非反向充电时对 USB 等电源变化报告 50 毫秒唤醒事件。Vermeer 原先在准备休眠时直接取消已排队的电源通知，且回调判断休眠标志与恢复取走待处理标志之间存在竞争。现在只对长度匹配的 USB 状态通知沿用该唤醒窗口，用接收锁串行化休眠状态变更与排队，在锁外取消工作并保留待重放的刷新请求。

ACK 5286e61c8c8e 的连接器工作可在设备恢复前触发角色回调。Vermeer SM8550 PMIC GLINK 对新的有效连接器事件同样报告 50 毫秒唤醒并使用可冻结工作队列，保留 GLINK 命令完成和 ACK 处理。服务注销时先阻止新连接器派发，清理被取消事件的标志。主机模拟覆盖挂起前排队、挂起中通知、确认应答、重复和越界端口。上一轮重启没有有效崩溃栈，这些时序缺陷与重启之间的因果关系仍待实机验证。

## `d316e1d3fbef` · Vermeer USB 设备端系统恢复顺序和角色通知

对照小米 5.15 源码 `7fad87dc178d09489b74a714e4a525d56f546855` 的 `drivers/usb/dwc3/dwc3-msm-core.c` 及原厂板级时钟编号。原厂掉电恢复时在带宽恢复后、开时钟前保持控制器复位 1000 至 1200 微秒。6.18 的高通驱动接管时钟和复位，核心的通用复位句柄为空。按 Vermeer 的时钟编号匹配，原厂 iface_clk 对应 cfg_noc，bus_aggr_clk 对应 iface。保留 XO 依赖，按 sleep、cfg_noc、core、mock_utmi、iface 顺序启用其余时钟。仅在 Vermeer 的设备端系统休眠已停止控制器时补做复位，未直接测得每轮 GDSC 是否完全掉电。

角色通知先于可冻结的 DRD 工作执行。系统休眠阶段暂存最后一个角色，恢复完成再更新 QSCRATCH。避免 PHY 已运行时重复切断选好的 UTMI 时钟。互连、复位或时钟失败时中止寄存器访问，角色工作在恢复失败后退出。主机模拟覆盖调用顺序和失败分支，未用新内核验证插线复位是否消失。

## `d316e1d3fbef` · 防止 Vermeer DWC3 系统休眠断电窗口访问寄存器

OS4.0.2.0.XNKCNXM、Vermeer v2 一轮关闭 Wi-Fi 与后台扫描的拔线试验跨越了重启，启动原因为 reboot，未取得上次 panic 或有效 PM 阶段，不能用新启动的零计数判断 AOSD 变化。此次重启是否由 USB 中断触发仍待验证。

对照 ACK 5286e61c8c8e、62b4133263b3 和 2332dacc7125，设备端停止后仅同步已有中断，系统休眠时运行时 PM 仍可能为 active，晚到中断可能读取已断电的 GEVNTCOUNT。在 Vermeer SM8550 专用 dwc_usb3 中断上，从设备端成功停止到核心重建期间屏蔽中断。初始化失败时保留屏蔽，恢复重试成功后解除，解绑时清除标志。保留连接、主机和正常运行时挂起沿用原路径。

## `e4ca32a74baa` · 区分 AOSS 统计未变化与硬件进入频率

OS4.0.2.0.XNKCNXM、Vermeer v2 同次开机的两段拔线日志中，第一段 1374.07 秒成对边界内 AOSD 增长 80036 次。随后接过 USB 并关闭蓝牙，第二段 218.37 秒成对边界内 CXSD 和 DDR 各增加 406 次，AOSD 四项记录均未变化。蓝牙使能脚拉低成功，两段已捕获的 APSS XO 睡眠命令均为 0。最后一条 AOSD 退出时间早于蓝牙关断，无法由两段日志认定蓝牙导致计数停滞。

AOP.HO.5.0-00411-KAILUA_E-1 文件偏移 0x11668 进入深睡分支，返回等待中断后在 0x11514 调用 0x93ec 复制硬件记录。0x11662 进入的浅睡分支没有这次复制。离线报告对四项不变的记录标出最后退出距采样的时间，避免将缺少更新解释成硬件频率为零。未改动内核电源策略。

## `895664526bb3` · 分开统计 AOSS 低功耗切换与 CPU 集群唤醒

OS4.0.2.0.XNKCNXM、Vermeer v2 一轮约 802 秒拔线待机内，33 个有完整硬件边界的窗口合计 AOSD 41039 次、CXSD 22888 次、DDR 23025 次，CPU 集群 D4 只增加 34 次。AOSD 各窗口进入频率中位数为 55.39 Hz。最长一轮 APSS 驻留 64.357 秒，D4 增加 1、AOSD 增加 3558，ADSP island 的较宽 PM 窗口增加 1917。频率接近不能确定唤醒因果。首个 IRQ 中 RTC 12 轮、ADSP 1 轮、未记录 20 轮。后者中 19 轮出现 timerfd 中止，取消通知晚于 genpd ON。

原有 K70PM 包含设备准备和恢复，且 K70DSP 合并非音频客户端。对照小米 5.15 7fad87dc178d 的 sysmon_subsystem_stats.c，在已有平台回调中增加调试版 SMEM 606、613 双读和 624 活跃槽位记录。主机回放按同一挂起窗口核对 CPU 与固件计数，新增设备记录待验证。未改变投票、传感器或 timerfd 行为。

## `d447776a773b`、`34e80e769a4f` · APSS MC0 对照与 Vermeer AOSS 调试请求

OS4.0.2.0.XNKCNXM、Vermeer v2 接线 6 轮，MC0 睡眠命令均为 0x600e429a。5 轮最大平均带宽请求来自 DWC3，标签 7、平均 240000、峰值 700000，按 CMD-DB 参数计算为 57/666。另 1 轮最大平均值来自标签 3 的 DCVS，不能以此归因睡眠票。此前另一轮拔线日志中 30 次 MC0 均只剩提交位，XO 睡眠值为 0，三项 SoC 计数仍为零。两批 DRV 2 恢复峰值均与 APSS 唤醒峰值 2083 相同，整条命令分别匹配 0 和 3 次。原厂 apps_rsc 的 drv@2、hlos BCM 路径和动态数据支持 APSS 归属，尚无睡眠中 BCM 实时值。5.15 7fad87dc178d 的 RSC 通过 GENPD_NOTIFY_PRE_OFF 刷新睡眠与唤醒命令，固件负责触发。

AOP.HO.5.0-00411-KAILUA_E-1 文件偏移 0xb468 的处理函数分别读取 res=sleep 和 val，disable 投 1，enable 投 0。ACK 5286e61c8c8e 的 prevent_aoss_sleep 报文缺失 val 且布尔方向相反。仅修正本板显式调试写入，未自动发送请求。无证据表明挂起时存在此调试否决。修正主机分析在被动 late 采样时固定要求两个匹配值的问题。

## `0edfa0c5acce`、`fb996c6785e2` · CDSP 资源管理通道与 FastRPC 引用清理

OS4.0.2.0.XNKCNXM、Vermeer v2 第 141 轮恢复时 CDSP 仍为 16 次、4594 毫秒，槽 10 为 0x20000359，三项 SoC 计数均为零。实机已公布 cdsprmglink-apps-dsp 通道，未绑定驱动。参照小米 5.15 7fad87dc178d 的 cdsprm.c 和原厂设备树，补齐本板 CPU 延迟请求、主动撤销和按计数器截止时间自动撤销。原厂只接受剩余时间小于 20 毫秒的请求，延迟目标为 70 微秒。本板未启用原厂可选的 NPU 角点限制和 VTCM 分区配置。

原厂 adsprpc.c 单独保存中断上下文。6.18 兼容路径中，中断或超时请求持有客户端引用，原先却等客户端释放才回收请求。改为最后关闭文件时放下调用方引用，DSP 引用由回包、发送失败和通道移除互斥回收。调试版按挂起边界记录等待状态。主机模拟覆盖引用归属和 QoS 时限，尚未在设备上验证通道重连、固件撤票或深睡恢复。

## `0edfa0c5acce` · Vermeer CDSP 进程释放

OS4.0.2.0.XNKCNXM、Vermeer v2 挂起成功数达到 122 时，CDSP 仍为 16 次、4594 毫秒，AOSD、CXSD 和 DDR LPM 均为零。小米 5.15 源码 7fad87dc178d 的 adsprpc.c 及本机原厂 frpc-adsprpc.ko 在释放进程时使用 KERNEL_MSG_WITH_NONZERO_PID。6.18 兼容路径此前将消息头清零，载荷仍带客户端 ID。现在仅对本板 CDSP 兼容路径的 INIT_RELEASE 保留与载荷一致的会话 ID，沿用内核参数访问方式。主机模拟检查请求头和载荷，尚未验证固件处理结果或深睡恢复。原厂 cdsprm 的 QoS 请求处理不能证明缺少该驱动会阻止 CDSP 睡眠。

## `17547e4edbd8` · CDSP 与 BCM DRV 10 对照

OS4.0.2.0.XNKCNXM、Vermeer v2 同次启动第 1–102 轮恢复快照中，槽 10 均为 0x20000359，CDSP 的睡眠统计一直为 16 次、4594 毫秒。第 81–82 轮单停 vppservice，第 88–92 轮单停 cdsprpcd，第 101–102 轮两者同时停止，均未解除，已恢复两项服务。较早一轮 CDSP 驻留增长且槽 10 为零时 SoC 统计仍无增量。

AOP.HO.5.0-00411-KAILUA_E-1 中 image/load_state 在文件偏移 0x95e2–0x95f0 将 cdsp 映射到 10。CDSP 固件 b04 的 RPMh 配置引用 b05 的 0x17ac8，配置中可见 0x0a。结合两轮差异，CDSP 是槽 10 的首要候选。固件对各类资源有独立映射，尚无完整的 BCM 主设备表。AOP 的 AUXtoAOP 事件 5 和 6 分别进入 DDR 记录的开始和结束路径（0x71de、0x71ee），CX 状态机进入 COLLAPSED 时记录 CXSD 开始（0x9a04），退出路径更新计数（0x9a9e）。AOSD 的 0x93ec 例程从 AOP 地址 0x261400 对应的计数区复制结果。这些是记账位置，不能单独确定哪个资源阻止了准入。

对照 MiCode 5.15 `7fad87dc178d` 的 sysmon_subsystem_stats.c 和同名头文件。调试版在原有挂起边界被动读取 CDSP SMEM 607、634、624，检查 Q6 事件长度，分开记录睡眠时间戳、带宽、延迟和各保护域活跃客户端数。新诊断尚待实机验证。

## `c5652d8f2fe9` · 核对 AOP 的 DDR 投票快照

OS4.0.2.0.XNKCNXM 当前槽 AOP.HO.5.0-00411-KAILUA_E-1（完整分区 SHA-256 前缀 `892d6196b11f`）的 drvs_ddr_votes 处理路径在文件偏移 0x6c80–0x6cdc 逐项读取 AOP 地址 0xa00000 + (槽号 << 16)，清 bit 28 后写入 DDR 表基址 + 0x138 + 4 × 槽号。槽 10 对应 BCM DRV 10 的 MC0，未见客户端名称。MiCode 5.15 `7fad87dc178d` 的 soc_sleep_stats.c 按行数推算尾部。本版只对吻合固定响应位置的 19 行布局查询投票，其他合法行数仍可同步频率。

修改前同次启动的 53 个恢复样本中槽 10 均为 0x20000359，AB=0、IB=857。查询发生在恢复后，不能推断睡眠中的值。此前另一轮槽 10 为零时也未见 AOSS 和 DDR LPM 增长。未确定外设归属或 AOP 准入条件。

## `24fa6b1eb364` · s2idle 条件撤销 MC0 合成下限

OS4.0.2.0.XNKCNXM、6.18.70 Vermeer v2 修改前日志中，51 次快速交接均标记 MC0 合成票，睡眠命令为 0x60000001，SN0、SH0、CN0 带宽均为零。17 次成功同步的 LPM 累计仍为零。MiCode 5.15 `7fad87dc178d` 的 bcm-voter.c 初始化结束后仅对 AMC、WAKE 保活。`e7452e63373e` 保留 MC0 下限且关闭自动撤票，现开启条件撤票，普通 M3 与快速路径均在提交前复查交接和唯一合成票。早期单撤 MC0 时其余三路仍有下限。四路同时空闲的驻留效果及热复位风险待实机验证。

## `c5652d8f2fe9` · DDR 统计同步后回读

`e42ec6cd746d` 将调试版手动读取与恢复同步串行化，但手动读取仍在 QMP 应答后立即复制表。Vermeer 的 ddr_stats 现按恢复路径等待至少 500 微秒，复核魔数和行数，空表或布局变化返回 EAGAIN。显式请求 QCOM_STATS 依赖的 DEBUG_FS。此前恢复同步后也曾持续为零，尚未证实固件发布延迟能解释 DDR LPM、AOSD 和 CXSD 长期无增长。

## `b4f28df77059` · Vermeer GPU 计算、SID 2 安全域与受保护渲染探测

### A740 安全抢占记录、单次填充和合成缓冲区分配

- 对照 [Gen7 抢占实现](https://github.com/xiaomi-8550-kernel/vendor_qcom_opensource_graphics-kernel/blob/master/adreno_gen7_preempt.c) 和本树 A740 记录大小，在调试参数 `gpu_secure.submit=1` 下，为四条环形队列分配独立的 CP_PIXEL 特权保存区。每条 4,192 KiB，超过本机单次连续分配上限。分块映射、逐页验证、接入安全保存及恢复寄存器，地址写入失败不触发切换。一次性 debugfs 请求只能指定 32 位填充值，内核在启动抢占前向新缓冲区提交固定写入序列。成功时返回 dma-buf。未实现用户 IB、任务中途的安全上下文切换或通用 Vulkan 受保护队列。
- 可选 Turnip 镜像为四种精确的受保护 GPU 颜色附件 usage 选择 CP_PIXEL，保留人脸会话和相机预览分流。QEMU 执行选择器的首次打开和缓存路径，覆盖低 16 位组合及附加高位的反例。新探针检查一次性填充接口以及带和不带 HW_COMPOSER 的受保护缓冲。
- ADB 核对国行 OS4.0.2.0.XNKCNXM、B 槽、启动计数 101、`6.18.70-android17-6-4k-vermeer-shmfix1`、SELinux Enforcing。GPU 节点仍只有 SID 0 和 1，填充接口不可用。默认安全堆分配成功。两种受保护 AHB 均可分配，系统驱动没有兼容类型，临时加载的候选 HAL 均拒绝导入。SurfaceFlinger 及 RenderEngine 未初始化受保护路径。两项 CDSP 服务运行。候选 HAL 的 4,096 个普通像素、131,072 项 FP64 和配套 clvk 的 16 个整数、65,536 个 FP32 结果均通过。光线追踪管线、网格着色器、渲染通道变换和视频解码队列均未公布。
- `check-vermeer` 的 439 项 Python 用例及配套脚本通过，普通模式相关对象、关板 80 个对象编译通过。调试版 SukiSU `vksec5` 使用含工作树既有人脸及安全堆修改的源码构建，通过 `verify-boot`、`verify-modules` 和同 ROM 备份上的 AnyKernel3 回放。未启动该内核或替换实机分配器，未验证新映射、固件、提交、抢占和合成，未刷写。

### A740 固定安全命令自检与 Turnip 双精度计算

- 对照 [Gen7 环形队列](https://github.com/xiaomi-8550-kernel/vendor_qcom_opensource_graphics-kernel/blob/master/adreno_gen7_ringbuffer.c)，在 Vermeer 调试内核增加一次性 `gpu_secure.test=1`，默认关闭。仅在 SID 2 页表及映射检查成功后使用单页可信范围。ZAP 初始化成功后同步 BR/BV，切换安全模式，向私有 CP_PIXEL 页写固定值，再退出。初始化错误阻止启动抢占，提交超时、故障或残留映射时隔离缓冲。自检不接受用户命令，不回读像素。尚未实测新内核，不能据此确认固件切换或受保护渲染。
- [Mesa 26.3.1 补丁](vendor/xiaomi/vermeer/hal/turnip/0002-a740-soft-fp64.patch)在 IR3 编译前展开双精度复合运算，使用 Mesa 软件库在 GPU 上计算。原型的 2,048 个回读有 41 个舍入错误，修正尾数进位和中点处理。扩展用例暴露 4,090 个双精度转单精度再转回的错误，保留中间舍入。第二组着色器在 IR3 编译进程崩溃，提前展开 `frexp` 后通过。未修改受保护内存、队列和扩展声明。
- 国行 OS4.0.2.0.XNKCNXM、B 槽、启动计数 101、`6.18.70-android17-6-4k-vermeer-shmfix1`、SELinux Enforcing。ADB 隔离加载重建的 arm64 HAL，Adreno 740 三轮各 131,072 项双精度结果通过，消去结果为 2⁻⁴⁸，最大误差 2 ULP。普通离屏绘制核对 4,096 个像素。候选 clvk 配合同一 HAL 执行 16 个整数和 65,536 个 FP32 计算均通过。未验证完整 Vulkan CTS、应用命名空间或 SNPE。
- 同次启动的系统库仍无 OpenCL 平台，系统驱动未公布双精度。两项 CDSP 服务运行。候选 HAL 拒绝受保护 AHB，缺少受保护图形队列和内存类型，SurfaceFlinger 未初始化受保护设备。光线追踪管线、网格着色器、渲染通道变换和视频解码队列均未公布。视频节点绑定 `msm_vidc_v4l2`，Turnip 尚无 Vulkan 视频提交后端。临时测试文件已清理，未刷写、重启或切槽。
- `check-vermeer` 的 436 项 Python 用例和配套脚本通过，另完成普通模式相关对象、关板 79 个对象、Linux MSM 和 Android arm64 HAL 编译。基于当时工作树构建 `vksec4` 调试版 SukiSU 镜像，含工作树已有的人脸及安全堆相关修改。离线通过 `verify-boot`、`verify-modules` 和同 ROM 备份上的 AnyKernel3 回放，核对内核、板级 DTB、平台 ramdisk 和 SukiSU 文件。未启动该镜像。

### Vermeer GPU SID 2 独立页表与 Android arm64 Turnip 集成

- 对照 OS4.0.2.0.XNKCNXM 的原厂设备树和 [SM8550 KGSL 安全上下文](https://github.com/xiaomi-8550-kernel/vendor_qcom_opensource_graphics-kernel/blob/master/kgsl_iommu.c)，给 Adreno SMMU 增加单独的 SID 2 设备。页表授权为 HLOS 读写、CP_PIXEL 只读。采用 32 位安全窗口的严格 DMA 域，拒绝 CB0、混合流、错误 VMID 和 TTBR1。安全堆只接受 CP_PIXEL 独占读写的 SID 2 绑定。调试自检仅做单页映射和解除映射。
- 使用 NDK r28c、libdrm 2.4.134 和 Mesa 26.3.1 从源码构建 arm64 HAL。新增进程内 HAL 探针和独立 clvk 转发测试，拆分 DDK 通过 `VERMEER_TURNIP_DIR` 选择驱动。镜像回读核对 SHA-256、依赖、标签和许可文件。转发库只用于测试。
- `vksec3` 调试、启动日志、KASAN、SukiSU 和 clvk 同轮构建，`verify-boot`、`verify-modules`、79 个关闭板级配置的对象及普通版相关对象通过。QEMU 回放同 ROM 的 AnyKernel3 打包，核对内核、vendor_boot 平台载荷及设备树、init_boot 关键文件。镜像使用当时完整工作树，包含未提交的 SHM Bridge 等改动。未安装。
- 同 ROM B 槽 `shmfix1`、启动计数 99、Enforcing，ADB 临时加载与镜像一致的候选 HAL。普通渲染回读 4096 像素通过，普通 AHB 兼容掩码 0x7，受保护查询被拒绝。临时 clvk 经候选驱动回读 16 项 u32、65536 项 fp32 通过，已安装 OpenCL 仍无平台。CDSP 两项服务运行中。未执行 DSP 工作负载。
- 在用内核仍只有 SID 0、1 和独立 GMU SID 5，未实测新 SID 2 页表。现有 [Gen7 安全切换参考](https://github.com/xiaomi-8550-kernel/vendor_qcom_opensource_graphics-kernel/blob/master/adreno_gen7_ringbuffer.c) 需要同步 BR/BV，另需可信范围、独立安全抢占保存区和故障清理。当前 MSM 未接入安全任务，SurfaceFlinger 未初始化受保护设备。光线追踪管线、网格着色器、渲染通道变换、视频解码队列和 FP64 仍缺失。保持能力位关闭。

### 隔离 Vermeer 安全堆映射并验证 Turnip 受保护渲染前提

- 核对 `8f4eaa425251`、`27ce33e7add5`、`f7407ea832b9` 与 `516f3e02f36a`。系统安全堆的默认像素所有者、相机预览所有者与 GPU 地址空间用途不同。移除分配被拒后轮换所有者的逻辑，检查 ACL 项数与冲突位，仅在 Vermeer 上注册这两个堆。MSM GEM 拒绝把已识别的安全堆对象映射给 CPU 或普通 GPU VM，VM_BIND 在修改页表前检查整个批次，显示端拒绝安全类别混杂的多平面帧。
- 同版原厂 vendor_boot 八份 DTB 的 GPU 用户、LPAC、安全 SID 依次为 0、1、2。运行中 GPU 节点只列出 0、1。当前 `a6xx_gpu.c` 将可信显存范围清零，已有安全显示 VM 和 ZAP 初始化不足以提供受保护 GPU 提交。未将 SID 2 接入普通域，未改动 Vulkan 特性位或扩展表。
- 在独立的 Mesa 26.3.1 [源码补丁](vendor/xiaomi/vermeer/hal/turnip/0001-protected-memory-types.patch)中按图像和缓冲区的保护属性筛选类型，拒绝在普通导入路径上处理受保护 AHB。补丁可无模糊匹配应用，Linux MSM 后端和使用 Android stub 的主机构建链接通过，另编译检查 Android 的 AHB 分支。未生成或替换手机上的 Android Turnip 驱动。
- 本轮 ADB 测试在国行 OS4.0.2.0.XNKCNXM、B 槽、Enforcing 下进行。首次检测时为 `cdspfix2`、启动计数 96，受保护 AHB 走相机预览 ACL。复测时设备已为 `shmfix1`、启动计数 99，Turnip 摘要相同。直接申请 16 KiB 安全像素堆成功，所有者为 CP_PIXEL。通过 Android 分配同尺寸、采样及颜色附件用途的受保护 AHB 成功，所有者为 CP_CAMERA。实机普通和受保护 AHB 的 Vulkan 属性查询均返回类型掩码 `0x7`，受保护兼容掩码为零。
- `gpu_render --control` 在 Adreno 740 上完成离屏提交并核对 4,096 个像素。完整测试因缺少保护特性及受保护图形队列返回 1，未提交受保护工作。SurfaceFlinger 也未启用受保护上下文。四项 Vulkan 扩展与 FP64 仍缺失。候选 clvk 两种内核回读通过，临时探针及库已清理。
- `check-vermeer` 主机 428 项测试、`check-board-off` 78 个对象通过。核对普通版和调试版配置，编译普通版相关对象。调试版 `vksec2` 以当前工作树构建，包含本地已有的 `shmfix1` 配套改动、clvk、启动日志、KASAN、SukiSU、ThinLTO 和 `USERDATA_FSCOMPRESS=1`。EROFS 60,751,872 字节，`verify-boot`、`verify-modules` 通过，含 183 个标签和 22 个模块，SukiSU 仍跳过符号检查。用同版 B 槽已校验备份的副本完成 QEMU 安装演练。未刷入或启动候选内核，受保护 GPU 地址空间、固件切换、端到端显示和扩展工作负载尚未验证。

### 接入可选的 clvk GPU 计算并核对 Turnip 能力

- 基于 `4ad0cd39ab50`。国行 OS4.0.2.0.XNKCNXM 的 Route-B 没有 KGSL，原相机适配层按 `c0077794f5ed` 对普通进程返回零平台。拆分 DDK 构建可指定 `VERMEER_CLVK_DIR`，从固定摘要的 Termux arm64 包加入 clvk、clspv 和独立 C++ 运行库。分派库保留原导出和相机入口，禁止将 clvk 句柄交给原厂私有实现。默认不打包 clvk。为容纳编译器，板级 ram15 上限、打包和安装校验同步扩至 64 MiB，vendor_boot 仍限 96 MiB。
- 实机在同版 ROM 的 B 槽、`6.18.70-android17-6-4k-vermeer-cdspfix2`、SELinux Enforcing 下临时加载候选库。启动计数 95、96 时均枚举到一个 Turnip Adreno 740 GPU，在线编译并执行两个内核，16 个整数和 65,536 个 FP32 结果全部匹配。系统库和模拟相机进程名的对照均为零平台。两项 DSP 服务运行。临时文件已清理，未实测应用命名空间、SNPE 推理和相机工作流。
- Turnip 报告 Vulkan 1.4.363，支持加速结构和光线查询。受保护内存、图形保护队列、受保护内存类型、视频解码队列族、光追管线、网格着色器和 FP64 均缺失。未公布 `VK_KHR_ray_tracing_pipeline`、`VK_EXT_mesh_shader`、`VK_QCOM_render_pass_transform` 和 `VK_KHR_video_decode_queue`。SurfaceFlinger 未初始化受保护设备。启动计数 96 时 `--require-opencl` 通过，加入 `--require-vulkan` 后返回 1。未改动 Vulkan 驱动或刷入候选包。
- 主机 `check-vermeer` 在当前工作树通过 423 项测试。普通版与调试版均核对请求配置和生效配置，普通版编译挂载与 RAM 盘对象，调试版 `check-board-off` 编译 75 个对象。隔离无关覆盖层改动，使用同版 ROM、ThinLTO、启动日志、KASAN、SukiSU 和 `USERDATA_FSCOMPRESS=1` 构建 `clvk1`。EROFS 为 60,755,968 字节。三份 OpenCL 库与临时实测文件一致。`verify-boot`、`verify-modules` 通过，含 183 个 SELinux 标签、22 个模块和 3,044 项 CRC，沿用 SukiSU 跳过符号检查。未启用 clvk 的 `cdspfix2` 镜像亦通过校验。在核对摘要的同版 B 槽备份副本上用 QEMU 演练 AnyKernel3，内核、平台片段、板级 DTB 参数、init、SukiSU 和 fstab 与候选产物一致。

### 核对 CDSP 兼容桥并补充 GPU 探测回归

- 基于 `4ad0cd39ab50`。旧的 CDSP 节点权限记录早于 `38445e57e267`。核对 `cdspfix2` 的请求配置和生效配置，FastRPC 与 CDSP 兼容桥均已启用。修正板级说明中仍将 Route-B 视作无 CDSP 的表述。未改变启动、相机、GPU 或 DSP 的运行行为。
- 原探测按扩展名检查 Vulkan 受保护内存，只枚举 OpenCL 设备。新增独立 arm64 探针，按 Vulkan 1.1 核心特性、图形队列族和内存类型检查，满足条件时创建设备并取得受保护队列。对各 OpenCL GPU 提交计算并回读，识别提交成功却未执行的情况。
- 主机验证使用 Khronos 头文件和 QEMU，`make -f build.mk check-vermeer` 的 415 项单测通过。主机编译的相机适配库在模拟无 KGSL 时返回 `-1001` 和零平台。Linux arm64 探针在 QEMU 模拟后端上分辨正常计算与空跑。Android arm64 产物通过交叉编译与 ELF 检查。
- 用原参数复核 OS4.0.2.0.XNKCNXM、`6.18.70-android17-6-4k-vermeer-cdspfix2` 调试版已有产物，`verify-boot` 和 `verify-modules` 通过。SukiSU 沿用跳过符号检查的设置。
- 实机复测为同版 ROM、B 槽、`cdspfix2`、启动计数 95、SELinux Enforcing。临时上传的探针与主机 SHA-256 一致，测试后已清理。设备上的 OpenCL 适配库与 Turnip 库分别匹配该版构建产物。无 KGSL，普通调用返回 `-1001` 和零平台，未执行 OpenCL 计算或测试应用推理。
- Turnip Adreno 740 报告 Vulkan 1.4.363，`shaderFloat64=0`，未公布 `VK_KHR_ray_tracing_pipeline`、`VK_EXT_mesh_shader`、`VK_QCOM_render_pass_transform` 和 `VK_KHR_video_decode_queue`。受保护内存特性、受保护图形队列和受保护内存类型均为零，探针跳过受保护设备创建。SurfaceFlinger 的 Graphite 后端也报告未初始化受保护设备且不支持受保护上下文。
- 实机配置启用 FastRPC 和兼容桥，CDSP 远端处理器、`vendor.cdsprpcd` 和 `vendor.dspservice` 均为 `running`，守护进程持有 `/dev/adsprpc-smd-secure`，未发起新的 DSP 推理。主机校验同版 B 槽备份后，用 QEMU 运行 `cdspfix2` 调试版 SukiSU 安装包的修补步骤。三个输出的 SHA-256 逐一匹配本次读取的 B 槽分区。未重刷、重启或切槽。

## 未提交 · 哔哩哔哩 HEVC 视频停在首帧

国行 OS4.0.2.0.XNKCNXM、Vermeer v2、哔哩哔哩 9.24.0 实机复现。横屏 1920×1080 和竖屏 1080×1920 的 QTI HEVC 解码器均输出 Venus NV12，SurfaceTexture 逐帧创建 EGLImage 失败（0x300c，格式 2141391876），随后播放器报告 updateTexImage 错误。设备已加载 `e5cc6d5edd93` 的帧历史锁修复。`9a4f7894816e` 的转换只对 P010 改选 RGB，8 位 NV12 仍直接传到纹理消费者。

扩展 QC2 的格式选择和转换，保留 P010 路径。核对实机 VNDK v33 的 libyuv 导出。同版 vendor 两个播放库哈希校验通过，QEMU 执行修改后的格式选择指令通过 8 组输入输出组合，6 项 Python 播放测试通过。本轮未编译，新增 C++ 测试和镜像校验未执行。

同版 ROM、Vermeer v2 和哔哩哔哩 9.24.0 复测，设备过滤器哈希与修改后一致。两轮 HEVC 播放的 1920×1080 和 1280×720 首帧均输出 RGBA8888，播放器按时间戳上报 30 fps，未再见 EGLImage 创建失败或 updateTexImage 错误。一次低帧率提示出现在停止播放和音频暂停之后。未测实际呈现帧率，竖屏、色差和高帧率负载待复测。

## `516f3e02f36a` · 修复 SHM Bridge 下人脸解锁失败（`shmfix1`）并按 `HW_COMPOSER` 门控安全预览 ACL

- **根因与修改**（`include/linux/vermeer_display.h`、`drivers/dma-buf/heaps/system_heap.c`、`drivers/platform/xiaomi/vermeer/smcinvoke/compat.c`、`vendor/xiaomi/vermeer/scripts/face_unlock.py`、`test_qtee_bridge.py`、`test_camera_video.py`）：
  - **第一层（`SHM Bridge failed: ret 15`）**：`guest12`（`975b4ee72278`）启用 `CONFIG_QCOM_TZMEM_MODE_SHMBRIDGE=y` 后，`miface-session` 将 480 KiB 安全缓冲（`CP_CAMERA=13`、`CP_CAMERA_PREVIEW=29`）交给 `smcinvoke_create_bridge()`，原兼容层未读取 `dma_buf` 的多 VMID/权限 ACL，统一按 HLOS/RW 调用 `qcom_tzmem_shm_bridge_create()`，触发 `ret 15` 与 `miface send cmd fail:-1`。对照原厂 `smcinvoke_dlkm.ko` 与 `qcom-scm.ko`，在 `system_heap.c` 记录借出/安全缓冲的 VMID 与权限数组并导出 `k70_dmabuf_is_exclusive_owner()` / `k70_dmabuf_copy_vmperm()`（`vermeer_display.h` 提供板级关闭时的空内联桩），在 `smcinvoke/compat.c` 新增 `pack_shmbridge_acl()` 按原厂位序打包 `ns_vmids` / `ns_perms` / `ns_vmid_num` / `tz_perm`（`ns_vmid_num <= 4`）并改走 `qcom_scm_shm_bridge_create()`，且在复用重叠 bridge 时校验 ACL 一致；`test_qtee_bridge.py` 增补边界、不匹配拒绝及 `{13, 29}` / `{6, 4}` 打包单测。
  - **第二层（`K70SHM: bridge create failed ret=92`）**：刷入 `shmfix1` 内核后，`{13, 29}` 请求改为被 Kalama hypervisor `ACHypCreateSHMBridge` 以 `0x5c`（`92`）拒绝。反汇编 `hyp.img` 策略表确认：`id=1`（`{CP_CAMERA=0xd: RWX}`）与 `id=4`（`{CP_CAMERA_PREVIEW=0x1d: RWX}`）允许创建 SHM Bridge（`flag14=1`），而 `id=18`（`{CP_CAMERA=0xd: RWX, CP_CAMERA_PREVIEW=0x1d: R}`）禁止创建（`flag14=0`）。反汇编原厂 `libgralloccore.so` 与 `libmiface.so` 确认：`miface-session` 以 `usage=0x4000`（不含 `GRALLOC_USAGE_HW_COMPOSER` `0x800`）创建 `AImageReader`，原厂仅在 `0x800` 置位时追加 `CP_CAMERA_PREVIEW`；而 `27ce33e7add5` 曾无条件把 `allocator-service` 偏移 `0xA718` 改为 `0x30`。现保留 `0xA718` 为 `0x10`，并在 `face_unlock.py` 将 `0x19a0c..0x19a28` 的一次性打开日志替换为按 `usage & 0x800` 选择 `0x30` / `0x10` 的门控指令（新 `SECURE_CAM_SHA256=d3c9bdc6830c878a578e49b698d046981e39371737a81280cbf9cff896f930ef`），同步更新 `test_camera_video.py`。
- **验证**：
  - 隔离构建与校验：为避开工作区并发修改（`clvk` / `ram15` 64 MiB），基于 `4ad0cd39ab50` 临时工作树 `out/wt-shmfix1` 构建 `out/shmfix1-debug-sukisu`（`6.18.70-android17-6-4k-vermeer-shmfix1`、`USERDATA_FSCOMPRESS=1`、`VERMEER_DEBUG=1`、`VERMEER_BOOT_LOG=1`、`VERMEER_KASAN=1`、`VERMEER_DEBUG_SU=1`、`LTO=thin`）。含 `allocator-service` 补丁后，`git diff --check` 与 `make -f build.mk check-vermeer` 通过（`411` 项通过、`1` 项跳过，含 10 项附加脚本检查、`184` 项配置覆盖及 ACK 基线校验）；内核改动后 `check-board-off` 通过（75 个公共对象）。重打包 `Vendor EROFS` 为 `30519296` 字节（`ram15` 剩余 `3035136` 字节），`verify-boot` 与 `verify-modules` 通过（180 个 SELinux 标签、7 个 WLAN 模块 / 1103 项 CRC、22 个 EROFS 模块 / 3044 项 CRC，沿用 `--skip-ksu-symbol-check`）；产物 `AnyKernel3-vermeer-debug-sukisu.zip` SHA-256 为 `d000f3605bdf2451bb8b3ae9fc24a57e823b988ab00a40d7b76d1e6c10a36880`（主机 `vendor_boot.img` `bc396c17…`、`boot.img` `552ff56e…`、`init_boot-sukisu.img` `7c8e6a73…`）。
  - 实机刷入与冷启动（国行 `OS4.0.2.0.XNKCNXM`、B 槽、`orange`）：刷前完成 B 槽三分区双读校验备份（`/root/vermeer-backups/os402-before-shmfix1-b-20270101/` 与 `/root/vermeer-backups/os402-before-shmfix1-alloc-b-20270101/`）。经 Recovery `VERMEER_DRY_RUN=1` 演练与正式写入后，独立回读哈希与预演完全一致（`boot_b` `2ed3c6df20745006ae2a095e08b6ce8cbcd91981f5c1d563c2c307f8d20a7605`、`vendor_boot_b` `173fe2f563766fff6ca7ed7fd77a7a545ba4196bc1251f2c06000736beb2a921`、`init_boot_b` `bf2fb28ed557d69d9fe063cd08a56f5d59a29586b54f6eadbdfa3d1a333e30ee`）。冷启动至 `sys.boot_completed=1`（`Enforcing`、24 个已加载模块、`K70SHM: registered pool, memory protection rc=7`、`cpusys_vm: RM accepted secure start`、`vendor.wv.oemcrypto.debug.enable_ce_smmu=false`、`persist.vendor.sys.pay.widevine=1`、无新增 tombstone、无 `KASAN`/`Oops`/`BUG:`/`Call trace`），实机 `/vendor/bin/hw/vendor.qti.hardware.display.allocator-service` SHA-256 匹配 `d3c9bdc6…`。
  - 人脸解锁实机验证：开机首次解锁后锁屏唤醒，用户确认识别正常；`dumpsys face` 报 `accept: 1`、`reject: 0`、`Error: 0`、`Latency: 526 ms`、`HAL deaths since last reboot: 0`；`vermeer-allocator` 与 `dmesg` 确认走 `flags=0x10`、`vmids=13,0`、`owners=0x2000` 并正常释放，无 `ret=15`、`ret=92`、`failed ret -5` 或 `miface send cmd fail:-1`。
- **未覆盖与已知限制**：
  - 本次启动未实测人脸录入预览路径（未捕获 `K70SHIM` 与 `K70SDE-SEC: camera preview enabled` 日志），`usage & 0x800` 门控在录入预览下是否命中 `flags=0x30` 待后续实测。
  - 人脸录入预览框顺时针旋转 90° 仍未修复（与 `27ce33e7add5` 已知问题一致）：前摄传感器 `Orientation: 270`，`k70_c3_shim.c` 未解析 `LayerCommand.transform` 且提交 `modifier=0` 的线性 `NV12`/`NV21`；主线 `dpu_9_0_sm8550.h` 未启用 `DPU_SSPP_INLINE_ROTATION` / `rotation_cfg`，且主线 `dpu_plane.c` 与原厂 `msm_drm.ko` 的 `true_inline_rot_v1/v2/v201` 表均仅支持 UBWC 格式做 inline rotation，当前分配器仅分配线性缓冲且 Turnip 暂不支持受保护内存。

## `17dd8457955b` · 关闭 Widevine CE SMMU 虚拟地址映射以恢复 L1，并核实 StrongBox 缺失

- **根因与修改**（`vendor/xiaomi/vermeer/scripts/overlay.py`、`verify_boot.py`、`test_graphics.py`、`vendor/xiaomi/vermeer/README.zh-CN.md`）：
  - **Widevine L1 退回 L3**：国行 `OS4.0.2.0.XNKCNXM` 的 `vendor/lib64/liboemcrypto.so` 默认读取 `vendor.wv.oemcrypto.debug.enable_ce_smmu=true`。主线 6.18 无下游 `/dev/qce`（`qcedev-mod_dlkm`），`DataBufferManager::alloc_scratch_buffers()` 调用 `cp_qce_open()` 失败后中止 `OEMCrypto_Initialize()`（`_oecc01`），随后卸载 TA 报 `EBADF`，导致重试报 `TA Result : 10` 并回退到 L3。同时反汇编 `odm/lib64/libmt@1.3.so` 与 `libwvkeybox.so` 确认 `MTService::widevine_get_version()` 调用 `wv_check_keybox()` 失败时会把 `persist.vendor.sys.pay.widevine` 设为 `2`（成功为 `1`）。
  - 在 `overlay.py` 新增 `disable_widevine_ce_smmu()`（缺失时追加 `vendor.wv.oemcrypto.debug.enable_ce_smmu=false`，为 `true` 时改为 `false`，已为 `false` 保持幂等，重复或异常值报错），并在 `verify_boot.py` 增补 `/build.prop` 单条精确校验，在 `test_graphics.py` 增补单元测试。未修改内核源码与模块，未手动改写持久属性。
  - **StrongBox KeyMint 核实**：同版 `vendor`、`odm` 及 `vendor_dlkm.img` 均未提供 StrongBox KeyMint HAL 或 `spcom`/`spss` 模块；`libkeymasterutils.so` 的 `SpuKeymasterUtils::is_spu_km_enabled()` 硬编码返回 `false`，`vendor/build.prop` 设 `vendor.gatekeeper.disable_spu=true`。`service list` 仅注册 `IKeyMintDevice/default`，`No StrongBox Keymint available, so no RoT transfer` 属预期提示。
- **验证**：
  - 主机验证：`make -f build.mk check-vermeer`（411 项通过、2 项跳过，184 项配置覆盖及 ACK 基线校验）与 `git diff --check` 通过。
  - 隔离构建与校验：为避开工作区并发修改（`clvk` / `ram15` 64 MiB），基于 `4ad0cd39ab50` 临时工作树仅合入上述 `overlay.py` 与 `verify_boot.py` 改动，复用 `cdspfix2` 同版内核、22 个模块、HAL 与 `boot.img` / `init_boot-sukisu.img` 重新打包 `out/widevinefix1-debug-sukisu`（内核 `6.18.70-android17-6-4k-vermeer-cdspfix2`、`USERDATA_FSCOMPRESS=1`、`Vendor EROFS` `30478336` 字节、`ram15` 剩余 `3076096` 字节）。比对 `/build.prop` 仅新增 `vendor.wv.oemcrypto.debug.enable_ce_smmu=false`。`verify_boot.py`（180 个 SELinux 标签，SukiSU 沿用 `--skip-ksu-symbol-check`）、`verify_modules.py`（7 个 WLAN 模块 / 1103 项 CRC、22 个 EROFS 模块 / 3044 项 CRC）与 AnyKernel3 打包（SHA-256 `fec8c47fc2255237b138db0b0ca8507d053740ec678d032a4da0ad949cb61bea`）均通过。
  - 实机刷入与冷启动验证（国行 `OS4.0.2.0.XNKCNXM`、B 槽、`orange`）：刷前完成 B 槽三分区双读校验备份（`/root/vermeer-backups/os402-before-widevinefix1-b-20270101/`）。经 Recovery `VERMEER_DRY_RUN=1` 演练与正式写入后，独立回读哈希一致（`boot_b` `7e74f8a4…`、`vendor_boot_b` `37e607a9…`、`init_boot_b` `bf2fb28e…`）。冷启动至 `sys.boot_completed=1`（`Enforcing`、`vendor.all.modules.ready=1`、`vold.has_compress=1`、`vendor.post_boot.parsed=1`、`vendor.mpctl.init.complete=1`、24 个已加载模块、`cpusys_vm` `stage=start done=1 rc=0 vm_status=3`、`shm_bridge_rc=0`、无新 tombstone、无 `KASAN`/`Oops`/`BUG:`/`Call trace`、无 Widevine/KeyMint/MTD AVC 拒绝）。
  - 冷启动后无任何手动 `setprop` 或 HAL 重启：`/vendor/build.prop` 与运行属性均为 `vendor.wv.oemcrypto.debug.enable_ce_smmu=false`；`mtd@1.3` 开机执行 `OEMCrypto_Initialize` / 分配与释放全部 scratch buffers 后，`persist.vendor.sys.pay.widevine` 自动由 `2` 更新为 `1`；`dumpsys android.hardware.drm.IDrmFactory/widevine`（`dumpsys media.drm` 找不到服务）直接上报 `default_security_level: 'L1'`、`hdcp_level_max: 'HDCP-2.3'`、`provisioning_model: 'Keybox'`、`production_ready: 'True'`、`system_id: '30445'`、`oemcrypto_build_info: 'API_Version: 17.0 LibOEMCrypto_Version: 1.70 TA_Version: 1.163'`；全程无 `cp_qce_open`、`UnloadApp` 或 `SHM Bridge failed` 错误。
  - 冷启动早期 `keystore2` 日志确认：`TRUSTED_ENVIRONMENT` KeyMint（v200）正常就绪，`Shared secret negotiation concluded successfully.`；全部 3 次 `MiEvent`（EventId `904003030`、`{"ErrType":"keymint_transaction_fail"}`）均紧跟 `failed to create compat KeyMint device for STRONGBOX`（分别为启动探测、`shared_secret_negotiation.rs:287` 的 `No StrongBox Keymint available, so no RoT transfer` 及 `maintenance.rs:221` 的 `earlyBootEnded failed for StrongBox as it is not available`）。
- **未覆盖与独立观察项**：
  - `libmediandk.so` 只读探针已确认 `isCryptoSchemeSupported("cenc", "video/mp4")=1`、`securityLevel=L1`、`resourceRatingTier=3`（`externdeps_get_resource_rating_tier` 在无 `DisplayConfig` 时回退至 tier 3），且 `AMediaDrm_getProvisionRequest` 返回 `status=0`（`req_len=1339`）；因 `/data/vendor/mediadrm/IDM1013/L1/` 仅含 `usgtable.bin` 尚未在线下发 L1 证书，`AMediaDrm_openSession` 返回 `-20001`（`NOT_PROVISIONED`），真实 CENC `decrypt_cenc` 与安全视频播放待 L1 证书在线配置后实测。
  - 早期启动的 `keymint_set_version ret: -40`（`KM_ERROR_INVALID_TAG`，初始探测 `0x3121` 后 `globals.rs` 正常协商至 v200）与 `abort_operation ret: -28`（`KM_ERROR_INVALID_OPERATION_HANDLE`，对应 `SyntheticPasswordManager` / `mtd@1.3` 结束会话）已排查为无害行为；`system_app` 读取 `vendor_hal_keymint_qti` 文件的 AVC 拒绝未改动。
  - 此前观察到的 `miface-session` `SHM Bridge failed: ret 15` 已在上方 `shmfix1` 条目中修复并实机验证人脸解锁通过。

## `38445e57e267` · `cdspfix2` 打通 CDSP FastRPC 并修复 `/vendor/lib/rfsa/adsp` 叠加层遮蔽

- 根因与修复（`CONFIG_XIAOMI_VERMEER_ADSPRPC_COMPAT`，依赖 `QCOM_FASTRPC=y`，零 `vendor-overlay.erofs` 增量）：
  - 原先相机启动报 `bitmlengine.cpp:83/88 domainsOpen() Open bitml domains failed twice with error 512`：原厂 `libcdsprpc.so` 硬编码 `/dev/adsprpc-smd{,-secure}` 及下游 `0xc0105201..0xc0385215` ioctl ABI，与主线 `drivers/misc/fastrpc.c` 不兼容，且 `mount.c` 禁用了 `vendor.qti.cdsprpc-service.rc`。
  - 新增 `drivers/misc/fastrpc_vermeer_compat.h` 并在 `drivers/misc/fastrpc.c` 抽取 `*_kern` 复用函数与 CDSP `probe`/`remove` 最小挂钩（关闭板级选项时退化为空内联桩）。
  - 新增 `drivers/platform/xiaomi/vermeer/adsprpc_compat_abi.h`、`adsprpc_compat.c` 及主机单测 `vendor/xiaomi/vermeer/scripts/test_adsprpc_compat.sh`（接入 `check-vermeer`），注册 `/dev/adsprpc-smd`（`0664`）与 `/dev/adsprpc-smd-secure`（`0644`），复用原厂 `libcdsprpc.so`、`cdsprpcd`、`ueventd.rc` 与 SELinux 标签，仅对接 CDSP（`domain == 3`，其余域返回 `-ENODEV`），惰性分配 `compute-cb` 会话，不跨阻塞 RPC 持 `fctx->lock`。修复 `filefd < 0` 归一化为 `0`、`filelen > 0 && filefd == 0` 的 `kvmalloc`+`copy_from_user` PAN 安全暂存、`INVOKE*`/`MEM_MAP` 属性位清零（避免下游 `NOVA=1` 误触发 `FASTRPC_ATTR_SECUREMAP=1`）、按值读取 `SETMODE` 以及 `MMAP`/`MEM_MAP` 的 `copy_to_user` 失败回滚；`mount.c` 在启用兼容桥时不再禁用 `vendor.qti.cdsprpc-service.rc`。
  - 经 `cdspfix1` 实机排查发现两处额外根因并一并在 `cdspfix2` 修复：① `fstab.qcom` 在 `4.81s` 挂载 `/vendor/lib/rfsa/adsp` 后，`mount.c` 的 `vermeer_mount_route_b_hw_overlays()` 在 `4.82s` 挂载父目录 `/vendor/lib` 覆盖层，将 76 个 ODM 相机 DSP skel/模型文件完全遮蔽（`bitmlengine` 错误从 `512` 变为 `-2147482618` / `0x80000406`），现已在 `ovl32` 成功后重叠加 `/vendor/lib/rfsa/adsp`（`K70ROUTEB: ovl_adsp=0`，合并共 106 个文件）；② 加载大体积 skel（`libSnpeHtpV73Skel.so` 7.13 MB）时 `apps_mem_request_map64` 调用 `MMAP_64(flags=0x1000, fd>0, vaddrin!=0)` 触发主线 `adding user allocated pages is not supported`，现新增 `fastrpc_compat_mmap_fd()` 映射调用方 dma-buf 并发送 `FASTRPC_RMID_INIT_MMAP`，`fastrpc_compat_munmap()` 配对 `FASTRPC_RMID_INIT_MUNMAP` 释放。
- 主机验证：
  - `make -f build.mk check-vermeer` 通过 410 项单测（1 skipped，含 `adsprpc compat ABI test passed`）、184 项配置覆盖及 ACK 基线/20 个共享路径校验；`git diff --check` 通过。
  - `check-board-off` 通过（75 个公共对象无 `vermeer_` 引用）；独立编译 `XIAOMI_VERMEER=n` 的 `drivers/misc/fastrpc.o` 通过（无 `vermeer`/`fastrpc_compat` 未定义符号）；普通版配置（关闭 `DEBUG`/`BOOT_LOG`/`KASAN`）编译 `fastrpc.o` 与 `adsprpc_compat.o` 通过（`cdspfix1` 已验）。
  - 使用 `out/nodesfix1-erofs256-debug-sukisu/rom-inputs`（国行 `OS4.0.2.0.XNKCNXM` 校验缓存输入）、`USERDATA_FSCOMPRESS=1`、`VERMEER_DEBUG=1`、`VERMEER_BOOT_LOG=1`、`VERMEER_KASAN=1`、`LTO=thin` 及 SukiSU 构建 `out/cdspfix2-debug-sukisu`（`6.18.70-android17-6-4k-vermeer-cdspfix2`），改动文件零编译警告；`AnyKernel3-vermeer-debug-sukisu.zip` SHA-256 `760b70969661f56dbc17c3b35d3d3a623981f317a9ed5e4551be40290b3faf6e`，`Vendor EROFS` `30478336` 字节（`ram15` 剩余 `3076096` 字节）。`verify-boot` 与 `verify-modules` 通过（7 个 WLAN 模块 / 1103 CRC、22 个 EROFS 模块 / 3044 CRC、180 个 SELinux 标签，SukiSU 沿用 `--skip-ksu-symbol-check`）。
- 实机验证（国行 `OS4.0.2.0.XNKCNXM`、B 槽）：
  - 刷前在 `cvpfix2` 完成 B 槽三分区双读校验备份（`/root/vermeer-backups/os402-before-cdspfix1-b-20270101-030751/`）。`cdspfix2` 经 Recovery `VERMEER_DRY_RUN=1` 与正式刷入后独立回读哈希均一致（`boot_b` `7e74f8a4…`、`vendor_boot_b` `a46aadf1…`、`init_boot_b` `bf2fb28e…`）。
  - 重启至 `sys.boot_completed=1`（`6.18.70-android17-6-4k-vermeer-cdspfix2`、`Enforcing`、`vold.has_compress=1`、`vendor.all.modules.ready=1`、24 个模块含 `kernelsu`）；`/dev/adsprpc-smd`（`0664`、`vendor_qdsp_device`）与 `/dev/adsprpc-smd-secure`（`0644`、`vendor_xdsp_device`）权限标签正常；`vendor.cdsprpcd` 与 `vendor.dspservice` 均 `running`；`K70ROUTEB: ovl_adsp=0`、`/vendor/lib/rfsa/adsp` 可见全部 106 个文件。
  - 实测启动相机、快门拍照、切换录像 intent 与快门并强制停止：`vendor.qti.camera.provider-service_64` PID 保持 `1313` 无重启，`bitmlengine.cpp:(83|88|215)` 错误为 `0`，CDSP `remote_handle64_open` 成功打开 `libbitml_nsp_v2_skel.so`（1）、`libSnpeHtpV73Skel.so`（15）、`libdspqueue_rpc_skel.so`（15）与 `libmialgo_rfs_cdsp_skel.so`（1）。`dmesg` 无 `adding user allocated pages is not supported`、无 `fastrpc` 错误、无 `KASAN`/`Oops`/`BUG:`/`Call trace`；无 FastRPC/rfsa 相关 AVC denial，无新 tombstone。
  - 非阻塞观察项：`libcdsprpc.so` 调用可选 `remote_session_control` request ID 2/11 返回 `0xe`/`0x14`，不影响上述 32 次句柄成功打开与相机运行；`cdspfix1` 调试时 `killall -9` 相机提供服务曾触发既有 `camera.ko`（`cam_mem_util_unmap`）的 `__file_ref_put_badval` 警告。长时相机/录像/待机表现待后续观察。

## `3c86c23b51f6` · `cvpfix2` 修复 `msm_cvp` 运行时报错与持久化/缓存资源未释放

- 根因与修复（仅改动外部模块 `vendor/xiaomi/vermeer/modules/media/eva/msm/eva/`，未触碰公共内核对象）：
  - `cvp_hfi.c`（`__boot_firmware()`）：`msm_cvp_fw_low_power_mode` 默认为 `0` 时，`__enable_hw_power_collapse()` 直接返回 `0` 而未将 `cvp-core` GDSC 交由硬件触发，`CVP_CC_MVS1_GDSCR` 的 bit 31 保持置位，原代码仍无条件轮询 10 次并打印 `fail to power off CORE during resume`。现仅在 `__enable_hw_power_collapse()` 成功且 `msm_cvp_fw_low_power_mode` 非零时轮询 GDSC 下电状态，保留开启硬件电源折叠后的真实下电超时告警。
  - `msm_cvp_debug.c`（`msm_cvp_debugfs_init_core()`、`msm_cvp_debugfs_init_inst()`）：Android `kptr_restrict=2` 下 `%pK` 在 `snprintf()` 中恒输出全零，首个实例创建 `inst_0000000000000000` 后，后续并发实例触发 `-EEXIST` 并打印 `Failed to create debugfs for msm_cvp`。现改为单调递增 `atomic_t` 命名 `inst_%u`（不泄露内核指针），在失败日志中补充目录名与 `PTR_ERR(dir)`，并把 `info` 创建检查从 `!info` 修正为 `IS_ERR_OR_NULL(info)`。
  - `msm_cvp_buf.c`、`msm_cvp_buf.h`、`msm_cvp.c`：
    - `msm_cvp_map_user_persist()`：此前对未使用的零描述符槽位（`fd = 0, Size = 0`）也按 `CVP_ERR` 打印；现对 `fd <= 0 && size == 0` 降级为 `CVP_MEM`，仅对半填充非法槽位（`fd > 0 || size`）打印 `CVP_WARN`；补齐与 `msm_cvp_unmap_user_persist()` 一致的 `offset` 最小头长度校验；中途槽位失败时回滚已映射的前序槽位；把 `msm_cvp_map_user_persist_buf()` 失败返回值从 `(u32)-EINVAL` 修正为 `0`（避免绕过 `!iova` 判断写入 `0xffffffea`）；把 `fd_arr` 从 `uint32_t *` 改为 `s32 *`（修复 `fd_arr[i] < 0` 恒为假），且 `session_send` 失败回滚时不覆盖原始错误码。
    - `msm_cvp_buf.h` / `msm_cvp_buf.c`（`struct cvp_internal_buf` 新增内部计数 `persist_refs`）：修复 `DMM_PARAMS` / `WARP_DS_PARAMS` 路径复用 `pbuf` 时 `atomic_inc(&pbuf->smem->refcount)` 移至锁外及在 `msm_cvp_session_deinit_buffers()` 释放 `cbuf` 时未归还 `smem->refcount` / 未清 `usage_bitmap` 的问题，消除 `warn: in use: 7fff0000/7fff0001 ... ref 2 pkt_type DMM_FRAME/DMM_PARAMS` 假告警与槽位永久占用（超出 `persist_refs` 的真实引用泄漏仍会触发告警）；让 `msm_cvp_unmap_user_persist_buf()` 正确处理 `is_params_pkt(pkt_type)` 回滚路径并补充 `!smem` 防护；同时补齐 `msm_cvp_session_find_smem()` 命中 `persistbufs` / `frames` 以及 `msm_cvp_session_get_smem()` 分配 `smem` 失败路径遗漏的 `msm_cvp_smem_put_dma_buf(dma_buf)` 泄漏，并在 `!IS_CVP_BUF_VALID` 的 `found` 分支引用归零时清除 `usage_bitmap`。
- 主机验证：
  - 基于 `6092ee24e7eb`，`make -f build.mk check-vermeer` 通过 410 项测试（1 项因缺少 `qemu-aarch64` 跳过）、183 项配置覆盖及 ACK 基线校验；`git diff --check` 通过。
  - 使用 `out/nodesfix1-erofs256-debug-sukisu/rom-inputs`（国行 `OS4.0.2.0.XNKCNXM` 校验缓存输入）、`USERDATA_FSCOMPRESS=1`、`VERMEER_DEBUG=1`、`VERMEER_BOOT_LOG=1`、`VERMEER_KASAN=1`、`LTO=thin` 及 SukiSU 构建 `out/cvpfix2-debug-sukisu`（`6.18.70-android17-6-4k-vermeer-cvpfix2`），4 个改动翻译单元零编译警告；生成 `AnyKernel3-vermeer-debug-sukisu.zip`（SHA-256 `5e4f131d3da04a8c768d47f31da17a459a0c5082b20dfe4f5a870d92ecfe01cf`），`vendor-overlay.erofs` 为 `30486528` 字节（`ram15` 剩余 `3067904` 字节）。
  - `verify-boot` 与 `verify-modules` 通过（7 个 WLAN 模块 / 1103 项 CRC、22 个 EROFS 模块 / 3044 项 CRC、180 个 SELinux 标签，随包 SukiSU 沿用 `--skip-ksu-symbol-check`）。未运行 `check-board-off`（未改动公共内核对象）。
- 实机验证（国行 `OS4.0.2.0.XNKCNXM`、B 槽）：
  - 刷前在 `kiwifix1`（启动计数 92、`kptr_restrict=2`、`/data` 挂载含 `lz4` 压缩）确认复现 `fail to power off CORE during resume`（2 次）。完成 B 槽三份启动分区双读 SHA-256 备份后进入 Recovery，执行 `VERMEER_DRY_RUN=1` 演练与正式刷入，三份分区独立回读哈希均与演练结果一致。
  - 约 30 秒重启至 `sys.boot_completed=1`（`6.18.70-android17-6-4k-vermeer-cvpfix2`、`Enforcing`、启动计数 93、`vold.has_compress=1`、`vendor.post_boot.parsed=1`、`vendor.mpctl.init.complete=1`、`vendor.all.modules.ready=1`、24 个已加载模块含 `kernelsu`、`cvp-glink-apps-dsp` 与 `ipcliteglink-apps-dsp` 均绑定驱动，无新 tombstone）。
  - 临时挂载 `debugfs` 实测（结束已卸载）：确认 `/sys/kernel/debug/msm_cvp/core0/` 节点及固件版本 `EVA.FIRMWARE.3.1-13_XM` 可读；依次触发开机 4 个 `vendor.qti.medi` 会话、相机拍照与录像切换（同时开启 `vendor.qti.came` 双会话与 `EvtQ_c2.qti.hev` 共 3 个并发实例，覆盖 `DMM`、`DMM_PARAMS`、`SET_PERSIST` 及 3 轮上下电折叠），确认并发目录 `inst_5`/`inst_6` 与 `inst_7` 均无冲突创建且退出后全部清理，各会话关闭时 `smem_leak_count=0`。
  - 实时 `dmesg` 与最新启动日志（第 115 份）中 `fail to power off CORE`、`msm_cvp_map_user_persist`、`Failed to create debugfs`、`warn: in use:`、`K70SMMU-VMID: pool empty`、`Failed to map table`、`Failed to allocate ARP`、`msm_cvp` `-12`/`Out of memory`、`BUG:`、`Oops` 与 `Call trace` 均为 `0`。既有的非目标提示（早期 `cvp_dsp_send_hfi_queue: DSP HFI queue released` 与 `msm_cvp_cleanup_instance Unexpected pm_qos off vote 0`）保持原样。长时相机/录像重负载回归待日常使用观察。

## `c05480b66313` · `kiwifix1` 消除 `kiwi_v2` 刷屏并补充 `-EBUSY` 休眠诊断

- `WMI service ext2 bit = 485` 对应 `WMI_SERVICE_WOW_STA_PS_PARAM_CACHE_SUPPORT`，`OS4.0.2.0.XNKCNXM` 的 `kiwi_v2` 固件返回的 `wmi_ext2_service_bitmap_len <= 7`，不包含该特性位。`is_service_enabled_tlv()` 将未限流的 `wmi_err` 降级为 `wmi_debug` 并保持返回 `false`，同时把 `service_id > WMI_MAX_EXT_SERVICE` 修正为 `>=` 防止 `len == 0` 时漏判 bit 256。
- `hdd_suspend_wlan()` 原先在活跃链路循环外无条件调用 `hdd_enable_host_offloads(adapter, pmo_apps_suspend)`，导致无 `vdev` 或未连接的次级接口每次挂起打印 `vdev is NULL`。现改为仅当 `adapter->deflink` 在活跃链路中通过 `wlan_hdd_validate_vdev_id()`、非空 `vdev` 和 `ucfg_pmo_is_vdev_connected()` 校验后才调用，保留 `hdd_enable_host_offloads()` 内原有的空指针错误日志。
- `cnss_pci_suspend_driver()` 会把 `driver_ops->suspend()` 的非零返回值统一转为 `-EAGAIN` (`-11`)。为 `vermeer_mhi_fast_suspend()`、`cnss_pci_suspend_bus()`、`cnss_rc0_suspend_late()`、`cnss_pci_suspend()` 与 `cnss_pci_suspend_noirq()` 的调试版 `-EBUSY` 分支补充不改变行为的 `KiwiFast` 状态输出，不重复调用可能自关闭的 `pm_wakeup_pending()`，并同步补齐 `test_kiwi.py` 的 `cnss_pr_info` 桩。
- `git diff --check`、`test_kiwi.py` 与 `test_fast_pm.py`（92 项）、`make -f build.mk check-vermeer`（410 项，1 skipped）及 Clang r596125 单文件编译均通过。以同版 OS4.0.2.0 校验匹配的缓存 `ROM_DIR` 构建 `6.18.70-android17-6-4k-vermeer-kiwifix1` 调试版 + SukiSU 单包，通过 `verify-boot` 与 `verify-modules`（7 个 WLAN 模块 1103 项 CRC、22 个 EROFS 模块 3044 项 CRC、180 个 SELinux 标签）。`ota_payload.py` 缺少 `system_ext` 大小上限导致直接 `ROM_ZIP` 解包失败，本次未修改该脚本。
- 国行 OS4.0.2.0.XNKCNXM、B 槽实测。刷前 `guest13` 抓包确认 `WMI service ext2 bit = 485` 累计 804 次、`hdd_enable_host_offloads: vdev is NULL` 累计 44 次；当时 `suspend_stats` 为 `fail=100, success=44, failed_freeze=57, failed_suspend=4, failed_suspend_late=1, failed_suspend_noirq=2`，`last_failed_errno=-16` 来自 `freeze`（`userspace-abort` 与 `[timerfd]`）及 `alarmtimer.0.auto`，而 `0000:01:00.0` 与 `1c00000.pcie` 实为 `-11` (`-EAGAIN`)。备份 B 槽三分区并核对 SHA-256，AnyKernel3 演练及正式写入回读均一致。
- 重启后 B 槽完成启动，7 个 WLAN 模块与 KernelSU 正常加载，`KiwiL1 request=1 ret=0`、`vermeer_l1ss=Y`、`vermeer_wow_fast=Y`、`keep_mask=8`。执行 11 轮插线 `rtcwake -m mem -s 3`（`s2idle`）：`WMI service ext2 bit = 485`、`hdd_enable_host_offloads: vdev is NULL` 与 `BUG: KASAN` 均为 0 次；`WLAN being suspended by OS` 11 次、`WoW Entry` 10 次；`suspend_stats` 为 `success=9, fail=2`（`failed_freeze=0`、`failed_suspend_late=0`、`failed_suspend_noirq=0`），9 次成功均完成 `KiwiFast` LPASS 交接且 `ret=0`，2 次失败分别为 `alarmtimer.0.auto` 返回 `-16` 与 `KiwiReject stage=reject_pmo` 返回 `-11`。测试后 `wlan0` 保持连接，网关 ping 2/2 无丢包，未发生重启。未覆盖拔线长时待机、`userspace-abort` / `[timerfd]` 冻结中止排查及普通版构建。

## `0ef534ff6c68` · `guest13` 在 OS4 固定来宾启动时跳过 VM_SET_TIME_BASE

- 同版 OS4 的 cpusys_vm 没有虚拟 RTC。旧版 RM 路径等待 VCPU_RUN 成功后直接复查请求与 READY 状态，再启动 VM 50。现代 RM 仍设置时间基准。未调整认证、内存保护初始化或其返回值处理。
- 使用国行 OS4.0.2.0.XNKCNXM、`USERDATA_FSCOMPRESS=1` 和 ThinLTO 构建 `6.18.70-android17-6-4k-vermeer-guest13` 调试版及 SukiSU 单包。与 `guest12` 相比，普通版和调试版的请求及生效配置仅版本后缀变化，调试版 vmlinux 导出表一致。反汇编确认旧版路径在等待成功后越过时间基准调用，现代路径保留调用。
- 普通版板级目录及 SCM、TZMem 对象编译通过。`check-vermeer` 410 项单测及专项检查、`check-board-off` 75 个公共对象通过。ASan、UBSan 和 QEMU ARM64 各通过 15 个模拟程序和 2 项同版 OTA 对照，覆盖两种启动路径的调用次数、取消、复位及失败回收。
- `verify-boot` 和 `verify-modules` 通过，核对 180 个 SELinux 标签、7 个 WLAN 模块的 1103 项 CRC、22 个 EROFS 模块的 3044 项 CRC。回读 AK3 校验清单、3 份 XZ 载荷、8 份内嵌设备树和 SukiSU 文件。沿用 `--skip-ksu-symbol-check`，本版未刷机，尚未实测模块加载和来宾启动。

## `975b4ee72278` · `guest12` 恢复 QTEE 共享内存桥及 SCM 内存保护初始化

- 对照国行 OS4.0.2.0.XNKCNXM 的 5.15.197 `qcom-scm.ko`。8 份原厂设备树都提供 `/firmware/qtee_shmbridge`，均未配置禁用属性。原厂探测路径启用共享内存桥，以 HLOS 单一所有者、两侧读写权限注册默认 4 MiB 池，再向 SIP 服务 0x19 的命令 7 传递两个零值。传输成功后仍检查服务返回值，非零时保留默认桥。未取得原厂运行时的 SCM 返回值。
- `guest11` 使用通用 TZMem，SMCInvoke 的注册函数直接返回成功，未执行上述初始化。现由板级存储片段启用 ACK SHM Bridge，区分固件不支持与注册成功。缓存池在注册后才交给 SMCInvoke，容量不足时不再将未注册的页传给固件。保留 4、2、1 MiB 的分配顺序。相同 DMA-BUF 区间共享引用，只接受物理连续且 DMA 地址与物理地址相同的 HLOS 读写映射，删除繁忙时限次重试，删除未获确认时保留映射和缓冲区。
- ICE v2 和派生软件密钥所用的临时缓冲改由 TZMem 管理，调用后显式清零。来宾镜像仍由 hypervisor 处理 PIL 共享内存，未改 VMID、权限、认证参数或失败回收条件。调试版在 VM_AUTH_IMAGE 前记录 `shm_bridge_rc`、`mem_prot_rc`，与 RM 和清理回复分开。
- 以同版 ROM、`USERDATA_FSCOMPRESS=1` 构建 `6.18.70-android17-6-4k-vermeer-guest12` 调试版及 SukiSU 单包。相比 `guest11`，生效配置仅变更本地版本与 TZMem 模式。反汇编确认默认池注册后调用 SCM 内存保护初始化。普通版相关对象编译、`check-board-off` 75 个公共对象、`check-vermeer` 410 项测试及专项检查通过。ASan、UBSan 及 QEMU ARM64 各通过 15 个模拟程序和 2 项同版 OTA 对照。
- `verify-boot`、`verify-modules` 通过，核对 180 个 SELinux 标签、7 个 WLAN 模块的 1103 项 CRC、22 个 EROFS 模块的 3044 项 CRC，以及 AK3 清单、3 份 XZ 载荷、8 份内嵌板级设备树及 SukiSU 文件。与 `guest11` 相比有 3 项既有导出 CRC 变化，本轮模块未引用这三项。SukiSU 沿用 `--skip-ksu-symbol-check`，其 66 个未在导出表中匹配的导入与上版一致。
- 同版 ROM、B 槽实测。启动计数 89 时备份并校验 `guest11` 的三个启动分区，安装后和重启后回读均与 AnyKernel3 演练一致。启动计数 90，仍在 B 槽，Build ID 与 `guest12` 一致。Android 完成启动，槽位标记成功，SELinux 为 Enforcing，KernelSU 模块已加载。
- 认证前默认池已注册，认证窗口内 hypervisor 日志无新增内容。约 5.505 秒时 RM 接受启动，VM 50 通知运行态。开机超过 14 分钟、主用户解锁并完成指纹认证后，qcrosvm 的 PID 和进程启动时间均未改变，仍持有 VM 和 vCPU 0，未见相关 SIGABRT。恢复共享内存桥及配套初始化后本次未复现校验错误 8，尚未单独隔离各项改动的作用。
- 实机 `hyp_b` 与同版 OTA 的 hyp 镜像等长部分逐字节一致，来宾 MDT、b02 哈希也匹配。约 0.604 秒时 SCM 内存保护服务返回 7。原厂 `qcom-scm.ko` 将非零结果归为未启用并保留默认桥。同版 hypervisor 的服务 0x19、命令 7 在内存分配、客户端环境、QRKS 服务以及 RTIC 保护元数据获取或校验失败时都可能返回 7。现有 `hyp_log` 仅覆盖数秒后的 VM_AUTH_IMAGE，无法确定本次失败分支。
- 认证后、启动前的 VM_SET_TIME_BASE 收到错误 6。`0b7a49415f53` 引入的时间基准调用来自通用 guestvm_loader，`db0abba10260` 接入旧版 vCPU 启动路径时保留了它。原厂 5.15.197 的 `gh_vcpu_ioctl` 在通知后直接启动 VM，在同版 vendor_boot 的 333 个模块和实机 vendor_dlkm 的 292 个模块中均未发现对 `gh_rm_vm_set_time_base` 的外部引用。
- 本版来宾的 `qcom,vm-config/vdevices` 仅含 rm-rpc，未声明虚拟 RTC。同版 RM 在请求长度不符时返回 4，状态不符时返回 3，缺少虚拟 RTC 或设置时间失败时均可返回 6。后两种情况的附加回复未保留。未改动 `guest12` 的调用路径。
- `/data` 在 127 毫秒内以 F2FS 读写挂载，启用 inlinecrypt 和元数据加密。ICE 密钥派生与编程返回成功，KeyMint、vold 和 QSEECom 服务运行。首次解锁后主用户从 RUNNING_LOCKED 转为 RUNNING_UNLOCKED，CE 可用属性为 true，应用与媒体目录恢复访问。mfp-daemon 注册指纹 HAL 并持有 Goodix 和 SMCInvoke 描述符，指纹成功计数从 0 增至 2，拒绝、锁定和 HAL 死亡计数均为 0。

## `975b4ee72278` · `guest11` 对齐 cpusys_vm 认证期间的映射时序并区分 hypervisor 日志

- 用户提供的 `nodesfix1` 状态显示认证返回校验错误 8，内核记录 `rc=-22`，来宾通知和查询均为初始化失败。复位未实现，未执行 VMID 释放。对照 OS4.0.2.0.XNKCNXM 的 qcrosvm，设置固件名失败后，启用日志时程序先读取 errno 构造日志，随后再次读取 errno 构造终止消息。崩溃消息中的 19 不能单独用来判断 ioctl 原始返回值。
- 原厂 `gunyah.ko` 在探测时建立 WC 映射，认证期间仍保留。旧版 RM 路径此前在 SCM 交接前解除映射。现完成读写屏障后交接，保留映射至认证请求返回或准备出错，交接后不访问来宾内存。VMID、PAS ID、固件字节、内存权限、签名认证和复位确认条件不变。
- 原厂 `tz_log_dlkm.ko` 通过 IMEM 描述符读取独立的 hypervisor 日志。调试版按原厂设备树与两份预留区声明校验范围，单独报告认证期间的 `hyp_log` 分类。未改变 RM 日志查询条件。
- 主机 ASan、UBSan 及 QEMU ARM64 各通过 11 个模拟程序和 2 项同版 OTA 对照。8 份原厂设备树均匹配 hypervisor 日志描述，4 MiB 写入结果与 OTA 分段、元数据及零填充逐字节一致。模拟覆盖认证返回 -22、复位未实现及保留内存。
- 使用同版输入、`USERDATA_FSCOMPRESS=1` 和与 `nodesfix1` 仅版本后缀不同的调试配置，构建 `6.18.70-android17-6-4k-vermeer-guest11` 及 SukiSU 单包。普通版单独完成配置和来宾、启动相关对象编译。`check-vermeer` 406 项测试及专项检查、`check-board-off` 74 个公共对象、`verify-boot` 和 `verify-modules` 均通过。校验 180 个 SELinux 标签、7 个 WLAN 模块的 1103 项 CRC、22 个 EROFS 模块的 3044 项 CRC。AK3 清单、三份 XZ 载荷、8 份内嵌板级设备树及两份 SukiSU 文件均已回读核对。构建沿用 `--skip-ksu-symbol-check`。
- 国行 OS4.0.2.0.XNKCNXM、B 槽实测。启动计数 88 时重新备份 `nodesfix1` 的三个完整启动分区，设备两次读取与主机备份的 SHA-256 一致。两次 AnyKernel3 演练结果相同，实际写入后逐分区回读匹配。重启后计数 89，仍在 B 槽，Build ID 与 `guest11` 一致，Android 完成启动，槽位已标记成功，SELinux 为 Enforcing，KernelSU 模块已加载。
- 实机 qcrosvm、来宾 MDT、b00 至 b03 及 `hyp_b` 中与同版 OTA 的 hyp 镜像等长的前缀均与对照文件匹配。ueventd 回退加载成功，交接前回读匹配。开机约 5.373 秒时 RM 拒绝 VM_AUTH_IMAGE，返回校验错误 8，工作线程返回 -22，未超时。通知及查询均确认 VM 50 初始化失败。复位未实现，保留 VMID。延长 WC 映射存续时间未消除故障。
- 认证窗口内 `hyp_log=quiet`，环形区通过范围及头部检查，写入位置和回绕计数均无变化。启动树未提供 RM 日志描述，GET_LOG 未实现，无法区分 PIL、共享内存桥或其他内部失败。qcrosvm 在设置固件名时收到 SIGABRT，QVirt-Mgr 记录子进程因信号 6 退出后仍报告启动流程完成。约 120 秒后管理服务和来宾属性仍显示 running，qcrosvm 已退出，实机调试报告判定为 `auth_validation_failed`。
- 对照同版原厂 `qcom-scm.ko`，共享内存桥探测路径在默认桥注册成功后调用 `scm_mem_protection_init_do`。本次内核使用 `CONFIG_QCOM_TZMEM_MODE_GENERIC`，板级 smcinvoke 兼容层未启用共享内存桥。尚未确认原厂运行时的注册结果或该差异与错误 8 的因果关系，未改动全局 SCM 配置。

## `5e8dfc1e8dca` · 为 vendor-overlay.erofs 腾出 ram15 余量

- `nodesfix1` 的 32 MiB RAM 盘仅剩 768 KiB。含可选 SurfaceFlinger 库的覆盖层继续使用 Zstd 19 级，将物理压缩簇从 32 KiB 增至 256 KiB。生成阶段报告剩余字节数，超限时在替换产物前失败。
- 使用相同国行 OS4.0.2.0 输入及原 `nodesfix1` 内核、HAL、DDK 模块重新打包。EROFS 从 32,768,000 降至 30,486,528 字节，余 3,067,904 字节。两版回读的 180 个条目内容及元数据一致。`check-vermeer`、`verify-boot` 和 `verify-modules` 通过。本次未做实机启动或 I/O 测试。

## 未提交 · 补齐 FastRPC CDSP 权限/标签与 N11 `max_brightness_clone`、`dynamic_fps`

- 对照 OS4.0.2.0.XNKCNXM 的 `vendor.img`、`system_ext.img`、`odm.img` 及内核源码排查权限/标签与缺失节点清单：
  - `/dev/fastrpc-cdsp` 与 `/dev/fastrpc-cdsp-secure`：`drivers/misc/fastrpc.c` 按 `vermeer.dts` 注册了两个节点，但基础覆盖层 `ueventd.rc` 与 `vendor_file_contexts` 仅覆盖 `fastrpc-adsp*`，导致 `ueventd` 将其回退为 `0600 root:root u:object_r:device:s0`。在 `vendor/xiaomi/vermeer/scripts/overlay.py` 新增 `append_device_rules()`（冲突即报错、幂等），按原厂 `adsprpc-smd` / `adsprpc-smd-secure` 约定补齐 `ueventd.rc`（`0664 system system` / `0644 system system`）和 `vendor_file_contexts`（`vendor_qdsp_device` / `vendor_xdsp_device`）。未启用 `vendor.qti.cdsprpc-service.rc`（Route-B 保持禁用）；原厂 `libcdsprpc.so` 仍按 `/dev/cdsprpc-smd`、`/dev/adsprpc-smd` 打开设备，主线 `fastrpc` ioctl ABI 亦未适配，故不创建伪符号链接。
  - `mi_display`：`drivers/gpu/drm/panel/panel-xiaomi-vermeer-n11.c` 抽出 `n11_scale_brightness_clone()`，新增只读 `max_brightness_clone`（按 `props.max_brightness=4095` 换算为 `16383`）与只读 `dynamic_fps`（输出 `ctx->refresh_rate`，对齐 `init.target.rc` 的 `0444`），并在 `overlay.py` 新增 `MI_DISPLAY_SYSFS_GENFSCON`（两项均标为 `vendor_sysfs_displayfeature`，不改原厂策略类型）。`disp_count` 与 `mipi_rw`（无安全/协议依据的原始 DSI 读写接口）未添加。
  - 未改动项及依据：`/dev/mi_exception_log` 在 `vendor`、`system_ext`、`odm` 的 `file_contexts` 与 `sepolicy.cil` 中均无定义（实机复查 `/system`、`/system_ext`、`/product`、`/vendor`、`/odm` 五个分区策略同样无 `mi_exception_log` 条目，现有日志无 AVC 拒绝或调用方，不借用权限过宽的 `miev_device`）；`/proc/sys/kernel/sched_boost` 未接入 `perf.c`（`init.qti.kernel.rc:50` 只写入 `1` 不释放，Kalama `targetresourceconfigs.xml` 已覆盖为 `/proc/sys/walt/sched_boost`）；`qcom-battery` 的 `slave_authentic`（K70 为单电芯，`batterysecret` 已通过 `authentic=1`）和 `reverse_chg_mode`（无无线反充硬件）不伪造；`/dev/metis_link`、`/dev/miev`、`/proc/kswapd_c`、`/sys/kernel/mi_memory_monitor`、`/sys/kernel/mem-offline/anon_migrate`、`/sys/kernel/qts`、`/sys/kernel/reserve_pool/pid`、`/sys/devices/system/cpu/hyp_core_ctl/hcc_min_freq` 属下游小米/高通私有或 Gunyah/TUI 依赖，ACK 6.18 无对应实现；6 条未绑定 RPMSG 通道在当前 DTS/配置下均无对应驱动（`PMIC_LOGS_ADSP_APPS` 对应的 `CONFIG_QCOM_PMIC_PDCHARGER_ULOG` 未启用）。
- 同步在 `vendor/xiaomi/vermeer/scripts/verify_boot.py` 增加 `ueventd.rc`、`vendor_file_contexts` 与 `MI_DISPLAY_SYSFS_GENFSCON` 回读校验，在 `test_rom_layout.py` 与 `test_n11_link.py` 增加主机单元测试。
- 主机与实机验证（基于 `977c635d9321` 工作树）：
  - `git diff --check` 与 `make -f build.mk check-vermeer`（405 项通过、1 项跳过，182 项配置覆盖及 ACK 基线校验）通过；使用同版 OS4.0.2.0 输入、`USERDATA_FSCOMPRESS=1`、`VERMEER_DEBUG=1`、`VERMEER_BOOT_LOG=1`、`VERMEER_KASAN=1`、`VERMEER_DEBUG_SU=1` 构建 `out/nodesfix1-debug-sukisu`（`6.18.70-android17-6-4k-vermeer-nodesfix1`），`verify-boot` 与 `verify-modules`（180 个 SELinux 标签、7 个 WLAN 模块 / 1103 项 CRC、22 个 EROFS 模块 / 3044 项 CRC）通过，随包 SukiSU 沿用 `--skip-ksu-symbol-check`。回读确认覆盖层体积 `32768000` 字节（距 32 MiB 上限余 768 KiB），`ueventd.rc`、`vendor_file_contexts`、`vendor_sepolicy.cil` 条目及 `vmlinux`/`Image` 中的 `max_brightness_clone`、`dynamic_fps` 符号均已就位。未改动公共内核路径，未运行 `check-board-off`。
  - 实机联编与刷入（国行 `OS4.0.2.0.XNKCNXM`、B 槽）：刷入前保留已核对哈希的 `hdr4k1` B 槽三分区备份，两条新 `genfscon sysfs` 经实机 `/system/bin/secilc` 联编全量分区策略返回 `0`。在 Recovery 完成 `VERMEER_DRY_RUN=1` 演练与 AnyKernel3 刷入，三个分区回读哈希与演练一致。约 28 s 启动至 `sys.boot_completed=1`（`Enforcing`，`boot_count=87`，`vold.has_compress=1`，`vendor.post_boot.parsed=1`，`vendor.mpctl.init.complete=1`，`vendor.all.modules.ready=1`，`lsmod` 24 项，核心显示/相机/充电服务均为 `running`，无新 tombstone，无 `KASAN`/`BUG:`/`Oops`/`panic`）。
  - 节点实测：`/dev/fastrpc-cdsp` 为 `0664 system system u:object_r:vendor_qdsp_device:s0`，`/dev/fastrpc-cdsp-secure` 为 `0644 system system u:object_r:vendor_xdsp_device:s0`，`/dev/mi_exception_log` 维持原厂 `0666 root root u:object_r:device:s0`；`/sys/class/mi_display/disp-DSI-0/dynamic_fps` 为 `0444 system system u:object_r:vendor_sysfs_displayfeature:s0`（读值 `120`，与 `disp_param` 中 `rate=120` 一致），`max_brightness_clone` 为 `u:object_r:vendor_sysfs_displayfeature:s0`（原厂 `init.target.rc` 设 `0664`，内核侧为只读，读值 `16383`）；无新增相关 `init` 错误或 AVC 拒绝（`mi_thermald` 对 `disp-DSI-0` 的 `search` 拒绝在 `selinuxfix3` 中已存在）。日常 60/90/120 Hz 切换、相机与待机功耗仍待使用回归。

## `25437d52b86b` · 恢复后置 4K/30 HDR10+ 录像的 P010 管线

`f17d64fe6061` 将 OS4.0.2.0.XNKCNXM 选择器中 4K HDR10+ 的 IPE1:p9 → memcpy:p6 链接从 UBWCTP10（12）改为 P010（22）。`95c121856a51` 移除 ODM 绑定，构建和回读仍处理覆盖层副本。原厂链接把压缩布局的内容复制到线性 P010 编码输入，影响录像成片。用户反馈预览正常，4K/30 HDR10+ 回放绿色花屏，1080p/30、1080p/60 正常。

本次 B 槽 `opencl1` 内核搭配临时 `opencl2` 库，实机核对相机提供服务映射的是原厂选择器，覆盖层已含修复版。临时只读绑定并重启相机提供服务后，核对 ODM 路径与覆盖层的 SHA-256 及进程映射的 inode 一致。恢复按原厂长度、摘要和 SELinux 标签校验的绑定。新增内核映像检查，`opencl2` 与 `initfix1` 两个旧内核均因缺少挂载路径被检出。

基于 `e07c6e1bf11f` 及本轮相机修改构建 `6.18.70-android17-6-4k-vermeer-hdr4k1` 调试版，沿用 `opencl2` 适配库。主机 403 项测试、关板 74 个对象、`verify-boot`、`verify-modules` 和 AnyKernel3 载荷回读通过。覆盖层中选择器与手机临时绑定版逐字节一致，和原厂文件仅在偏移 `0x965e8` 相差一字节。整包启动与新录视频回放尚待复测。

## 未提交 · 修复 OS4.0.2.0 `sys.boot_completed=1` 阶段 7 条 init 明确失败

- 实机只读核对（国行 `OS4.0.2.0.XNKCNXM`、B 槽、`6.18.70-android17-6-4k-vermeer-selinuxfix3`，`vermeer-boot-100..106.log`）确认 7 项来源与现状：
  - `/sys/devices/virtual/cvp/cvp/boot 1` `Out of memory` 已由 `922f57c23682` 修复：仅 `boot-100.log`（`mifsfix1`）复现，`boot-101.log` 至 `boot-106.log` 的 `early-boot` `init.qti.write.sh` 均返回 `0` 且 `sys.boot_completed=1` 阶段 `init.qcom.rc:559` 无失败记录。
  - 3 条 `memory.anno_writeback_*` `Permission denied` 来自 `system-init.rc` 第 159–164 行（小米 5.15 memcg v1 私有接口，ACK 6.18 不存在，cgroupfs 拒绝 `O_CREAT`）：在 `vendor/xiaomi/vermeer/scripts/overlay.py` 新增 `strip_anno_writeback()` 于打包 `hevc-init.rc` 时移除该块，不在公共 `mm/memcontrol*` 伪造节点。
  - `start miui-post-boot`（`service miui-post-boot not found`）来自原厂 `system_ext` 的 `/system_ext/etc/init/init.miui.ext.rc:362-363`（整机无对应服务定义）；`swapon_all /vendor/etc/fstab.default`（文件缺失）来自原厂 `/system_ext/etc/init/perfservice.rc:12-14`（原厂 `vendor.img` 无 `fstab.default`，实机 16 GiB LZ4 `zram0` 已由系统侧与 `/dev/block/loop48` 启用）：在 `overlay.py` 新增 SHA-256 与长度校验的 `fix_miui_ext_rc()` / `fix_perfservice_rc()`，在 `extract_rom.py` 新增 `cache_system_ext_rc()`，在 `images.mk` 补充依赖，并在 `drivers/platform/xiaomi/vermeer/mount.c` 扩展 `system_ext` 挂载钩子通过 `vermeer_bind_stock_file()`（校原文件大小、SHA-256 与 `u:object_r:system_file:s0` 标签）绑定。
  - `start vendor.diagcommd`（`/vendor/bin/diagcommd` 为 `u:object_r:vendor_file:s0` 且无域转换，`late_start` 与 `sys.boot_completed=1` 各失败一次）：原厂 `vendor_file_contexts` 与 `vendor_sepolicy.cil` 均未定义 `vendor_diag` 转换规则，且 `diagcommd` 仅经 DIAG 与 `/dev/smcinvoke` 暴露 `IDiagFuseService_secbootToolGetInfo`（当前 6.18 亦无 `/dev/diag`）。在 `overlay.py` 新增 `disable_diagcommd()`（校验原厂 `diagcommd.rc` SHA-256 且确认原厂策略无标签与转换后生成 `os402-diagcommd.rc`），并在 `mount.c` 的 `vermeer_route_b_binds` 绑定覆盖，不放宽 SELinux、不复制原厂二进制。
- 同步在 `verify_boot.py` 增补上述 4 类覆写校验，在 `test_rom_layout.py` 增补 3 组主机单元测试。
- 主机验证（基于 `3a8c93e08ca3` 工作树，含同目录未提交的 OpenCL 修改）：`git diff --check` 与 `make -f build.mk check-vermeer`（402 项通过，1 项跳过；182 项配置覆盖及 ACK 基线校验）通过；使用同版 OS4.0.2.0 输入（`USERDATA_FSCOMPRESS=1`、`rom-inputs` 符号链接含 `init.miui.ext.rc` 与 `perfservice.rc`）完成 `out/initfix1-debug-sukisu`（`6.18.70-android17-6-4k-vermeer-initfix1`，开启调试、启动日志、KASAN 与 SukiSU）全量构建、`verify-boot`、`verify-modules`（180 个 SELinux 标签、7 个 WLAN 模块 / 1103 项 CRC、22 个 EROFS 模块 / 3044 项 CRC）及覆盖层回读校验（32,772,096 字节，四份 `.rc` 属主、权限、标签与内容均符合预期）。本次未改动公共内核对象，未执行 `check-board-off`；随包 SukiSU 沿用 `--skip-ksu-symbol-check`；尚未刷机，待授权后实机复测 `sys.boot_completed=1` init 错误与 OpenCL 改动回归。

## `c0077794f5ed` · 修复 `opencl1` 切换录像时相机提供服务崩溃

OS4.0.2.0.XNKCNXM、B 槽、`6.18.70-android17-6-4k-vermeer-opencl1`，实机核对 OpenCL 适配库与构建哈希一致。四次切换录像均先由 CHIGPU 获取平台返回 -1001，随后 `InternalZSLYuv2Jpeg_com.qti.node.gpu1_cam0` 创建失败。CamX 在 `CNodeImpl::Destroy()` 清理未完成初始化的节点时对空互斥锁调用 `pthread_mutex_lock`，相机提供服务收到 SIGSEGV。

覆盖层的两个 CHI 适配库在 CPU 上处理请求，创建节点仍由它们加载的 `/vendor/lib64/com.qti.node.gpu.stock.so` 和 `/vendor/lib64/com.mi.node.gpu3rd.stock.so` 完成。`opencl2` 仅将这两个完整路径加入原有 MFSR 初始化例外，仍拒绝向缺失的 GPU 提交未识别的内核。临时只读绑定新版 OpenCL 库并重启相机提供服务后，用户确认预览正常，录像模式 `0xa2 / 0x8004` 已返回首帧，观察期内提供服务未再次退出。未录制或刷机，整包启动、录制文件和视频快照待验证。

沿用 `opencl1` 已核验的调试内核和 DDK 模块重新打包，`uname -r` 保持不变。对比两版 `boot.img`、`init_boot-sukisu.img` 的 SHA-256 均相同，EROFS 逐项比较只有 `lib64/libOpenCL.so` 改变。回读库的 SHA-256 为 `07461ab454956370d918dad24cdfce8557d164eca2ac756856e74c473483c9ba`，与实机临时验证版一致。独立源码 399 项测试通过。QEMU 加载回读库和模拟后端，三个例外与普通调用交替查询时，普通调用仍返回零平台、零设备。

## `c0077794f5ed` · Route-B 无 KGSL 时阻止 OpenCL 枚举伪 GPU

`3855de47ca1b` 为两份 ArcSoft MFSR 程序提供 CPU 处理，`2dddf0bca5e8` 恢复原厂分派锁和事件约定。`5e7192f4e466` 只对五个相机库拦截设备查询和按类型创建上下文。其他调用方、无法识别的调用方及平台查询仍可进入 `libCB.so`，由 `libgsl.so` 返回不执行计算的 Adreno 设备。

OS4.0.2.0 适配库在缺少 `/dev/kgsl-3d0` 时默认阻止平台、ICD 和设备枚举、扩展查询及两种上下文创建。仅为原厂 ODM 路径下的 MFSR 调用保留初始化，并拒绝把未识别的计算任务发给空跑后端。主机直接加载前后两版共享库，使用相同的模拟 `libCB.so`，平台和 GPU 数量从各 1 变为各 0，修复后枚举未加载后端。

以 `3a8c93e08ca3` 加本次 OpenCL 修改核验 OS4.0.2.0.XNKCNXM 的 `opencl1` 调试版。独立源码 `check-vermeer` 399 项、`verify-boot`、`verify-modules` 和 AnyKernel3 载荷回读通过。QEMU 使用主机兼容库和模拟后端加载 EROFS 中的 ARM64 产物，同一进程中普通调用、模拟原厂路径的 MFSR 调用、再次普通调用依次报告 0、1、0 个平台。AWB、去模糊和 RAW 降噪等调用方对初始化失败的处理，以及 MFSR 的实机加载路径和成片质量仍待复测。

## `f6624fda5271`、`8918ecde63eb` · D4 后 RSC 交接、PDC 镜像及恢复通知

对照 MiCode 5.15 `7fad87dc178d` 的 rpmh-rsc、qcom-pdc、soc_sleep_stats 与 timerfd。APPS 走单通道 genpd，硬件通道切换状态不能判定本次执行。按原厂顺序在 GIC 设置类型前写入 SPI 镜像并回读，失败时恢复原类型。调试版核对 DRV2 睡眠与唤醒两组的全部使能位，若缺失则阻止本次不完整交接并让原路径重写。增加 XO 命令状态边沿和 PDC 映射检查，不清状态位。

修改前的 Vermeer 6.18.70 v2 同轮日志中，46 个完整窗口 D4 增长 47，CX 在 noirq 关闭。MC0 保留最小值，三路 BCM 带宽为零。24 次 freqsync 只有频率行发生变化，AOSS 与 DDR 低功耗记录未变。原厂统计驱动通过 MSG RAM 读取这些记录，未发现独立启用请求。仍无法区分固件未发布和硬件未进入。按重试轮次配对后，46 条 system_server 实时时钟取消通知均发生在 genpd ON 之后，两种时钟偏移增量之差为零。35 次随后在同轮记录 timerfd 中止，另有一轮在首次恢复通知后约 406 微秒遇到 PSCI -EPERM，后续重试成功。保留原有闹钟和取消语义。新诊断尚待实机验证。

## `a0db5b01aea8`、`8918ecde63eb` · Kiwi 蓝牙共存、崩溃恢复与深睡窗口关联

对照小米 5.15 WLAN 源码 `2edfe76d2940` 和内核 `7fad87dc178d`。修改前 KiwiFast69 在蓝牙 NVM 下载期间处于 runtime M3 并进入 RDDM，恢复返回 -EBUSY 后连续 20 次 phy0 挂起返回 -EAGAIN。时间重叠尚不能确定固件断言原因。蓝牙初始化期间临时取得 WLAN 运行时引用，MHI 关闭后为非活动端点增加父桥供电和复位阶段诊断。仅在恢复终止且设备已安全关闭或隔离时跳过失效的 HDD 挂起与恢复操作。

同次日志中 35 个可配对窗口 D4 合计增加 36，AOSS 与 DDR LPM 计数未变。17 个同步间隔频点累计时间持续增长，未捕获新的 TCS 执行边沿。补丁仍待实机验证。

## `5a74972aaea5`、`14a111b548a0` · CPUSS 配置错误与原始计数分离

- 上轮 Vermeer 调试版 CPU0–7 及集群两类配置均返回 -EINVAL。核对 MiCode 5.15 `7fad87dc178d` 的 qcom_cpuss_sleep_stats、qcom_scm 和原厂 vendor_boot。配置经 SCM IO_READ，v1 C4/D4 位于独立的 APSS 序列器计数区。SCM 调用号和参数与 ACK 一致，映射后的错误码不能区分参数和地址错误。保留失败状态并单列只读计数，未写入配置、使能或复位寄存器。配置失败时的 MMIO 可访问性和增长仍待实机验证。

## `557daf888efc`、`8d0c75703947`、`7a6f4ecf9c01` · 区分统计发布、硬件执行和恢复通知

- 上轮日志有 21 次 freqsync 成功且频率行变化，四个 LPM 行和 AOSD、CXSD、DDR 均未增长。5.15 soc_sleep_stats 与 subsystem_sleep_stats 读取 MSG RAM，频率同步和投票查询分开。未发现主机额外启用深睡统计的指令，也无法从消费者代码确定 AOP 内部 DDR LPM 准入门限。增加两次同步之间的变化记录，不增加 QMP 请求。
- Vermeer APPS 使用单通道。按原厂 rpmh-rsc 的状态位核对同一命令，增加 genpd 恢复采样和 PDC 上级 IRQ 状态，未操作通道切换或清除完成位。
- 5.15 和 ACK 的 timerfd 均在恢复工作中检查时钟偏移。timekeeping 注入休眠时长会同时更新实时时钟与启动时钟对单调时钟的偏移。仅在调试版关联两种变化和待消费取消，保留原有 EPOLLIN、ECANCELED 和闹钟语义。

## 5f0b08ecbcb8、d9fc3001a7a6、64cb1708fe0c · ARC 来源、CPUSS 计数与 Kiwi 挂起窗口

对照 MiCode SM8550 5.15 `7fad87dc178d` 的 rpmhpd、clk-rpmh、soc_sleep_stats、subsystem_sleep_stats 和 qcom_cpuss_sleep_stats。无配对域的 EBI 可仅有活动请求。调试版扩展 ARC 最后写入者和 MX、EBI 引用，按原厂 v1 布局只读已启用的 CPUSS 计数，区分 DDR 同步前后变化的行。原厂主机驱动中未找到额外开启 AOSD、CXSD 统计的命令。

此前日志中出现 RX 排队和 DRV_ENABLE 应答后单次 L1SS 采样失败。快速挂起复用 WoW 后停 RX 的流程和限时 L1SS 复查，保留最终队列检查与失败回退。未改变 BCM 下限、时钟释放和 WoW 过滤策略。待实机验证。

## e7452e63373e · 三路 BCM 空闲归零与 MC0 保底

- 对照 MiCode 5.15 `7fad87dc178d` 的 `kalama.c`、`bcm-voter.c`。保活资源初始化后仅给 AMC 和 WAKE 补最低票。恢复 SN0、SH0、CN0 无请求时的睡眠归零，显式关闭 MC0 空闲撤票和 RPMh M3 自动撤票。四个参数的权限从 0655 修正为 0644。旧版拔线热复位记录见 `df6eddf78edb`，本轮尚未验证风险是否消除。
- 原厂 `soc_sleep_stats.c` 和 `subsystem_sleep_stats.c` 未见独立开启 DDR LPM、AOSD 或 CXSD 的指令。后者的 DDR ioctl 在 freqsync 后等 500 微秒。调试版恢复回读增加同等最短等待并重新验证布局。
- 上轮日志中 38 次恢复通知有 35 次晚于最后一次 flush。3 次 PSCI -EPERM 集中在最后一次 flush 前已激活 timerfd 的两个重试窗口。旧记录缺少失败调用的独立时间戳，新增每核最近一次失败起止计数用于核实先后，未改变 timerfd、闹钟或唤醒策略。

## 00868e17fe74、ea7ebad04cf3 · Kalama PDC 触发类型与深睡返回值

- 对照原厂 vendor_boot 的 APPS DRV2、CAM RSC、PDC 节点和 MiCode 5.15 `7fad87dc178d` 的 `drivers/soc/qcom/rpmh-rsc.c`、`drivers/irqchip/qcom-pdc.c`。APPS 仅有 channel@0，切换通道的握手位不适合作为其执行依据。保留 genpd 投票路径，改为统计忙、提交失败与电源域通知。补齐 PDC 第二段资源中按 GIC SPI 编号同步的触发类型，限定 Vermeer 原厂资源布局。
- 上次待机日志中，41 个包含完整入口和 system_server FD 293 通知的窗口有配对的 RSC 时间戳，其中 38 个窗口从 flush 到退出超过一秒。原有 canceled 标记不能区分恢复回调和普通校时。依照同版本 `fs/timerfd.c` 保留取消通知和闹钟，补充调用来源及激活时刻。另采集 PSCI 最深请求在 cpuidle 归一化前的返回值。硬件效果待实机验证。

## 未提交 · 修复 6.18 内核与覆盖层引入的核心 SELinux 拒绝

- 根因与修复（国行 `OS4.0.2.0.XNKCNXM`、B 槽、`6.18.70-android17-6-4k-vermeer-cvpfix1` 只读诊断及三轮实机迭代）：
  - `kernel` `dac_read_search` / `dac_override`（实机日志 128 对）：`drivers/base/firmware_loader/main.c` 在 `fw_path[]` 中添加了 `/odm/firmware`、`/vendor/firmware` 和 `/vendor/firmware_mnt/image`。`/vendor/firmware_mnt` 在 SELinux 载入（约 3.3 s）后的 4.76 s 以 `0550 system:system` 挂载，Enforcing 下 `u:r:kernel:s0` 无法访问且全部触发 `dac_read_search` / `dac_override`。
    - `selinuxfix1` 尝试移除全部三项路径后实机复测确认：`dac_read_search` / `dac_override`、`kdevtmpfs`、`hal_health_default` 与 `system_suspend` 均归零，但 `vermeer_probe_adreno_hw()`（于 `/vendor` 与 `/odm` 挂载后、SELinux 载入前执行）在 `adreno_load_fw()` 返回 `-2`，导致 `probe_adreno_hw ok=0` 与 `surfaceflinger` 崩溃循环。
    - `selinuxfix2` 仅保留 `"/vendor/firmware"` 后通过了 `adreno_load_fw()`（`a740_sqe.fw` 与 `gmu_gen70200.bin` 仅存在于 `/vendor/firmware`），但随后 `msm_gpu_hw_init()` 首次返回 `-22`（`-EINVAL`）、后续重试因 SELinux 拦截返回 `-2`；实机核对哈希确认 `/odm/firmware/a740_zap.{mdt,b02}` 与 `/vendor/firmware/a740_zap.{mdt,b02}` 不同（前者为 Vermeer 签名版本且还含 `a740_zap.mbn`）。
    - `selinuxfix3` 在 `#ifdef CONFIG_XIAOMI_VERMEER` 下保留 `"/odm/firmware"` 位于 `"/vendor/firmware"` 之前，仅移除 `"/vendor/firmware_mnt/image"`。
  - `kernel` `kdevtmpfs` 写 `/dev/snd` 与 `/`（实机日志 7 次与 58 次）：`arch/arm64/configs/vermeer/board.config` 启用了 ACK `gki_defconfig` 未开启的 `CONFIG_DEVTMPFS=y`，而 Android 使用 `ueventd` 管理的 `tmpfs` `/dev` 且不挂载 `devtmpfs`。已移除 `CONFIG_DEVTMPFS=y`。
  - `hal_health_default` 读 `sysfs` `type`（实机日志 97 次）与 `system_suspend` 18 个唤醒统计目录：`vendor_sepolicy.cil` 原厂规则沿用下游 5.15 路径，未覆盖主线 6.18 的 `/devices/platform/pmic-glink/pmic_glink.ucsi.0/power_supply/ucsi-source-psy-pmic_glink.ucsi.01`（应为 `vendor_sysfs_usb_supply`）以及 18 个未打标的 `wakeup` 目录（含 `vermeer-aod` 所在的 `ae94000.dsi.0/wakeup`）。已在 `vendor/xiaomi/vermeer/scripts/overlay.py` 的 `configure_os402()` 新增 `MAINLINE_SYSFS_GENFSCON`（1 条 `vendor_sysfs_usb_supply` 与 17 条精确 `sysfs_wakeup`，无通配符、无放宽域权限），并同步在 `verify_boot.py` 与 `test_rom_layout.py` 增加校验。
- 核实为原厂 ROM、`neverallow` 约束或待确认项（本次未放宽策略）：
  - `system_server` `find vendor.qti.qspmhal.IQspmhal/default` 与 `vendor_qti_poweroffalarm_app` `find vendor.qti.hardware.alarm.IAlarm/default`：ROM 仅提供 HIDL 服务（`vendor.qti.qspmhal@1.0-service` 在运行，`vendor.qti.hardware.alarm@1.0-service` 为 `disabled`），`vendor_service_contexts` 无对应 AIDL 条目；不能放行 `default_android_service`。
  - `system_server` 读 `vendor_default_prop`：`plat_sepolicy.cil` 的 `neverallow base_typeattr_243 vendor_default_prop` 禁止 `coredomain` 读取；`CameraOpt_Dispa` 等引用未标定的 `vendor.camera.*` / `persist.vendor.cameraopt.*`，且 `mount.c` 不覆写 `vendor_property_contexts`。本仓库覆写的 `vendor.display.enable_fb_scaling`（`vendor_displayfeature_prop`）与 `vendor.post_boot.parsed`（`vendor_mpctl_prop`）已有专用标签。
  - `mi_ric` 读 `default_prop`：`MI_RIC` 调用 `getprop ro.miui.region` 等未标定属性，`plat_sepolicy.cil` 的 `neverallow base_typeattr_241 default_prop` 禁止非 `coredomain` 读取。
  - `hal_camera_default` 读 `system_prop`：与 `cust_features.xml` `getattr` 同期出现，原厂仅授予 `exported_system_prop_33_0`，未全局放行 `system_prop_33_0`。
  - `cameraserver` `capability fowner`（本轮实机启动去重 364 次，原 `cvpfix1` 355 次）：`/system/etc/init/cameraserver.rc` 含小米 `Camera_MemoryEnhance` 添加的 `capabilities SYS_NICE FOWNER`，而 `plat_sepolicy.cil` / `userdebug_plat_sepolicy.cil` / `system_ext_sepolicy.cil` / `vendor_sepolicy.cil` 均未授权；ACK 公共 VFS 与 SELinux 路径未改动。未在定位确切系统调用前盲目授予 `fowner` 能力。
- 验证（最终 `selinuxfix3-debug-sukisu`）：
  - `make -f build.mk check-vermeer` 通过 390 项主机测试（1 项跳过）、182 项配置覆盖及 ACK 基线校验；`git diff --check` 通过。
  - 18 条 `genfscon sysfs` 经设备 `/system/bin/secilc -m -N -M true -G -c 33 -o /dev/null -f /dev/null` 联合实机策略编译返回 `0`（仅语法与合并校验，未做 `neverallow` 实机全量重编，因原厂分拆 CIL 联编存在既有 `base_typeattr` 冲突）。
  - 使用 `rom-hdr10p`、`USERDATA_FSCOMPRESS=1`、`VERMEER_DEBUG=1`、`VERMEER_BOOT_LOG=1`、`VERMEER_KASAN=1`、`VERMEER_DEBUG_SU=1` 完成 `out/selinuxfix3-debug-sukisu`（`6.18.70-android17-6-4k-vermeer-selinuxfix3`）全量构建；`.config` 确认 `# CONFIG_DEVTMPFS is not set`；`verify-boot`（177 个 SELinux 标签）、`verify-modules`（7 个 WLAN 模块 / 1100 项 CRC、22 个 EROFS 模块 / 3041 项 CRC）及 `check-board-off`（74 个公共对象）全部通过，随包 SukiSU 沿用 `--skip-ksu-symbol-check`。
  - 实机刷入与复测（国行 `OS4.0.2.0.XNKCNXM`、B 槽）：刷入前保留已核对哈希的 `cvpfix1` B 槽三分区备份，在 Recovery 完成 `VERMEER_DRY_RUN=1` 演练与刷入，三份分区回读哈希一致。约 20 s 启动至 `sys.boot_completed=1`（`Enforcing`，`boot_count=82`，`vold.has_compress=1`，`vendor.post_boot.parsed=1`，`vendor.mpctl.init.complete=1`，`vendor.all.modules.ready=1`，`surfaceflinger=running`，`lsmod` 24 项含 `kernelsu` 与厂商模块，`cvp-glink-apps-dsp` 与 `ipcliteglink-apps-dsp` 均绑定驱动，无新 tombstone）。启动日志（第 104 份）确认 `K70GPU: probe_adreno_hw ok=1 render=1`、`K70GPU: submit n=1 comm=surfaceflinger rc=0`、`K70AUD: aw88261` 双声道 `START_OK` 与 `card_state=1`、`VERMEER IPA: firmware authenticated`、`vendor.modprobe` 退出 `0`，无 `KASAN`、`BUG:`、`Oops` 或 `panic`。三个 `power_supply` 标签均正确（`ucsi-source-psy-pmic_glink.ucsi.01` 为 `vendor_sysfs_usb_supply`），`UNLABELED_WAKEUP_COUNT=0`。按 `audit` 序列去重后的实时 AVC 统计：`kernel` `dac_read_search` / `dac_override` 均为 `0`、`kdevtmpfs` 写 `/` 与 `/dev/snd` 均为 `0`、`hal_health_default` 为 `0`、`system_suspend` 为 `0`；保留 `/odm/firmware` 与 `/vendor/firmware` 后仍存在少量非致命回退探测拒绝（`vendor_file` `open` `5` 次、`vendor_firmware_file` `firmware_load` `8` 次、`vendor_configs_file` `firmware_load` `1` 次、`mnt_vendor_file` `search` `1` 次）；原厂/`neverallow` 及待确认项保持原状（`cameraserver` `fowner` `364`、`system_server` `IQspmhal/default` `84` 与 `vendor_default_prop` `47`、`mi_ric` `default_prop` `32`、`vendor_qti_poweroffalarm_app` `IAlarm/default` `9`、`hal_camera_default` `system_prop` `9`）。实际相机拍照录像、音频外放、Wi-Fi/蓝牙、AOD 与待机功耗仍待日常使用回归。

## 未提交 · 修复 msm_cvp ARP 映射 `-ENOMEM` 与 EVA 初始化误报

- 根因（引入自 `2f975a9cfc36`）：`drivers/iommu/arm/arm-smmu/arm-smmu-qcom.c` 将安全 SMMU 页表池的同步预分配 `K70_SEC_PT_INIT_PAGES` 降至 `2` 并延迟 15 秒才开始后台预热。`arm_smmu_init_domain_context()` 紧随其后执行 `alloc_io_pgtable_ops()` 立即消耗 1 页 PGD，每池仅剩 1 页空闲。`cvp_sec_nonpixel`（`qcom,iommu-vmid = <0x0b>`）经 `EVA_KMD_SESSION_CONTROL`（`0x10001044`）调用 `cvp_allocate_arp_bufs(0x300000)`，再由 `dma_buf_map_attachment()` 进入 `iommu_map_sg(..., GFP_ATOMIC)`；`qcom,system` 单块上限 1 MiB 需按 4 KiB L3 映射且 3 MiB 必跨至少两个 2 MiB L2 表项，至少需要 3 页（3 级 LPAE）或 4 页（4 级 LPAE）表页（甚至任意 4 KiB 映射至少需要 2–3 页）。原子上下文无法阻塞补页，`k70_sec_pt_alloc()` 返回空指针，触发 `Failed to map table -12`、`Failed to allocate ARP memory`、`Failed to set ARP buffers` 和 `cvp_ioctl` `-12`。实机 `mifsfix1` 启动日志（第 100 份）在 5.404 秒记录 `cvp_secure_nonpixel_cb`（`cb=26`、`vmid=0xb`）为 `prealloc=2/64`，并在 12.661–12.855 秒连续 4 次报 `K70SMMU-VMID: pool empty for vmid=0xb gfp=0x820`，22.973 秒 init 写 `/sys/devices/virtual/cvp/cvp/boot 1` 报 `Out of memory`。
- 修复：
  - `drivers/iommu/arm/arm-smmu/arm-smmu-qcom.c`：将 `K70_SEC_PT_INIT_PAGES` 从 `2` 提升至 `8`（6 个安全域共 48 次串行 `MP_ASSIGN`，实机中 `smmu_sde_sec_cb` 注册两次共占 7/8 槽位；PGD 后每池剩 7 页空闲，可覆盖 4 级 LPAE 映射 3 MiB ARP 及后续初始缓冲）；新增 `free_count` 与 `K70_SEC_PT_LOW_WATERMARK = 6`，当任意池空闲低于水位且总页数未达上限、未处于 1 秒 TZ 错误退避（`k70_sec_pt_refill_backoff`）时立即通过 `mod_delayed_work(..., 0)` 提前唤醒单一串行补页工作项，并在 `k70_sec_pt_refill_workfn()` 中优先补充低水位池，保留空闲池 15 秒延迟预热及 20 ms 串行步进节奏。
  - `vendor/xiaomi/vermeer/modules/media/eva/msm/eva/msm_cvp_buf.c`：修复 `cvp_allocate_arp_bufs()` 失败路径泄漏 `buf` 与 `buf->smem` 的问题；`cvp_release_arp_buffers()` 在 `inst->persistbufs.list` 为空时跳过发送 `session_release_buffers`，避免从未成功设置 persist 缓冲的会话关闭时报 `HFI release persist buf err 0x80000003`。
  - `vendor/xiaomi/vermeer/modules/media/eva/msm/eva/cvp.c`：`boot_store()` 在 `msm_cvp_auto_pil` 为 `false` 时提前返回 `count`（保持 `booted = 0`），不再把预期跳过开机 PIL 的行为转换成 `-ENOMEM` 导致 init 报 `write /sys/devices/virtual/cvp/cvp/boot 1` `Out of memory`。未改动 `__boot_firmware()` 中非致命的 GDSC 轮询告警 `fail to power off CORE during resume` 及 `cvp_smem.c` 的日志格式（`%pK` 与未命名 `dma_buf`）。
- 验证：
  - 基于 `50203bbf1fab`，`make -f build.mk check-vermeer`（383 项测试通过，1 项因缺少 `qemu-aarch64` 跳过；183 项配置覆盖及 ACK 基线校验通过）和 `git diff --check` 通过。
  - `check-board-off` 通过（74 个公共对象），另行以关闭 `XIAOMI_VERMEER` 的配置补编 `drivers/iommu/arm/arm-smmu/arm-smmu-qcom.o` 通过且无 `vermeer_` 符号引用。
  - 使用与运行中 `mifsfix1` 一致的国行 `OS4.0.2.0.XNKCNXM` 输入（`USERDATA_FSCOMPRESS=1`、`rom-hdr10p`）重打并校验 `out/cvpfix1-debug-sukisu`（`6.18.70-android17-6-4k-vermeer-cvpfix1`，`VERMEER_DEBUG=1`、`VERMEER_BOOT_LOG=1`、`VERMEER_KASAN=1`、`VERMEER_DEBUG_SU=1`）；`verify-boot` 与 `verify-modules` 通过（177 个 SELinux 标签、7 个 WLAN 模块 / 1099 项 CRC、22 个 EROFS 模块 / 3040 项 CRC），随包 SukiSU 沿用 `--skip-ksu-symbol-check`。
  - 实机验证（国行 `OS4.0.2.0.XNKCNXM`、B 槽）：先完整备份 `boot_b`、`vendor_boot_b`、`init_boot_b` 并核对 SHA-256，在 Recovery 完成 `VERMEER_DRY_RUN=1` 演练与 `AnyKernel3-vermeer-debug-sukisu.zip` 刷入，三份分区回读哈希一致。启动后 `vold.has_compress=1` 及全部 4 处覆写挂载保留，22 个厂商模块与 `kernelsu` 已加载，`cvp-glink-apps-dsp` 与 `ipcliteglink-apps-dsp` 均已绑定驱动；第 101 份启动日志确认 7 个安全 SMMU 池均为 `prealloc=8/64 serial-refill=20ms@15000ms`，`init.qti.write.sh /sys/devices/virtual/cvp/cvp/boot 1` 以状态 `0` 退出，未再出现 `K70SMMU-VMID: pool empty`、`Failed to map table -12`、`Failed to allocate ARP memory`、`Failed to set ARP buffers`、`cvp_ioctl` `-12`、`HFI release persist buf err 0x80000003` 或 init `Out of memory`。启动期间 4 个 `vendor.qti.medi` EVA 会话（`EVA.FIRMWARE.3.1-13_XM`）均完成创建、关闭与电源折叠。相机、视频录制及人脸安全预览的长期业务回归待日常使用观察；`soc:qcom,smmu_sde_sec_cb` 重复注册占 2 个槽位（总 7/8）的现象留作后续关注。

## N11 AOD 休眠定时冻结与唤醒光感丢样修复（aodfix12）

- 国行 OS4.0.2.0.XNKCNXM、B 槽、`6.18.70-android17-6-4k-vermeer-n11line2` 室内亮处实机只读采样（基于工作区已暂存的 `n11line2` 改动）复现“遮挡有时熄屏、有时只降亮度，长遮挡移开后恢复延迟”，确认三项叠加根因：
  - `vermeer-aod` 仅通过 `ALooper_pollOnce()` 等待遮挡（500/800 ms）、解除遮挡（350 ms）、窗口（250 ms）和重试（250 ms）定时，不持有唤醒源。一次近距事件到期前 29 ms 进入 `s2idle` 并休眠约 11.4 s，面板持续亮着直到 `smp2p-adsp` 唤醒后才补发关屏并随即恢复；另两次遮挡与一次长遮挡移开仅因 `qcom_rx_wakelock` 或同步耗时恰好拖住休眠才未冻结。
  - `s2idle` 期间 `TCS3720ALSPRX Ambient Light Sensor Wakeup` 丢弃中间采样（重叠窗口仅 80 条），三段室内遮挡均跳过中间亮度台阶导致 `check_fall()` 漏判；同期 `TCS3720ALSPRX Ambient Light Sensor Non-wakeup` 保留完整 1000 条 20–25 ms FIFO 序列（80/80 覆盖唤醒样本），且移开时比唤醒型光感早约 201 ms 出现回升。
  - 虚拟 `proximity` 在两次长遮挡移开后仍停留在近距状态（其中一次维持约 198 s 才报远），导致后续遮挡不再发出新的按变化近距事件。
- 修复：
  - `drivers/gpu/drm/panel/panel-xiaomi-vermeer-n11.c` 注册 `vermeer-aod` 唤醒源，`doze_brightness` 新增 `hold <session> <ms>`（校验当前奇数会话，上限 1500 ms，`0` 或退出 AOD 会话时立即 `__pm_relax()`）。
  - `vendor/xiaomi/vermeer/hal/display/aod.c` 保留唤醒型光感用于触发 `smp2p-adsp` 唤醒，同时订阅非唤醒型光感（独立 `light_queue`，缺少或与唤醒句柄相同时不重复注册，非唤醒队列可用时忽略唤醒队列光感样本，每次先排空非唤醒光感再处理距离事件）。仅在存在遮挡/解除遮挡/重试或码值变化不少于 256 的大跨度亮度窗口定时时按需申请受限唤醒源，稳态室内闪烁不持有唤醒锁。
- 同步更新 `vendor/xiaomi/vermeer/README.zh-CN.md` 和 `vendor/xiaomi/vermeer/scripts/test_n11_doze.{c,py}`（补入 `n11_hold_locked`、`hold_ms`、`subscribe_nonwake_light` 去重回退以及三段实机室内非唤醒光感遮挡回放）。
- 验证：基于 `64fb77fd943c`（与当前 `HEAD` 树哈希一致）与已暂存的 `n11line2` 改动，使用国行 OS4.0.2.0.XNKCNXM 构建 `out/aodfix12-debug-sukisu`（`6.18.70-android17-6-4k-vermeer-aodfix12`，开启调试、启动日志、KASAN 与 SukiSU）。`make -f build.mk check-vermeer` 通过 377 项单测（缺少 `qemu-aarch64` 跳过 1 项）、183 项配置覆盖和 ACK 基线校验；`git diff --check` 与 `git diff --cached --check` 通过；`verify-boot`、`verify-modules`（177 个 SELinux 标签、7 个 WLAN 模块 / 1099 项 CRC、22 个 EROFS 模块 / 3040 项 CRC）及 AnyKernel3 独立回读校验通过（确认含 `n11line2` 链路参数与 `vermeer-aod`）。未执行 `check-board-off`（本次未改动公共内核对象）。随包 SukiSU 沿用 `--skip-ksu-symbol-check`。
- 实机刷入与核验：备份 B 槽旧三分区并核对哈希后，经授权在 TWRP 执行 `VERMEER_DRY_RUN=1` 演练与整包刷入，三份分区独立回读匹配。36 s 启动进入 Android（B 槽，`Enforcing`，`kernelsu` 与厂商模块已加载，`/vendor/vm-system/vermeer-aod` 哈希与产物一致，`vermeer-aod` 唤醒源已注册）。后续只读采样显示 `errors=0`、`aod_resumes=33`、`vermeer-aod` 唤醒源计数 `active=9 event=12 max_time_ms=974`，观察到 3 轮 `cover 2->3` 关屏及 `cover 3->1/2` 恢复成功。待机耗电与无 `DaemonSensorPolicy` 时的非唤醒光感 FIFO 行为仍待长期观察。

## `e42ec6cd746d` · AOP 恢复同步及睡眠序列取证

- 对照 MiCode 5.15 `7fad87dc178d` 的 `soc_sleep_stats.c`。原有待机采样只查 DRV 投票，DDR freqsync 依赖手动读取 debugfs。保留同步前被动读数，增加恢复后有间隔的同步、表布局复核和独立计数回读。
- 按同版本 `rpmh-rsc.c` 的 v3 偏移只读通道完成位。补充各次重试的 PSCI 记录、按 CPU 独立统计及 SPMI 级联解析。通过现有 timerfd 和唤醒源跟踪点关联激活来源。未改 PCIe 时钟交接、Wi-Fi 唤醒、定时器或 BCM 投票策略。硬件执行与统计刷新待新实机日志核实。

## `169080a781c6` · N11 画面更新时的横向白条

- 外拍视频约 1.93 至 2.50 秒可见一条夹杂彩色噪点的横向亮带，间歇穿过 USB 图标。用户说明其他场景也会出现。缺少同一时刻的合成画面、TE 波形和 DPU 追踪，无法据此断定故障位置。`76c70bcc06dc` 减少 AOD 调光指令，`47879b66db1c` 对可见 AOD 补充整帧完成等待，两者都没有改变传输开始前的行计数周期。
- OS4.0.2.0.XNKCNXM 的 `msm_drm.ko` 在 `_sde_encoder_phys_cmd_pingpong_config` 中设置高度 `0xfff0`，`sde_hw_intf_setup_te_config` 将其写到偏移 `0x28c`。ACK 按两倍垂直总行数配置。N11 的 19.2 MHz 时钟、3236 行和 120 Hz 得到每行 49 个时钟周期，6472 行只需 16.517 毫秒。若面板已转到 60 Hz 而 DPU 仍按 120 Hz 计时，内部计数可能先于下一次 TE 触发读指针中断。
- `n11line1` 在 Vermeer 上为启用的 N11 面板设定 25 毫秒的最短回绕周期，覆盖 DSI0 命令模式启用、切换刷新率和运行时恢复。按实际行分频向上取整，120、90、60 Hz 分别使用 9796、7385、6472 行。原厂高度在 120 Hz 下约合 167 毫秒，超过本内核约 41 毫秒的帧完成超时。选用三个原生帧周期，保留丢失 TE 后的硬件回退和原有超时处理。
- 从 `6316df1a59a4` 单独提取源码并应用本次显示改动，排除工作区其他未提交修改。使用国行 OS4.0.2.0.XNKCNXM 构建 `6.18.70-android17-6-4k-vermeer-n11line1` 调试版，开启启动日志、KASAN 和 SukiSU。预编译时并发生成 BTF 发生内存不足，错开任务后完整构建通过，保留 BTF。工作区和隔离源码的 `check-vermeer` 各运行 369 项，缺少 qemu-aarch64 各跳过 1 项帧历史并发测试。`check-board-off` 通过 73 个对象，`verify-boot`、`verify-modules` 和 AnyKernel3 载荷回读通过。预编译 SukiSU 有 66 个导入符号不在导出表中，无符号 CRC 记录。亮屏切换、息屏更新、指纹、功耗及模块加载未逐项验证。
- 用户反馈实机暂未复现白条。该现象间歇出现，目前只能判断可能修复，仍需持续观察。

## `616fc72c23d7` · Kalama CPUCP 与 DCVS

- 原厂 bwmon4/5 与主线 ICC BWMON 使用同一平台驱动名，实验包两处原厂设备未绑定。将原厂名称改为 `qcom-dcvs-bwmon`，保留 DT 互斥。仅在探测成功后向定时回调发布节点，失败时注销投票者。调试版增加 PCIe AUX、PHY RCHNG 消费者余额和 GCC 边界读数，扩展 MC4、SH5 的睡眠与唤醒命令采样，区分有效状态变化与缺失证据。保留原有 BCM 下限和唤醒策略。

- 基于 `446a7ff81552` 和 ACK 6.18.70 压缩基线 `5286e61c8c8e`。驱动来自 [MiCode 5.15](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/tree/7fad87dc178d09489b74a714e4a525d56f546855)，参照 `android_kernel_618_for_sm8550/kernel-6.18/k618_cpucp_scmi.py`。直接使用 ACK 的 `protocols.h`，按 6.18 邮箱限制申请接收缓冲，校验响应长度。内建客户端晚于协议注册，PMU 等待 LLCC PMU，memlat 等待最后一个 monitor。保留 8×9 字节 SET_PMU_MAP。移除依赖原厂用户空间解除的开机最高频请求。
- OS4.0.2.0.XNKCNXM 的八份 vendor_boot DTB 都使用 RIMPS 通道 0、15 个主机采样 monitor 和 DRV2 channel 0 的一个 FAST_PATH_TCS。两份 Kalama v1 使用不同频率映射，按 ABL 的 `qcom,msm-id` 选择。没有给 monitor 额外加 `qcom,cpucp-enabled`。主线两个监控器占用 0x24091000 和 0x240b6400，原厂驱动按整对节点互斥切换。Metis 已有独立 ICC 消费者。沿用 `bcm-voter-vermeer.c` 和 `board.config` 的睡眠下限。
- 同一 OTA 的 `aop.img`（SHA-256 `2d58ed07bcafa5795ca507bd45d0e6b27f66e21e4217be1754ef69673b8f2230`）在 0x1bea4 和 0x1c2a4 有两套 32 项 BCM 记录。按 24 字节 entry 和各表前的 8 字节 aux 数组解析，MC0/MC4 地址分别为 0x50000/0x50060，aux 为 `40 16 40 00 10 00 00 00`。SH0/SH5 分别为 0x50004/0x50064，aux 为 `40 16 40 00 40 00 01 00`。静态表中 unit 均为 4200000，width 分别为 16 和 64，VCD 分别为 0 和 1。运行时使用 cmd-db，未将静态地址写入投票代码。
- 快速模式由父 RSC 校验槽位，排除在普通 TCS 位图外，轮询完成状态，不分配额外 IRQ。MC4/SH5 的活动请求使用快速槽，原厂睡眠和唤醒初始化值通过普通 RPMh 缓存分别投 0 和 1。未修改 `rpmh_write_batch()` 或 MC0/SH0 聚合。额外睡眠和唤醒命令的容量及驻留效果仍需实机核对。
- 主机验证使用同一 OTA。默认调试版 `out/dcvs70` 构建 `6.18.70-android17-6-4k-vermeer-v2` 和 SukiSU AnyKernel3，`verify-boot`、`verify-modules`、8 份 ROM 布局板级 DTB 与压缩载荷回读通过。普通版 `out/dcvs70-opt` 同时启用原厂 BWMON 与快速通道并链接 Image，未打包。`check-vermeer` 通过 354 项测试，`check-board-off` 编译 73 个对象。独立审计随附 SukiSU 模块的 260 个导入，66 个不在导出表中，System.map 可找到同名符号，无模块 CRC 记录。该轮仅做主机验证。
- 后续诊断包在同一 ROM 实测确认两个原厂 BWMON 和快速通道驱动绑定。保留的 51 轮挂起中 AOSD、CXSD 和 DDR 低功耗计数均为零，深睡与功耗问题仍待定位。同步到 `6316df1a59a4` 后沿用该包的 SoC 配置，将原厂 BWMON 和 FAST_PATH_TCS 设为默认，未重新构建。

## 未提交 · mifs4 实机重建压缩 /data、Android 验证与 TWRP GC 写入误拦修复（mifs5 待刷）

- 实机 B 槽在 `6.18.70-android17-6-4k-vermeer-mifs4`、国行 `OS4.0.2.0.XNKCNXM` 与 TWRP `3.7.1_12-RedmiK70_v9.0_A15` 上核对三份启动分区哈希及暂存工具摘要后，确认 `mifs4` 的 `vermeer_twrp_encrypted_write()` 在 TWRP 读写挂载旧 `/data` 时拦截了 `sda29` 写入：TWRP 以 `discard` 挂载发出的 `REQ_OP_DISCARD` 仅记录 `Issue discard(...) failed, ret: -5`（未停止检查点）；但 `f2fs_gc` 迁移已加密文件块时按 `fs/f2fs/data.c` 设置 `bi_skip_dm_default_key` 且不带 `bio_crypt_ctx`（直接搬运密文），被误拦后返回 `-EIO`，触发 `STOP_CP_REASON_WRITE_FAIL`（`reason: 3`），导致 `/data/local/tmp` 不可写。
- 使用 `tmpfs`（`/dev` 临时目录）作为 `TMPDIR` 执行未修改的 `vermeer-fscompress.sh rebuild-userdata-b` 通过：先正常卸载 `/data`，原卷（`0x1499`）通过 `check_userdata offline` 与 `fsck.f2fs --dry-run`；以完整 `dm-default-key`（`wrappedkey_v0`、4096 字节扇区）和 `make_f2fs -t 0` 重建为 `0x3499`（含 `compression`）；在重建后的加密映射卷上以 `type=mifs`、`inlinecrypt,nodiscard,gc_merge` 挂载并写入 4 MiB `chattr +c` 测试文件，节省 `768` 块，重挂载 SHA-256 一致，清理并再次通过 `check_userdata created` 与 `fsck.f2fs --dry-run`。建卷及测试期间无新增拦截或检查点停止事件，`/metadata/vold/metadata_encryption` 完好保留。
- 重启进入 Android（B 槽，`boot_count=3`，槽位已标记成功，无 OTA 合并，`Enforcing`，`RUNNING_UNLOCKED`，`vold.has_compress=1`）。三份 B 槽分区哈希与 `mifs4` 清单一致。`vold` 以 `type=mifs` 成功挂载 `/data`（重建后首次 91 ms、当前启动 164 ms），`atgc_enabled=0`，挂载参数含 `gc_merge,discard,inlinecrypt,compress_algorithm=lz4,compress_log_size=2,compress_mode=fs`，卷特性含 `compression`。`dmctl` 确认 `default-key`、`allow_discards`、`sector_size:4096`、`iv_large_sectors`、`wrappedkey_v0`。在 `/data/local/tmp` 新建 `chattr +c` 测试目录与 4 MiB 文件，确认同时带 `c` 和 `E` 标志，`compr_written_block` 增加 256、`compr_saved_block` 增加 768、`compr_new_inode` 增加 2，清缓存回读 SHA-256 一致后清理；`/data/system_de/0` 与 `/data/system_ce/0` 均带 `E` 标志且抽样文件可读；`ksuinit` 已加载 `kernelsu.ko` 并存在 `/data/adb/ksud`。
- 修复 `drivers/platform/xiaomi/vermeer/storage.c` 中的 `vermeer_twrp_encrypted_write()`：先要求 `REQ_OP_WRITE` 及 4 KiB 对齐，无 `bio_crypt_ctx` 时仅放行 `bio_should_skip_dm_default_key()` 为真的内核 F2FS GC 密文迁移写（仍拦截无上下文的原始写入、`REQ_OP_DISCARD`、未对齐写入、异常空密钥上下文和整盘写入）；同步在 `vendor/xiaomi/vermeer/scripts/test_recovery_misc.sh` 补充覆盖用例，并更新板级说明。
- `make -f build.mk check-vermeer` 通过 368 项单测（1 项跳过）及全部板级契约，`git diff --check` 通过。使用同版 ROM 构建 `6.18.70-android17-6-4k-vermeer-mifs5` 调试版 + SukiSU（`out/mifs5-debug-sukisu`，`USERDATA_FSCOMPRESS=1`、`ALLOW_USERDATA_FORMAT=0`），`verify-boot`（175 个 SELinux 标签）、`verify-modules`（7 个 WLAN 模块 / 1099 项 CRC、22 个 EROFS 模块 / 3040 项 CRC）及 `check-board-off`（73 个公共对象）全部通过。
- 实机 B 槽安装 `mifs5` 前，已将 `mifs4` 的 B 槽三份启动分区完整备份到本机备份目录并核对 `recovery_b` 与已验证的 TWRP 一致；主机演练与 TWRP `VERMEER_DRY_RUN=1` 输出的三份镜像哈希完全一致，刷入后独立回读匹配，未切槽、未清除 `/data`、未修改 Recovery 或 `/metadata`。
- 在 `mifs5` TWRP 中确认 `Vermeer: TWRP verified, wrapped userdata writes only`、`/data`（`dm-9`）带 `compression` 与原生块加密正常挂载；`/data/local/tmp` 写入 4 MiB `chattr +c` 文件（`--------cE----------`）节省 `768` 块，清缓存回读 SHA-256 一致，清理后无 `Stopped filesystem` 或 `blocked protected` 日志。本次短时 TWRP 会话未触发 `f2fs_gc`，该路径实机表现仍待后续在重度占用的加密卷上观察。
- 重启进入 `mifs5` Android（B 槽，`boot_count=4`，槽位已标记成功，无 OTA 合并，`Enforcing`，`vold.has_compress=1`），三份 B 槽分区哈希与清单一致，`ksuinit` 已加载 `kernelsu.ko`，`vermeer-boot-31.log` 记录 `vold` 以 `type=mifs` 挂载 `/data` 成功（81 ms），`dm-61` 特性含 `compression`，挂载含 `gc_merge,discard,inlinecrypt,compress_algorithm=lz4,compress_log_size=2,compress_mode=fs`，`atgc_enabled=0`，`dmctl` 确认 `wrappedkey_v0` 与 4096 字节扇区，`/data/system_de/0` 抽样文件可读；验收时设备停在锁屏（`RUNNING_LOCKED`），CE 目录解锁读取与 Android 下的 `mifs5` 压缩写入待解锁后确认。小米专有 MIFS 算法仍未恢复。

## 未提交 · mifs3 新卷压缩请求与 B 槽验证

- 基于 `446a7ff81552` 和本地 mifs2 策略，新增拆分 DDK 的 `USERDATA_FSCOMPRESS=1` 选项。默认关闭。启用时仅向第二阶段两条 `/data` 的 Android 标志追加 `fscompress`。保留挂载顺序、加密策略、配额、检查点和格式化保护。`verify-boot` 回读检查，拒绝开关与镜像不符的组合。测试内的独立 Make 调用不再继承外层包型及 ROM 参数。
- 国行 `OS4.0.2.0.XNKCNXM`、`mifs1` 的 `vold.has_compress=0`。在主机上使用原厂 `make_f2fs` 1.16.0 按 Android 参数对照建卷，特性值分别为 `0x1499` 和带压缩的 `0x3499`。UML 使用板级 mifs 代码，模拟设备树匹配和软件加密回退。在离线转换的副本和新建的压缩卷上通过 mifs 挂载、无密钥拒读、加载测试密钥、F2FS 备用入口和重挂载检查，原厂 fsck 未改变工作副本。
- 用同版 ROM 构建 `6.18.70-android17-6-4k-vermeer-mifs3` 调试版，启用启动日志、KASAN、SukiSU 和 `USERDATA_FSCOMPRESS=1`，保持 `ALLOW_USERDATA_FORMAT=0`。请求配置和生效配置与 mifs2 均只差版本号。默认和指定模式的 `check-vermeer` 各通过 368 项测试及板级检查。`verify-boot`、`verify-modules` 通过，含 175 个 SELinux 标签、22 个模块和 3040 项 CRC。SukiSU 沿用预编译模块，构建时跳过独立符号检查。
- 实机 B 槽安装前分别核对三份启动分区备份和设备哈希。AnyKernel3 在主机和 TWRP 中试生成的三份镜像哈希一致，安装后回读一致。无切槽。Android 启动计数从 1223 到 1224，B 槽已标记成功，用户 0 解锁，KernelSU 模块已加载，SELinux 为 Enforcing。设备加密与凭据加密目录抽样文件可重复读取，未做全量文件比较。
- 此次实机 `vold` 使用 `type=mifs` 挂载映射后的 `/data` 成功，耗时 131 ms。挂载报告 F2FS、`gc_merge,discard,inlinecrypt`，`atgc_enabled=0` 符合 mifs 条目。两挂载点失败计数均为零。映射报告 `default-key`、`wrappedkey_v0` 和 4096 字节扇区，fscrypt 报告原生块加密。`vold.has_compress=1`，现有用户卷没有 `compression`。
- 在实机独立挂载命名空间中使用 128 MiB 临时内存镜像，按 mifs 挂载并验证 LZ4。4 MiB 重复测试内容写入 256 块、节省 768 块。初次卸载时系统自动解除 loop 关联，重新关联后只读重挂载及 SHA-256 校验通过，临时卷已清理。该测试不覆盖真实用户卷的硬件加密与压缩组合。
- 当前 B 槽 TWRP 3.7.1_12 RedmiK70 v9.0 A15 的独立 fstab 没有 `fscompress`，程序中有忽略该标志的提示。Recovery 启动日志显示对 userdata 的写入被内核保护拦截。未尝试格式化、清除用户数据或修改 Recovery。

## 未提交 · F2FS 压缩离线副本验证

- 在 `446a7ff81552` 与本地 mifs 改动上对照 ACK 6.18.70。此前只读核对的国行 `OS4.0.2.0.XNKCNXM`、槽 b、`6.18.70-android17-6-4k-vermeer-mifs1` 映射卷两份超级块一致，特性为 `0x1499`。原厂 `fsck.f2fs` 1.16.0 在 QEMU 下对合成卷执行 `-O compression` 返回成功，但整卷哈希未变。
- 新增主机离线演练脚本。原件只读，校验摘要与检查点，仅向新副本添加两处压缩位。原厂和主机版 1.16.0 检查器生成的候选副本完全一致。另一个经 `sload.f2fs` 写入的镜像包含同版本的两个检查点，按预期拒绝。
- 在 512 MiB 合成卷上使用本树 F2FS 和 UML 内核验证。UML 单独使用 ACK 的 `lib/kobject_uevent.c`，避免板级休眠跟踪符号依赖。使用临时测试密钥和 fscrypt v2，`inlinecrypt` 走 `blk-crypto-fallback`。加载密钥前，三个加密文件均拒绝读取。加载后旧文件、硬链接和新文件重挂载读回的 SHA-256 均匹配。加密和普通目录各写入一个 4 MiB 重复内容文件，单文件均报告节省 768 个 4 KiB 块。原厂全量检查未改变工作副本。
- `make -f build.mk check-vermeer` 通过 366 项单测和板级检查，含 12 项离线工具测试。未改变内核、启动流程、挂载策略或实机数据。没有测试真实备份恢复、硬件封装密钥、Android 用户解锁及实机启动。

## 未提交 · mifs2 按原厂条目恢复 /data 垃圾回收和 discard 策略

- `mifs1` 实机确认 `vold` 能以 `mifs` 挂载，但第二阶段两条记录共用了基础覆盖层的 `nodiscard`，也没有请求 `gc_merge`。`overlay.py` 现在从配套 vendor 的 fstab 分别读取每条记录的 discard、GC 合并和 ATGC 开关，拒绝重复或冲突的设置。保留板级其余挂载选项和原有加密、检查点、配额及格式化保护。
- 国行 `OS4.0.2.0.XNKCNXM` 的 `f2fs` 请求 `discard,gc_merge,atgc`，`mifs` 请求 `discard,gc_merge`。没有修改首阶段挂载表生成规则、F2FS 驱动或压缩特性。
- `check-vermeer` 共 354 项单测，353 项通过，图形并发测试因缺少 `qemu-aarch64` 跳过。板级契约和 `check-board-off`（73 个公共对象）通过。用新版策略检查 `mifs1` 覆盖层时，校验器按预期拒绝旧的 `/data` 选项。
- 用同版 ROM 在 `out/mifs2-debug-sukisu` 构建 `6.18.70-android17-6-4k-vermeer-mifs2`，启用调试、启动日志、运行时 KASAN 和 SukiSU。与 `mifs1` 相比，内核配置仅版本号不同。回读 AnyKernel3 包，两份首阶段 fstab 均未变化，第二阶段 fstab 仅 `/data` 两条记录的第四列变化。`verify-boot` 和 `verify-modules` 通过（175 个 SELinux 标签、22 个模块、3040 项 CRC）。未刷机，实际挂载选项、映射设备 discard 支持、解密及 SukiSU 加载仍待实机验证。

## 未提交 · 恢复 Vermeer 的 mifs 挂载兼容入口

- 在 `446a7ff81552` 上对照国行 `OS4.0.2.0.XNKCNXM`。原厂 vendor_boot 和 vendor 的 fstab 对 `/metadata`、`/data` 都按 `f2fs`、`mifs` 排序。`801ece2b6ac4` 引入的基础覆盖层只列了一条 F2FS `/data`。`a1a9163121c5` 的策略合并只处理 F2FS，`fe2b7ca8c096` 保留原厂首阶段布局。仓库历史中未找到独立 MIFS 驱动。
- 新增板级 `mifs` 名称，在内置 F2FS 注册后按 `xiaomi,vermeer` 匹配。挂载上下文交由原 F2FS 初始化，沿用其超级块、SELinux 类型和磁盘校验。板级挂载诊断识别两个名称。未增加专有磁盘格式支持。
- DDK 覆盖层按 vendor.img 恢复第二阶段 `/data` 备用项，校验设备、`inlinecrypt`、加密策略、配额和检查点。两项共用板级挂载选项，默认均不允许格式化。`verify-boot` 增加内核入口与覆盖层条目核验。
- 用同版 ROM 在 `out/mifs-debug-sukisu` 构建 `6.18.70-android17-6-4k-vermeer-mifs1` 调试版，开启启动日志、运行时 KASAN 和 SukiSU。`verify-boot`、`verify-modules`（22 个模块、3040 项 CRC）及 AnyKernel3 载荷回读通过。两阶段均确认双条目和相同加密策略，缺少备用项及格式化参数不符的样本均被拒绝。普通版单独通过配置和挂载相关对象编译。
- `check-vermeer` 共 352 项单测，351 项通过，图形并发测试因缺少 `qemu-aarch64` 跳过。板级契约、`check-board-off`（73 个公共对象）、主机模拟 VFS 注册与引用计数检查通过。本轮主机验证未操作设备。
- 用户反馈 `6.18.70-android17-6-4k-vermeer-mifs1` 实机已注册 `mifs`，两组 fstab 双条目均可见。`vold` 以 `mifs` 成功挂载映射后的 `/data`（124 ms），`/metadata` 以 `f2fs` 挂载成功（50 ms），板级挂载统计未记录失败。两个挂载点均报告 F2FS，符合兼容入口的设计。用户未提供本次测试槽位、镜像哈希、解锁后的文件读写或 SukiSU 加载结果。
- 实机 `/data` 的卷特性未列出 `compression`，压缩计数为零，挂载显示 `nogc_merge,nodiscard`，`atgc_enabled=0`。核对本地 `mifs1` 产物，内核已编入 F2FS 压缩支持。OS4.0.2.0.XNKCNXM 原厂 vendor 的两条 `/data` 记录都指定 `discard,gc_merge`，仅 `f2fs` 条目指定 `atgc`。本版覆盖层沿用基础挂载选项，两条均指定 `nodiscard`，均未请求 `gc_merge` 或 `atgc`。

## 未提交 · SCM WAITQ 协议按原厂 5.15 对齐与 bootlog SELinux 后断写修复

- 现象：v3 将 ABL 的 SPI 930（flags 1）注册为 IRQ 41 后，实机出现概率性无 panic 硬挂起；同时 `/metadata/vermeer-boot-*.log` 在每次启动约 2.585s（`init: Compiling SELinux policy` 之后）必停写，恰好丢失 `firmware_mnt` 与安全页表 `assign_mem` 风险窗口的日志。
- 对照原厂 5.15 `bsp-vermeer-t-oss`（`drivers/firmware/qcom_scm.c`、`qcom_scm-smc.c`）定位三处 6.18 协议错配：(1) 原厂 `wq_ctx` 是任意 32 位 ID，用 IDR 动态查找/分配 `completion`；6.18 在 `GET_INFO` 失败后退化为 `wq_cnt=1` 的定长数组，`wq_ctx >= 1` 即触发 `WARN_ON_ONCE` 并返回 `-EINVAL`，既不发 `RESUME` 也不回 `WAITQ_ACK`，把 TZ 挂起 SMC 事务遗弃后导致下一次 SMC 锁死 TZ。(2) 原厂循环同时处理 `WAITQ_SLEEP`（2，等 completion 后发 `RESUME`）与 `WAITQ_WAKE`（3，回 `WAITQ_ACK` cmd 1 后继续循环）；6.18 只循环 `a0==2`，遇到 `a0==3` 直接当正常结果返回给调用者，漏掉必须的 `WAITQ_ACK`。(3) 原厂 `GET_WQ_CTX` 用 `ARM_SMCCC_STD_CALL`，6.18 用 `FAST_CALL`。
- 修复：`drivers/firmware/qcom/qcom_scm.c` 改用 `idr` + 自旋锁动态按 `wq_ctx` 分配/查找 `completion`（去掉 `WARN_ON_ONCE` 与数组下标限制，devm action 销毁时释放），IRQ handler 走同一 lookup 并为 `GET_WQ_CTX` 失败、异常 flags、唤醒与超时补齐含 `qcom-scm`/`WAITQ` 标签的日志；`qcom_scm-smc.c` 将 `GET_WQ_CTX` 改回 `STD_CALL` 并补齐 `fill_wq_wake_ack_args` 与 `WAITQ_WAKE` 分支（保持 1000 ms 超时兜底，失败时把错误写回 `res->a0` 返回）；`qcom_scm.h` 新增 `QCOM_SCM_WAITQ_ACK`（0x01）与 `QCOM_SCM_WAITQ_WAKE`（3）。
- `bootlog.c`：确认 2.585s 断写源于 `bootlog` 在 SELinux 策略加载前打开，`f_cred` 的初始 SID（策略加载后对应 `u:r:kernel:s0`）被 SELinux Enforcing 拒绝写 `metadata_file`（`kernel_write` 在 `rw_verify_area` 内调 `security_file_permission` 返回 `-EACCES`），而 `bootlog_workfn` 遇错静默 return 不再调度。改为保留 `override_creds`/`revert_creds` 包裹但直接调用 `bootlog->f_op->write_iter` 绕过 `rw_verify_area` 的权限钩子，写/fsync 失败打印 `Vermeer: bootlog io error=...` 并继续 250ms 调度；上限扩到 2 MiB、deadline 延长到 180s，白名单新增 `GET_WQ_CTX`、`firmware:scm`、`qcom_scm`、`arm-smmu`、`K70SMMU`。同步更新 `test_alt_pstore.sh` 的写入契约断言。
- 验证：`OUT_DIR=out/scm-irq` 增量构建、`verify-boot`、`verify-modules`、`check-vermeer`（350 项单测 + 全部板级契约脚本，含 `Vermeer alt_pstore and debug defaults contracts OK`）全部通过，`git diff --check` 干净。尚未刷机，实机稳定性与卡死窗口持久化取证待用户测试。

## 未提交 · N11 低亮度屏下指纹（LHBM）整屏亮度升高

- 用户反馈屏幕低亮度时触发屏下指纹识别会导致整屏亮度升高。核对 `drivers/gpu/drm/panel/panel-xiaomi-vermeer-n11.c` 的 `vermeer_n11_send_lhbm_locked()` 后，当 `cur_bl < 0x148`（328）时，基线寄存器 `0xDF`（偏移 `0x4C`）钳位在 `0x051C`（`0x147 << 2`），需要写入 `0x87`（偏移 `0x01`）压暗非指纹区域（Active Area）。旧实现仅更新了 `hlpm`（AOD 下的 `252` 与 `25`）和 `cur_bl >= 0x148`（`0x1FFF`），普通亮屏低亮度（`!hlpm && cur_bl < 0x148`）遗漏更新，保留了 DTBO 默认占位值 `0x0DFF`（bit 12 未置位且系数为 `3583/4095`）。
- 对照原厂 `OS4.0.2.0.XNKCNXM` `msm_drm.ko` 的 `mi_dsi_update_lhbm_cmd_87reg` 和 `aa_alpha_M11_PANEL_PA`（328 项逐项一致），在驱动中补入 `vermeer_n11_aa_alpha[0x148]`，对 `cur_bl < 0x148` 统一写入 `(vermeer_n11_aa_alpha[cur_bl] | 0x1000)`，对 `cur_bl >= 0x148` 保持 `0xDF = cur_bl << 2` 与 `0x87 = 0x1FFF`。同步在 `vendor/xiaomi/vermeer/scripts/test_n11_doze.{c,py}` 补充普通亮屏 `0x01..0x147`、边界 `0x147/0x148` 与高亮度回归断言，原有 HLPM 序列哈希不变。
- `make -f build.mk check-vermeer`（350 项测试，1 项因缺少 `qemu-aarch64` 跳过）和 `git diff --check` 通过。基于 `47879b66db1c` 和国行 `OS4.0.2.0.XNKCNXM` 构建 `6.18.70-android17-6-4k-vermeer-lhbmfix1` 调试版（`VERMEER_DEBUG=1`、`VERMEER_BOOT_LOG=1`、`VERMEER_KASAN=1`、`VERMEER_DEBUG_SU=1`，`OUT_DIR=out/lhbmfix1-47879b66-debug-sukisu`），`verify-boot`、`verify-modules`（175 个 SELinux 标签、7 个 WLAN 模块/1099 项 CRC、22 个 EROFS 模块/3040 项 CRC）及 AnyKernel3 打包通过。未执行公共路径 `check-board-off`（本次仅修改板级面板驱动与主机测试）。用户反馈实机测试通过（低亮度指纹识别整屏亮度升高问题已修复），未单列槽位及 SukiSU/AOD 细分检查项。

## 未提交 · 合并启动和 panic 日志

启动日志和 panic 转储共用 init 在 /metadata 打开的编号日志。延迟写入和 panic 追加均使用打开文件时的凭据。不能直接落盘时保留内存记录，下次启动恢复到新日志。两项功能在 bootlog.c 中独立编译，保留 alt_pstore 参数路径。

## 未提交 · SCM WAITQ IRQ 接入、串行延迟页表池与 bootlog 游标修复

- 卡启动取证：`MP_ASSIGN` 进入 TZ `WAITQ_SLEEP` 后，SM8550 老固件不支持 `GET_INFO`（`0x42000c16`），而内核 `probe` 回退 `platform_get_irq` 依赖 DT `interrupts`。Qualcomm 上游补丁确认 bootloader 按节点名 `qcom_scm` 往 DT 写 IRQ；原厂 `vendor_boot` 节点名为 `qcom_scm`，内核 `vermeer.dts` 为 `scm` 且 `boot.c` 切换内置 DTB 时未继承 ABL 写入的属性，导致 IRQ 无法注册。
- `drivers/platform/xiaomi/vermeer/boot.c`：新增 `vermeer_merge_scm_irq`，从 ABL 传入的 FDT 的 `/firmware/qcom_scm`（回退按 `qcom,scm` compatible 查找）读取 `interrupts`，校验 GIC SPI（0）、SPI 号 `<1020`、触发类型 1/4、长度不少于 12 字节后，取前 3 个 cell 并补第 4 个 0 cell 组成 16 字节（`<0 spi flags 0>`）写入内置板级 DT 的 `/firmware/scm` 节点。实测确认 ABL 写入的是标准 3-cell（12 字节，SPI 930 flags 1），而本机 GICv3 DT `#interrupt-cells = <4>` 要求 16 字节（直接拷 12 字节导致 `of_irq_parse_one` 读第 4 个 cell 越界返回 `-ENXIO`；GICv3 驱动本身只用前 3 个 cell），补齐尾部 0 cell 以同时满足两层解析。
- `drivers/firmware/qcom/qcom_scm.c`：保留 1000 ms WAITQ 超时兜底；probe 注册到中断时打印 `qcom-scm waitq IRQ ... registered`，缺失 IRQ 时告警；IRQ handler 补齐 `WAKE_ALL`（`complete_all`）分支，与原厂 5.15 `scm_waitq_flag_handler` 行为对齐。
- `drivers/iommu/arm/arm-smmu/arm-smmu-qcom.c`：安全页表池同步预分配降为每池 2 页（当前 5 池共 10 次 `MP_ASSIGN`）；移除每池并发 `refill_work`，改为全局单个 `delayed_work` 轮转服务各池，15 秒后才启动预热、每步最多分配 1 页并间隔 20 ms 再排队，分配失败时 1 秒后重试，避免多 worker 并发抢 `qcom_scm_lock` 向 TZ 灌入突发 `MP_ASSIGN`。
- `drivers/platform/xiaomi/vermeer/bootlog.c`：修复 `kmsg_dump_get_line` 失败不推进 `cur_seq` 导致 `/metadata/vermeer-boot-*.log` 在约 2.5 秒永久停滞的问题（游标落后环尾时重对齐到活跃窗口一次）；标签白名单新增 `qcom-scm`、`WAITQ`、`assign_mem`、`msm_video`、`msm-eva`。
- 模块源码基线保持当前工作树原版模块（与当前手机运行一致），未回退或重导外部模块；同时保留了构建期间并行会话写入的 `alt_pstore` 合并进 `bootlog.c` 的改动（当前 `Makefile` 将 `bootlog.o` 合并编译）。改动未提交、未刷机。v3 实测确认：ABL 向 `/firmware/qcom_scm` 写入标准 3-cell `interrupts`（SPI 930 flags 1），补齐第 4 个 0 cell 为 16 字节后内核成功注册中断（`qcom-scm waitq IRQ 41 registered (wq_cnt=1)`，`/proc/interrupts` 显示 `GICv3 962 Edge qcom-scm`）。SM8550 TZ 不支持 `GET_INFO`，`wq_cnt` 走默认单队列 `1`；核对 6.18 与原厂 5.15 协议链路一致（`WAITQ_SLEEP` 等待 completion → IRQ 中 `GET_WQ_CTX` + `complete`/`complete_all` → 回发 `RESUME`）。注：原厂 5.15 `probe` 要求 `compatible` 含 `qcom,scm-v1.1` 才注册 IRQ，而 vermeer DT 无此项，原厂在 vermeer 上实际未注册该 IRQ。开机约 100 秒空闲 20 秒 ftrace 采样中 6 次 SMC 均同步完成（未进入 `WAITQ_SLEEP`），IRQ 计数暂为 0 属正常；15–22 秒串行页表池预热期间未见 `WAITQ completion timeout` 或 `GET_WQ_CTX` 失败。后续多次重启稳定性与真实 `WAITQ_SLEEP` 唤醒待用户长期实测。

## 未提交 · aodfix9 启动停滞与 B 槽恢复

- 国行 OS4.0.2.0.XNKCNXM、B 槽，用户报告 `aodfix9` 超过两分钟仍停在首屏。照片显示第二阶段 init 已启动，4.717 秒固件挂载完成，约 31 秒首屏停止更新。Recovery 读回的内核和覆盖层与该包匹配。对应的第 18 份启动日志在 2.624 秒截断，pstore 为空，未找到非空 panic 文件。无法确定之后的首个错误。
- 最近两次成功启动记录均为 `aodfix8`。本次备份 B 槽三份启动分区并核对哈希后，经授权使用同版 ROM 的 `aodfix8` 调试版 SukiSU 整包回退。三分区回读与模拟安装结果一致。重启一次后启动计数从 1217 增至 1218，`sys.boot_completed=1`，`/data` 已挂载，SurfaceFlinger、Zygote 正常运行，IPA、媒体、Kiwi 和 KernelSU 模块已加载。未切槽或清除数据。
- 两版生效配置仅版本号不同。`79c9eaf0a349` 将 IPA 和媒体改为并行插入，post-fs 等待服务停止属性。若服务未成功启动，服务超时无法保证等到该属性。基于 `137216f842fd` 和工作区 N11 修改的 `aodfix10` 候选改为固件挂载后由 init 直接执行限时服务，先加载 IPA 再加载媒体，保留异步 CDSP 注册和原厂数据标签检查。此次回退未单独验证这项假设。
- 同一 ROM 的 `aodfix10` 调试版通过配置检查、完整构建、`verify-boot`、`verify-modules` 和 AnyKernel3 载荷比对，含 22 个厂商模块、3040 项符号 CRC。`check-board-off` 编译了 73 个对象。`check-vermeer` 的 350 项测试中 349 项通过，缺少 qemu-aarch64 跳过一项。未刷入该候选，启动、充电转开机及 SukiSU 加载待验证。

## 未提交 · N11 息屏时钟防烧屏换位时的白线

- 用户将白线出现时机明确为息屏内容换位。核对 `76c70bcc06dc` 后，恒定亮度下 DOZE 与 DOZE_SUSPEND 往返可不发送调光命令。MSM 命令模式的一条提交路径只等待 CTL_START，随后即可发出翻页完成事件，此时传输可能仍在进行。尚无对应时刻的实机追踪，不能确认这就是白线的根因。
- `aodfix9` 仅在 N11 可见 AOD 的 DSI0 主编码器仍有未传完的帧时，将上述等待改为现有的 ping-pong 传输完成等待，沿用原有超时处理。面板成功切换后才更新状态，保留防烧屏移位和原有调光指令。普通亮屏、遮挡关屏和指纹高亮沿用原路径。
- 基于 `137216f842fd` 和国行 OS4.0.2.0.XNKCNXM 构建 6.18.70 `aodfix9` 调试版。模拟控制器已启动、单帧仍在传输时，旧版选择 CTL_START，新版等待传输完成并传递超时错误。`check-vermeer` 通过，350 项中缺少 qemu-aarch64 跳过帧历史并发测试。`check-board-off` 编译 73 个对象，三份启动镜像、22 个厂商模块及 AnyKernel3 载荷回读通过。随包 SukiSU 有 66 个导入符号不在内核导出表内，未记录符号 CRC。白线、换位延迟、指纹唤醒、待机功耗和 SukiSU 加载均待实机验证。

## 94e48ef30bd3、31e52f33d9ae、71136285990c · v36 收紧 RC0 握手并减少 DDR 挂起干扰

- `94e48ef30bd3` 保留工作区已有的原厂 /data 标签扫描策略。启动校验移除对已删除 DATA_RELABEL 的导入，检查原厂命令只出现一次。
- `31e52f33d9ae` 针对 v35 的一次 WoW 确认期间 qcom_rx_wakelock 触发、总线挂起后才被 RC0 拒绝的情况，按票据记住唤醒并在停 RX 前回滚。保留 v35 的延迟停 RX 和最终队列检查。
- `71136285990c` 移除 suspend_late 对 AOP 的同步 DDR 投票请求，保留被动计数和恢复查询。v35 的 1986 对应 MC0 唤醒峰值，未据此降低 ICC 安全下限。尚无 v36 实机驻留数据，不能认定该请求导致 DDR 深睡计数为零。

## 469bfd4997eb · v35 调整 Kiwi WoW 握手期间的收包时序

OS4.0.2.0.XNKCNXM A 槽 v34 拔线熄屏后约 301.3 秒，RX 线程 0 的上批次持续 75.14 ms，开始约 6.8 ms 后有包入队。PCIe 因一帧积压返回 -11，恢复后才出队。约 16.10 ms 的检测至出队时间中有 16.09 ms 与前批次重叠。该批次包含等待恢复的路径，调度器记录的运行队列等待只有约 11 µs。没有直接记录进入等待的时间。

在 Kiwi MODE1 调试构建中，保留 cfg80211 阶段的 TX 暂停和补包线程挂起。把 RX 投递线程的挂起握手移到 PMO 总线挂起请求成功之后、HIF 挂起之前。若提前中止，跳过未停线程的恢复信号。保留原来的队列非空拒绝和恢复路径，不调整 ICC 下限、overlay 规则或安装脚本。

OS4.0.2.0.XNKCNXM A 槽 v35 实测，运行中的 Kiwi 和 CNSS2 模块 Build ID 与同轮构建一致。拔线熄屏 528.941 秒。前 360 秒有 19 次系统挂起尝试，11 次进入 WoW，11 次通过 HDD 总线挂起，未见 RX 队列拒绝或线程停止失败。约 110.2 秒时，qcom_rx_wakelock 已在等待唤醒，WoW 标志为 0x70 而本地 ack 为 0，随后 RC0 校验返回 -11。下一轮恢复正常。整个窗口 15 次 WoW 均通过 HDD 总线挂起，系统挂起成功 12 次，失败 14 次。

按熄屏后最初 350.111 秒内发起的尝试对齐，v34 的 18 次 WoW 有一次 RX 拒绝，v35 的 11 次均未见。同期 WLAN 唤醒记录从 8 条减至 3 条，未确认两轮在握手期间承受相同流量。v35 亮屏插线时，EBI 平均带宽由显示 2684067 与 USB 240000 组成，与 DRV 2 高字段 696 相符。拔线熄屏 24 个边界样本均为高字段 0、低字段 1986。四个 LPM 和独立 DDR 记录无增量，自刷新状态仍未确认。

## 56aa0cb0d155、1af41d8dcd2c、c82c3f3fe3f2 · v23 至 v34 的低功耗诊断

这些版本的改动按子系统合并提交。内核投票和唤醒诊断见 `56aa0cb0d155`，Wi-Fi 驱动时序见 `1af41d8dcd2c`，主机回放脚本与测试见 `c82c3f3fe3f2`。采集方法见 `ffee86a80ba4`。以下版本号指当时的测试镜像。

### v34 分离 DDR 记录、MC0 平均带宽和前一批 RX 调度

v33 的频率计时能更新，LPM 合计仍为零。调试版保留模式原值，对照 SoC DDR 记录，分开记录 WAKE 平均带宽最大请求与峰值请求。补充 genpd 绑定、MC0 控制读回、RX 前一批次、闹钟绝对到期时间、Goodix 最近 IRQ 和 TCP 接收内存。未调整 ICC 安全下限、覆盖层规则或安装脚本。

离线核对 OS4.0.2.0.XNKCNXM 的 system_ext 中 qcrilmsgtunnel.apk。MirilMsgTunnelIfaceManager.sendOemRilRequestRawEx 按本机字节序读取偏移 8 和 16 的整数，分别记录 requestId 与 msgId。QcrilOemhookMsgTunnel.acquireWakeLock 移除旧消息并重排超时，构造器读取 TelephonyProperties.wake_lock_timeout，缺省 60000 ms。超时处理检查持锁和等待计数。未确认本次五连请求是否经过 Ex 路径，时间接近只列为候选。

### v33 同步前后 DDR 统计、刷新来源与五连请求

v32 首次查询后投票区发生变化，睡眠统计和 DDR 计数仍无变化。调试版记录原有 debugfs freqsync 前后行变化及累计值，不在挂起路径主动同步。按 CPU PM 和 genpd 区分重复刷新，并在已有命令读回时采样 RSC 状态。增加 LPASS 命令耗时和六个 RX 线程的批次调度统计。主机按五连尾部实际序号关联请求元数据，区分 OEM 头部与消息编号，并跟踪持锁期限。保留 ICC 下限、覆盖层生成方式和安装脚本。

### v32 重复刷新、固件统计与 PCIe 交接

OS4.0.2.0.XNKCNXM 的 v31 测试中，最终刷新序号从 12 变到 16，统计表累计时间保持为零。保存最近八次刷新及溢出数，分别比较固件统计区和已有 QMP 查询前后的投票区。PCIe 本地采样保留时间和状态变化。RX 线程增加等待返回、CPU 和上下文切换计数，主机按同一线程配对。保留 ICC 下限和原有交接条件。

### v31 退出睡眠时的 TCS 读回与六线程 RX 关联

OS4.0.2.0.XNKCNXM 的 v30 测试中，64 组命令槽在刷新和恢复后使能、地址和数据相符，但发出位与完成位均为零。增加机器睡眠退出时的第三个观察点和各阶段计时。对照固件目录、DDR 低功耗及频率表，保留 ICC 下限。

v30 的 RX 5 曾积压七项，随后一次 noirq 回调检测到固件唤醒。按线程与时间配对后续出队，记录 initial_wakeup 设置、清除和主机检查。用同次启动的进程快照核对 timerfd 设置进程，区分 QCRIL 首次与末次可见申请的截止时间，补充 Goodix 和 QQ 持锁回放。

### v30 APPS 命令槽与熄屏唤醒来源

OS4.0.2.0.XNKCNXM 的 v29 测试中，37 次显示域关断后 MMCX 和 CX 软件状态均依次关闭，DDR 驻留仍无增长。增加 RPMh 刷新和恢复后的命令槽对照、AOSS 时间戳和 XO 引用关联。保留 ICC 下限、安装器与覆盖层生成逻辑。

v29 中 SIM0 五连请求末笔序号变为 1108，1111 已正常应答。补齐同次启动电话日志的重叠拼接与末笔跟踪。增加 Goodix、timerfd、alarmtimer 及 PCIe 失败现场记录，单列固件未确认模式的 TCP 收包，保留 RX 0 诊断。

### v29 显示域关断与恢复时序

OS4.0.2.0.XNKCNXM 上一次 v28 拔线测试中，9 轮 late 快照都显示 CX 经 MMCX 引用 mdss_gdsc，DDR 计数未增加。late 早于 genpd 同步关断，补充 noirq 同步路径与显示驱动原有 CFG_GDSCR 轮询结果，逐轮关联 DRV 2 和 DDR 计数。保持 ICC 下限。

v28 的 SIM0 序号 1111 未见应答，末次可见申请至释放为 60039 毫秒。补充逐次申请、超时标记和邻近请求回放。为 TCP 唤醒添加启动时钟，关联 QQ MSF。RX 0 曾因单个排队项拒绝挂起，增加队列观察点与后续出队时间。

### v28 CX 子域、ARC 写入者与双卡持锁

OS4.0.2.0.XNKCNXM 的 v27 拔线测试连续熄屏 305.036 秒，系统挂起 210.276 秒。八对 late/early 采样中，late 的 CX 子域计数始终为 1，AOSD、CXSD、DDR 驻留均未增长。增加 CX 和 MMCX 的直接子域、设备引用快照，区分 ARC 缓存写入者与已编程命令，逐槽比对 MC0。保留 ICC 下限。

v27 仅观察到 TCP 443 的 WLAN 唤醒，恢复窗口内 QQ 的 8080 收包无法解释这些唤醒。增加分端口、分轮次匹配。按对象回放 QCRIL 申请和释放，v27 同名锁重叠时仍能辨认末次申请至释放的 60024 毫秒间隔。没有直接超时标记，不能据此锁定具体请求。

### v27 电源域、其他睡眠命令和收包归属

OS4.0.2.0.XNKCNXM A 槽 v26 拔线熄屏 444 秒，28 轮成功交接时 MC0 睡眠命令仅含 COMMIT，DRV 2 的 1986 与 LLCC BWMON 唤醒峰值相符。AOSD、CXSD、DDR 计数均未增加。s2idle 未见 syscore 电源域输出，改在调试版 late 和 early 观测，并补录其他资源的零值命令。保留 ICC 保护下限。

v26 开机电话请求中序号 1108 未见配对应答，释放时距末笔请求 60017 毫秒。Wi-Fi 有一次 RX pending 和一次 noirq 拒绝。五次 TCP 8080 唤醒缺少 UID 证据。新增队列、失败阶段和恢复窗口套接字诊断。

### v26 APPS MC0 峰值来源与电话请求关联

OS4.0.2.0.XNKCNXM 原厂八份设备树的 kalama-mc_virt 将 hlos 连接至 apps_rsc@17a00000 的 drv@2，原厂 qnoc-kalama.ko 中 mc_virt_bcms 的 MC0 引用 ebi。原厂 DCVS 的 DDR 表从 547000 到 4224000 kHz，共九档，带宽监控器地址为 0x24091000。原厂另有 DCVS 快速路径 MC4，不能把所有投票都归到 MC0。板级镜像把同地址 LLCC BWMON 连到 MC 虚拟总线，标签 3，最低峰值 2086000 kB/s。

回放 A 槽 v25 的 27 轮连续拔线熄屏记录，DRV 2 的 54 个边界样本均为 0x200007c2。对应 MC0 唤醒命令均为 0x600007c2，睡眠命令均为 0x40000000。拔线前另三对样本随唤醒命令一起变成 X=57、Y=1986，睡眠命令的 Y 为 666。将峰值按 1050 除后向下取整，2086000 和 7980000 分别得到 1986 和 7600。该比例由样本推测，尚待同一轮设备实测 CMD-DB 参数与峰值来源。新增采集只复制统计和请求名，不改变投票。

v19 至 v25 的开机日志中，槽 0 在 10 至 62 毫秒内连续发出 20、62、38、36、20 字节请求。七版的前四笔均有应答，末笔均未见配对应答，序号在 1107 至 1110 之间。v23 的电源历史存在重叠申请，其余六版可配对的长锁在后续末次请求后 60006 至 60032 毫秒释放。日志缺少处理分支和 OEM 子命令标识，不能认定基带无响应。v25 熄屏 12 次 TCP 8080 数据唤醒有 1 次单一和 3 次多个 QQ UID 匹配，其余 8 次缺少对应事件。MsgPush 前约 101 毫秒的一次仅有时间关联。

### v25 挂起边界的 DDR 投票与唤醒诊断

OS4.0.2.0.XNKCNXM A 槽 v24 熄屏约 319.38 秒，11 次挂起共约 267.43 秒。AOSD、CXSD 和 DDR 低功耗计数仍为零。清醒快照中 DRV 2 保持 0x20ae07c2，接线后 DRV 5 从零变为 0x200b0809 后变为 0x20008359，DRV 8 从零变为 0x20003d62 后归零。原厂八份设备树中 apps_rsc 和 cam_rsc 各自都有 drv-id 2，不能直接当成 DDR 槽位编号。

调试版在设备挂起晚期和恢复早期采样，避开设备中断关闭区间，保留 20 个原字和查询用时。Wi-Fi 第 13 次 KiwiFast 准备成功，在总线挂起日志前返回 -11。新增主机驱动原始错误、拒绝阶段和门控检查日志，保持错误处理与 ICC 策略。

回放 v24 拔线前的电源和电话日志，QCRIL 持锁 95237 毫秒，末笔请求后 60032 毫秒释放。槽 0 的 1109 长度 20，未见配对应答。熄屏后另一次申请只持续 6 毫秒。QQ 闹钟后 19 毫秒获取 kernel 锁，持有 15021 毫秒。一次 MsgPush 前 96 毫秒出现 TCP 8080 系统唤醒，时间关系无法证明归属。

### v24 DDR 投票快照与持锁时间线

原厂 soc_sleep_stats.ko 的请求字符串为 `{class: ddr, res: drvs_ddr_votes}`。0x744 至 0x770 对 0xffffdead 和 0xdeaddead 直接保留原字。调试版复用 qcom_stats 的 QMP 句柄和映射，在单独的只读入口按需请求，避免日常采样或挂起时增加固件通信。未修改 ICC 下限、USB 或 Wi-Fi 策略。

回放 v23 拔线窗口，电话日志中同一 QCRIL 锁可见六次申请，首次可见申请到释放为 109.323 秒，末次到释放为 60.065 秒。末笔请求 11 毫秒成功应答，之后 60.055 秒释放。电源历史有更早的获取记录，缺少锁标识，不能由此确定完整持锁时间。现有日志未直接记录电话服务的等待计数和超时处理分支。

同一窗口中 batterystats 缺少 QQ MSF kernel 锁的获取事件。用电源服务历史补齐后，获取发生在同 UID 的 MSF 唤醒闹钟后 55 毫秒，持锁 15009 毫秒，超过对应临时白名单结束时间 5010 毫秒。另两次 MsgPush 分别持续 5006 和 5008 毫秒。不能据此推断应用内部释放条件。

v23 采样的 14 轮 RPMh 记录含 12 次写入和 2 次缓存复用。SH1、QUP2、ACV 的睡眠字均为 0x40000000，仅有 COMMIT 位，VALID、X、Y 均为零。该窗口的三条额外指令没有有效带宽投票，其他 DRV 仍待实测。

### v23 其他 RPMh 命令与 MSF 时间线

v22 十轮的 other_nonzero 均为 3。睡眠缓存摘要中除四路外只有 xo.lvl 的零睡眠值，批量日志忽略低 30 位全零的命令。怀疑存在仅有 COMMIT 的命令，旧日志没有保留其地址和槽位。v23 在写入点保留定长记录，恢复后按 CMD-DB 查名，不改变投票策略和原有安全下限。

OS4.0.2.0.XNKCNXM 原厂 vendor_dlkm 的 soc_sleep_stats.ko 与离线样本哈希一致。8 份原厂设备树的 qcom,rpmh-sleep-stats 均使用 0xc3f0000、长度 0x400、drv-max 20。rpmh_data 的目录偏移为 4、0x1c，记录数 3。probe 的 0x924 和 0xca4 将原始目录字与基址按位或，结果与 v22 的 0x48、0xb8 一致。ddr_stats_get_ss_vote_info 在 0x6d8 发送 drvs_ddr_votes，0x6ec–0x70c 计算 DDR 基址加 8 加记录数乘 16，19 项时从窗口 0x1f0 开始，与 type 2 条目分开。0x718 和 0x71c 提取两组 14 位字段。现有 freqsync 只刷新频率统计，未新增固件请求。

v22 测试的 QQ 唤醒闹钟在 MSF kernel 锁前 25 毫秒触发，锁持续 15023 毫秒，临时白名单结束后仍持有 5015 毫秒。该时序支持应用定时任务触发，尚无应用内超时或释放原因的直接证据。

## aa25402df9be、fa23abfa0a97、79c9eaf0a349 · v22 启动扫描与深睡对照

OS4.0.2.0.XNKCNXM A 槽 v21 的递归扫描耗时 3.599 秒，vendor.ipacm 在 PID 1 返回根 cpuset 前重启并继承临时组。按要求移除该扫描和临时组，不改其他标签处理。16 轮 MC0 均已撤票，XO 引用为零，三路安全下限仍在，AOSD、CXSD、DDR 未增加。SMEM 四路累计重叠驻留估算下界约 357 秒。7 次系统 BPF_ALLOW 均为 TCP，增加数据长度分类并排除运行期诊断开销。

离线复核同版 vendor_boot 的 qnoc-kalama.ko 数据段及重定位，原厂 CN0 有 51 个节点，掩码为 1。原厂 CN1 包含 qhs_display_cfg、qhs_i2c、qhs_qup1、qhs_qup2，当前后 3 项归 CN0。SH0、SN0 的单节点集合与当前一致。原厂 0x9f8–0xa24 对非零聚合应用掩码，0xa2c–0xa74 处理保活。v21 的 16 次 CN0 采样均无实际 sleep 需求，暂不调整分组。

icc-rpmh.ko 在 0x1038 清初始化，0x1074 添加，0x107c 提交。icc-bcm-voter.ko 在 0xa98 按 VCD 排序，0xabc 失效旧缓存，0xae0 写 active，0xc10–0xc44 排除 wake 和 sleep 两轴均相等的项，0xb2c 重新排序后 0xb64 写 wake，0xba4 写 sleep。0xda4–0xe08 按 VCD 边界设置提交位，按 X 或 Y 非零设置有效位。没有从此路径推导出三路按名称串行撤票的依据。保留安全下限，补充 APPS 写入序号。v22 实测 Zygote 在 8.938 秒启动，ipacm 六线程回到根 cpuset。10 轮 MC0 撤票成功，四路以外非零休眠写入每组 3 条，AOSD、CXSD、DDR 未增长。

## aa25402df9be、fa23abfa0a97、79c9eaf0a349 · v21 RPMh 写入、RA 限速与开机标签扫描

OS4.0.2.0.XNKCNXM A 槽 v20 厂商模块等待降至 525 毫秒，两路 CDSP 均已绑定。/data 标签检查耗时 8.858 秒，849 条 /data/adb 标签设置错误集中在末段。熄屏约 347.6 秒，成功挂起 22 次，累计约 287.82 秒。MC0 每轮均撤票，AOSD、CXSD 和 DDR 仍为零。17 次明确的系统 BPF_ALLOW 中有 3 次 RA 和 12 次 TCP。

v21 记录 APPS 最后一次 TCS 编程，保留 ICC 安全下限。在 Kiwi 调试模式 1 试用 STA 固件 RA 限速，补充 TCP 14000 和套接字候选。尝试将同步标签扫描放在性能核，保留 SELinux 检查。结果见 v22 记录。

## 79c9eaf0a349 · v20 启动等待与 CDSP 通道

OS4.0.2.0.XNKCNXM A 槽 v19 熄屏约 332.54 秒，QCRIL 锁持续 4 毫秒。20 轮成功挂起均完成 MC0 交接，累计约 275.21 秒，最长 47.83 秒。15 次系统 WLAN 唤醒包括 5 次路由通告、2 次回显请求和 8 次 TCP。另有 3 次 RTC、1 次电源键和 1 次仅见 timerfd。AOSD、CXSD、DDR 和五项类型 2 原始字未变。

v18 和 v19 的 post-fs 分别等待模块属性 11.620、11.427 秒。v19 的 IPC Lite 和 CVP 端点先后创建失败，间隔符合 GLINK 五秒等待，稍后两者均绑定。WLAN 服务在约第 35 秒启动，耗时 0.837 秒。v20 将两项注册移出串行插入路径，分开 IPA 和媒体加载，修正充电启动先等模块再挂固件的循环依赖。保留耗时 12.987 秒的 /data 标签检查。未获取卡死当次的完整日志，启动收益待实测。

## fa23abfa0a97、aa25402df9be · v19 无线唤醒归属与 DDR 未知记录

v18 同次启动拔线熄屏约 2180.5 秒，首次停跑约在熄屏 101.5 秒后。电话服务 Modem_MEModulePower 状态变化后发出消息 100，约 41 秒后又见 75 和 90。同一 QCRIL 锁三次申请跨度 41.259 秒，最后一次申请后 60.025 秒释放。两卡四笔请求均在 6 至 15 毫秒内成功应答。系统 APK 每次申请重排默认 60 秒超时，正常回调仅在等待计数归零时释放。未直接观察到计数或超时分支，不改电话栈。

内核环形日志保留的 90 轮均见 MC0 交接，SH0、SN0 没有真实客户需求。60 次系统 BPF_ALLOW 在前后 500 毫秒有 2 次单事件、22 次多事件、36 次无匹配。AOSD、CXSD、DDR 均未增长。新增限速包头分类和主机关联工具，不修改过滤或唤醒策略。

离线检查 OS4.0.2.0.XNKCNXM 的 vendor_boot。qnoc-kalama.ko 中 CN0、SH0、SN0、MC0 的 +0x51 均为 1，+0x88 节点数分别为 51、1、1、1。icc-rpmh.ko 同步路径调用 clear_init 再提交。icc-bcm-voter.ko 的 commit 在初始化结束且活动票为空时把 X/Y 的前两桶补 1，未在此分支补第三桶。原厂节点集合和当前 CN0 的 54 节点有差异，保留现有安全下限。原厂 vendor_dlkm 的 soc_sleep_stats.ko 在 ddr_stats_show 只解释类型 0、1，get_residency 仅筛选类型 1。类型 2 仅作原始字比较。

## aa25402df9be · v18 SH0、SN0 来源与挂起时间线

v17 首次拔线实测成功挂起 3 次，累计约 42.22 秒，最长约 32.59 秒。三轮各有一次 MC0 临时写入，未报告提交错误。AOSD、CXSD、DDR 及四项低功耗模式仍为零。刷新间隔约 181.99 秒，十个已解码频率档合计增长 177.80 秒。19 项中仍有 5 项未解码。采集基线与首次挂起尝试间缺少准确的面板事件，无法据此确定熄屏延迟。

v18 记录 SH0、SN0 下限前票值及休眠请求，补充 CX、MX、EBI 的 AP 缓存状态、DDR 未知类型和挂起时间线。沿用 MC0 条件撤票、CN0、SH0、SN0 保护及 OTG。尚未实机验证。

## aa25402df9be · v17 M3_FAST 与 MC0 交接

v16 的快速挂起走独立的 LPASS 交接路径，普通 M3 的上报点不会执行。v17 在实际交接完成后，结合本轮缓存中唯一的 MC0 合成下限确认本地休眠条件，并在提交前复查。保留 Metis 同步修复及其他 ICC 安全下限。诊断增加 DDR 频率项与 ACK freqsync 前后对照。

## `c228a22a90d6` · v16 Metis 平台绑定与 ICC 同步

v15 实机的 14 个 ICC provider 均已注册，只有 mc-virt 未回调。其 19 条消费者链接中，Metis 是唯一未绑定的设备。125 个节点仍有初始化带宽。14 次成功挂起中，CN0 的 54 个节点均保留初值，休眠消费者位图为零。AOSD、CXSD、DDR 未增长。

8316b689357e 将 Metis 的 DDR 路径迁至独立设备树节点，原实现只在开启带宽时查找设备。v16 用内建平台驱动获取受设备资源管理的路径，允许供应方按原有设备链接机制同步。保留 misc、MIST、CPU 和延迟投票、失败重试和原 ICC 保护。主机模拟中，绑定成功后触发第 14 次回调并清除模拟初值。v16 实机确认 19 条链接均为 active，14 个 provider 各同步一次，125 个初始化残留全部清零。22 次成功挂起均只保留 PIPE，CN0 仅有保护下限，MC0 tagged=1、idle_m3=0。AOSD、CXSD、DDR 和四项 DDR LPM 未增长。

## `c228a22a90d6` · v15 ICC 同步和深睡诊断

v14 首轮拔线实测挂起成功 5 次、中止或失败 8 次，累计休眠约 55.39 秒，最长 15.50 秒。五轮均只保留 PIPE，亮屏与 Wi-Fi 恢复正常。AOSD、CXSD、DDR 和四项 DDR LPM 未增长。CN0 下限前位图五次均为 54 位全置位，接回后 13 个节点的通用峰值为 INT_MAX。两组读数来自不同时刻，无法直接证明初始化残留。

v15 记录设备树预期路径、同步回调、注册列表和 CN0 初始化及消费者来源。MC0 增加条件状态，AOSS 增加原始驻留快照。沿用 v14 的快速挂起初值、ICC 保护、USB 时钟交接与 OTG。

## `ee44a181e405`、`c228a22a90d6` · v14 仅保留 PIPE 与深睡诊断

v13 手动设为 0x8 的一次拔线窗口中，挂起成功 7 次、中止 9 次，累计休眠 118.73 秒，最长连续 50.80 秒。亮屏与 Wi-Fi 正常，AOSD、CXSD、DDR 计数均未增加。该窗口不能证明长期稳定或功耗下降。

v14 快速挂起包沿用 L1SS、M3_FAST、USB 时钟交接和 OTG，改为仅保留 PIPE。增加 CN0 下限前的节点快照、RPMh 缓存提交状态和 AOSS 共享内存 DDR 低功耗记录。保留 ICC 保护与既有 MC0 条件策略。

## `ee44a181e405` · v13 快速挂起预设

v10 keep300 的联合测试采用 L1SS、Fast WoW、四路本地时钟保留和 LPASS 自动交接。普通 M3 与 Fast WoW 在 CNSS 的系统挂起入口互斥，同时选择会返回 -EBUSY。v13 通过专用调试构建参数选择这组挂起初值，普通 M3、enable_first、延时、额外唤醒投票和报文跟踪保持关闭。常规包初值不变。此前实测在开机后手动启用，不能代替 v13 从启动阶段启用的验证。

v13 通过 269 项主机测试、普通版 RC0 和 CNSS 相关对象编译、68 个关闭板级配置的共享对象编译，以及 verify-boot 和 verify-modules。比对 AK3 载荷和编译产物后，从 vmlinux 与 cnss2.ko 确认 keep_clocks、auto_handoff、vermeer_wow_fast、vermeer_l1ss 初值为 1，keep_mask、enable_first 和 vermeer_wow_m3 初值为 0。尚未上机。

## `3b9080e70dd8`、`c228a22a90d6` · v12 DWC3 时钟交接和统计目录解码

在 OS4.0.2.0.XNKCNXM 的 A 槽确认运行 v11。成功挂起累计 3 次，7 对 K70PM 窗口中 APSS 驻留合计 107640 ms。两次读取 AOP 时，AOSD、CXSD、DDR 的次数、进入、退出和累计字段均为零，APSS 计数在增长。DDR 频率表 magic 有效，模式数 19。三个零值尚不能区分固件未记账和实际未进入深睡。

`38935abce8f0` 把目录原值直接用作窗口内偏移，误报 0xf0048 和 0xf00b8 越界。原厂驱动先与基址按位或，实际偏移为 0x48、0xb8，与 ACK 一致。v12 在只读诊断中区分原值和偏移，保留边界检查和现有 K70PM 路径。

v11 拔线休眠日志仍见四路 USB 启动引用。`9c9fae1ac682` 的固定外设条件与 `da9e44731cf0` 的 OTG 配置不匹配。v12 对内建双角色且具有角色切换和默认外设属性的配置复用 DWC3 时钟交接，保留原有时钟映射检查、主机功能和会话唤醒。

v12 以同版官方全量 OTA 生成调试版 Mode1 和 SukiSU 包。268 项主机测试、普通版 GCC 和 DWC3 等相关对象、关闭板级配置的 68 个共享对象编译通过。verify-boot、verify-modules 和 AK3 载荷核验通过，22 个 EROFS 模块中包含 7 个 WLAN 模块。8 份外层设备树中的内核设备树均保留 OTG、默认外设角色、USB 2.0 高速模式和四路 GCC 映射。

v12 在 OS4.0.2.0.XNKCNXM 的 A 槽实测。普通 M3、Fast WoW、L1SS 实验和时钟保留均关闭。拔线后成功挂起 6 次，累计休眠约 89.05 秒，最长约 44.20 秒，5 次 RTC、1 次电源键唤醒。6 份 K70XO 均为 refs=2、incomplete=0，仅见 PCIe AUX 和 PHY RCHNG。重新连接 ADB 后，四路 USB 时钟各有一个 DWC3 引用。11 对 K70PM 窗口内 APSS 驻留约 97.47%，AOSD、CXSD、DDR 的原始字段前后全零，目录偏移和 DDR 表头正常。未测试 OTG 外设或测量电流。

## 休眠诊断提交与验证范围

以下 v5 至 v11 等标签对应实验镜像。代码按子系统分批提交，标题中的提交号指向合入后的实现，不能用于还原每个中间镜像。合入 `6a7cbdcfd0a4` 后通过 267 项主机单元测试、板级专项检查和 67 个关闭板级配置的共享对象编译。此前 v11 镜像校验针对合入 N11 更新前的工作树。

在 OS4.0.2.0.XNKCNXM 的 A 槽只读复核时，运行内核报告 v10，成功挂起累计 125 次，keep_clocks 和 enable_first 均为 N。没有读到 keep_mask 和 vermeer_sleep。未取得 v11 的 AOP 统计，不能把缺失值登记为零。

`9c9fae1ac682` 的 GCC 交接要求 dr_mode 为 peripheral。`da9e44731cf0` 把控制器改为 otg，保留 peripheral 作为默认角色。v10 备份的八份外层设备树内嵌的内核设备树均为 otg 和 high-speed，所以不会走这段跳过四路启动引用的逻辑。这与 keep300 的 USB boot_hold 一致，尚无证据说明它导致整机深睡失败。本次未改时钟或 USB 策略。

## `d7d77f8ec29a`、`38935abce8f0`、`efeedf44ba75` · v11 逐路时钟、AOP 统计和唤醒报文

v10 keep300 拔线窗口有 12 轮成功休眠，最长一轮约 65.82 秒。7 次 WLAN WAKE# 对应 BPF_ALLOW，4 次 RTC 中 1 次能对齐蓝牙 POSIX alarm，另 3 次对应 AlarmManager，最后一次是电源键。旧记录没有足够的报文头或应用归属证据。12 轮的 XO 快照都有 4 路 USB boot_hold 和两路 PCIe 直接引用，休眠缓存均见 xo.lvl 等值对及 CN0 单比特投票。CN0 下限由 8316b689357e 的板级实现保留，本轮不改。APSS 驻留增加，AOSD、CXSD、DDR 始终为零，无法据此认定阻塞源或计算额外电流。

原厂 DTB 与 ACK 使用相同的 MSG RAM 窗口，原厂模块通过目录获取统计地址。v11 只读对照目录与固定偏移，保留原统计路径。新增 4 位保留掩码并保留旧布尔开关，使用同一轮锁存值完成撤票和恢复。模式 1 仅在原有 WMI 跟踪中补充 BPF_ALLOW 报文分类。以上实机结果只属于 v10，v11 尚未上机。

## `3ed7e439dd97`、`a2f930e86a0c` · v10 失联检测与时钟对照

v9 首轮 30 秒联合测试在蓝牙 POSIX 闹钟唤醒后出现 CLKREQ 0x10、LTSSM 0x905 和链路超时。DMA 隔离在完整采样前返回 -67，端点 runtime_usage 为 65。隔离瞬间未记录 LTSSM，不能确认是哪项检查失败。v10 在同一 RC 已封锁的前提下允许五次稳定的 PRE_DETECT_QUIET，保留 PERST 与 DMA 再验证。增加退出阶段、PM 引用、PHY 和 XO 诊断、POSIX 闹钟事件与默认关闭的保留时钟对照。主机模拟使用实际 MHI 入队、通道清理、HIF 退出和 PM forbid 代码。初始 usage 为零且允许自动 PM 时，模拟 35 或 63 条未完成发送，HIF 退出后分别得到 37 或 65，清理队列后均剩 2。该组合能解释 v8 和 v9 的数值，但缺少现场待发送数，不能确认实际来源。v10 尚未实机验证。

## `3ed7e439dd97`、`a2f930e86a0c` · v9 RC0 时钟交接与 LINK_DOWN 恢复

v8 联合测试第 14 轮 LPASS 消息成功，恢复时 CLKREQ 读回 0x10。RC0 在 noirq 首先报告链路状态 0x9011 和超时，随后端点出现 D3cold 与 -ENOLINK。此前一次性重启仅接受 RDDM 和固件致命错误，失联后无法验证 DMA 停止。v9 延长本地和远端投票重叠，增加本地链路隔离、D0 和 DMA 再验证。修正 MHI 封锁期间配置回退被拒的问题。补记电源序列和 timerfd 时钟变化通知、唤醒源释放。后续实机结果见 v10 条目。

## `b80279fcd7f8`、`3ed7e439dd97`、`a7b4bebdb26c` · v8 休眠诊断

v7 五分钟样本中有一次 WLAN 端点在 WoW ACK 后、MHI 快速挂起前返回 -EBUSY。原跟踪无法区分 RX 排队和 HAL 写入保护，也不能把同名 timerfd 唤醒源直接关联到创建和设置进程。v8 增加调试跟踪、WLAN 失败分支标记、固件诊断未解析尾部记录和离线解码。保持原有挂起条件和回滚顺序。旧普通 M3 跟踪离线回放得到四组 0x5718，分别为 2、3、6、3 条。尚无 v8 实机结论。

## `3ed7e439dd97`、`a2f930e86a0c` · v7 延迟枚举后的 WLAN ASPM 实验

v6 首次快速挂起四次采样均显示 RC0 与 Kiwi 支持 L1SS，L1 和 LTR 已开，两端 L1SS_CTL1 的使能位均为零。主机首次遍历链路后才允许 WCN7850 上电，重扫时 DT 默认策略只补 L0s、L1。离线策略模拟复现了两端配置，v6 缺少初次枚举轨迹，仍需验证是否存在后续配置覆盖。

v7 增加仅限调试版的独立请求。在 PCI 核心原有锁内检查默认策略、能力和禁用掩码，使用原生链路配置流程增减 ASPM L1.1、L1.2，保留原始恢复镜像。补充枚举、固件就绪、实时切换和休眠恢复快照。主机模拟覆盖读回错误、单端写入、回退未确认和 WoW 前配置漂移。

## `3ed7e439dd97` · v6 RC0 握手与资源诊断

v5 三次 RC0 noirq 在 ENABLE 前因未见 L1SS 退出。原厂 pci-msm-drv 的 DRV 分支在 0x6a84 发送 ENABLE，之后才按时钟表撤票。0x12158–0x1217c 把 clock-suppressible 转为表项 +0x14，挂起和恢复均跳过置位项。RC0 基础 DT 只标记 pcie_clkref_en。0x13f34–0x13f50 从 qcom,l1ss-sleep-disable 读取 +0x104，0x6c8c–0x6ca4 在该值及调用标志 bit 2 均为零时发送 SLEEP。原厂 APSS 基于 L1SS 的 noirq 等待另受 qcom,apss-based-l1ss-sleep 控制。原厂静态路径无法证明 LPASS 内部行为。

v6 增加两端 PCI 配置、MHI 快照和时钟计数。在默认关闭的独立实验中仅验证 ENABLE 和 DISABLE，保留本地投票并中止本轮挂起。交接期间不读寄存器，未确认撤销时保持阻断。

## `3ed7e439dd97` · v5 RC0 noirq 分支诊断

v4 首次快速挂起中，三轮 arm 成功后 RC0 noirq 返回 -11，未记录 LPASS 请求。旧日志无法区分通道校验失败与父设备将跳过交接转换为 -EAGAIN。v5 增加分支、PARF 首末状态、CLKREQ、投票和传输确认日志。仅在 Fast Suspend 首次 ENABLE 前允许短暂等待 L1SS。未改动共享供电，未证实实机故障已消失。

## `3ed7e439dd97`、`a2f930e86a0c`、`a7b4bebdb26c` · Kiwi 系统 WoW 快速挂起接线

v4 调试版用独立开关串联 CNSS、PMO、MHI 和 RC0，按轮次及 LPASS 通道代次核对。QRTR 遇到 M3_FAST 时保留通道。未收到系统 WoW 的有效确认或父设备跳过实际交接时中止挂起。两种系统挂起实验默认关闭。离线验证不代表固件超时问题已解决。

## `3ed7e439dd97`、`a2f930e86a0c` · RC0 交接回滚和 MHI 快速挂起接口

此前 SLEEP 失败后的回收可在 WAKE 或 DISABLE 未确认时清除 owner，导致本地时钟与链路检查通过后解除访问阻断。现将远端确认与时钟平衡分开，已提交的 ENABLE 失败后也要求确认撤销。调试版为 Vermeer Kiwi 新增成对的主机侧 MHI 快照和恢复接口，拒绝错误状态及异常 EE。未启用 CNSS 快速路径，离线模拟无法证明固件定时器积压已解决。

## `b80279fcd7f8`、`a7b4bebdb26c` · Kiwi WoW 拒绝与闹钟归属

现版 M3 试验观察到运行时 WoW 拒绝码 7，随后系统 WoW 拒绝码 0。此前 HTC 信用历史把拒绝也记为 ACK，且 PF 打印时间与 MHI 跟踪时钟不同。修正拒绝分类并加入同一跟踪实例的挂起、HTC、漫游和固件诊断事件。复用内核 alarmtimer 事件离线匹配 RTC 唤醒。旧机跟踪不作为新模块实机验证。

## `a2f930e86a0c` · Kiwi 共存故障恢复

蓝牙初始化期间出现 WLAN RDDM，运行时 M3 恢复失败后未取得转储，旧路径跳过板级复位，并在 MHI 检查前开放总线主控。新增只读转储状态检查、无转储复位路径和 PBL 检查，记录蓝牙命令与 WLAN 故障时序。时间重合尚不能确定触发原因。本轮仅离线验证。

## `3ed7e439dd97`、`a2f930e86a0c` · Kiwi RDDM 后的板级复位

OS4.0.2.0 模式 1 长休眠测试中，MAC 0 连续清醒计数达到 9，固件记录了向 HIF 提交电源故障消息。MHI 强制关闭后再次启动读到 RDDM。Vermeer ECAM 包装函数的成功返回不能证明已重训。增加受 DMA、PCI 锁与电源引用保护的 WLAN 复位，复用 RC0 配置校验和 pwrseq 的共享依赖计数。仅有离线验证，待确认硬件 EE、实际网络恢复和蓝牙共存。

## `a2f930e86a0c`、`a7b4bebdb26c` · Kiwi 系统 WoW 参数与转储恢复

OS4.0.2.0 第四轮 M3 测试的固件快照显示模式为 0，MAC 0 清醒超时计数为 9。模式 1 调试版增加系统 WoW 前重发。CNSS 等待转储释放 30 秒超时阻断恢复，改为在 Kiwi 自动恢复时异步移交独立 ELF 副本。已离线验证命令顺序、转储所有权、调试镜像和普通版 WLAN 编译，实机效果待验证。

## `a7b4bebdb26c` · Kiwi 模式 1 事件分发诊断

- 国行 OS4.0.2.0 本地 Kiwi 固件 100f003a 中，PDEV 0x99 与 TWT 状态更新均可进入内部参数 0x32。尚无异常当轮的字段读回，保持原有省电策略。
- 内部 bit 22 的一个订阅回调检查唤醒位图后发送 0x4015，构造时清零投票区。新增接收入口和 TWT 会话事件诊断，区分未找到处理函数与下游未打印。解码器使用 bitmap-zero 标记全零位图。

## `a7b4bebdb26c` · 模式 1 第二版下发和保留区诊断

- 国行 OS4.0.2.0 A 槽第一版模式 1 的 WMI 跟踪晚于初始化。第一轮仅捕获运行时 M3，第二轮黑屏后自动重启，两次启动的保留区地址相同，但未恢复出有效阶段或 panic 记录。无法据此确认固件采用了参数，也不能确认 CPU 硬锁死。
- 第二版在单条和批量 PDEV 发送后记录返回值，补充 BMPS/IMPS、唤醒位 33、WoW 唤醒原因。对原阶段字增加独立标记和确认值，区分读回失败、旧版或无效标记与阶段不一致。保持默认构建关闭。

## `a7b4bebdb26c` · Kiwi 省电故障模式 1 专用调试包

- 国行 OS4.0.2.0 A 槽原 WMI 实验镜像上，开关 Wi-Fi 未观察到临时 INI 重读。热重载同版 Kiwi 后约 40.7 秒出现 `Timeout waiting for FW ready indication`，未进入 M3 实验。恢复配置并正常重启后联网恢复。该超时与待机断言的关系未确定。
- 增加独立构建开关，在 PMO 初始化时统一选择模式 1，供 WMA 注册和 HDD 下发使用。在上层回调检查前记录故障原因和 128 位投票。解码器保留枚举中的 WAL_MODULE_DE 和 WAL_MODULE_ENQ，避免位号错移。

## `a7b4bebdb26c` · Kiwi WMI 发送与 CE7 诊断时间跟踪

- 原实验镜像在 WMI 提交前打印包头和部分载荷。改用调试版独立 tracepoint，只记录命令或事件 ID、主机序号、发送阶段、HIF 返回值与匹配格式的候选时间基准。保留 CE2 共享内存采样。序号只保存在主机 HTC 包内，发送前复制到局部变量，避免同步完成后再读包对象。
- 原镜像的七个插线运行时恢复样本都在主机唤醒指示后提交三条 Action 帧唤醒配置 RESET。提交时间与 CE3 入环时间有差异。系统恢复还会处理 GTK 等卸载，不能直接套用运行时的命令顺序。原镜像拔线短测出现卡死重启，未保留重启前的跟踪，原因未定。新跟踪仅做主机验证，未刷写。

## `a7b4bebdb26c` · Kiwi 系统 WoW 恢复时的 CE 采样

- 在 SM8975 WLAN 基线的 Kiwi 调试版增加默认关闭的 `vermeer_wow_ce`。系统 WoW 的 PMO 唤醒等待期间只读 DMA 共享内存和软件索引，独立于 CE 中断。记录完成环下一槽长度，等待返回或发送失败时同步取消定时器，保留原有超时、强制完成和恢复逻辑。默认系统挂起仍跳过 M3。
- 国行 OS4.0.2.0、A 槽、6.18.70 v2 的实测使用 `a83ad9c1d54c` 对应 WLAN 源码和设备原构建内核、平台模块。相对设备原 vendor_boot 仅替换 Kiwi 模块。两轮拔线熄屏均由 RTC 唤醒，睡眠计数折算约 91.93 和 91.60 秒。M0 后 11.840 和 12.603 ms 出现首次 CE2 中断，完成环有消费记录，PMO 正常完成，HDD 恢复成功，随后均发生 `cmnos_thread_patch.c:1170` 和 RDDM。WAKE# 后约 6.5 ms 设备 EE 已为 RDDM，约 12 ms 才读到 SYS ERROR。无法据此确定断言相对 WAKE# 的先后，或解释其他轮次缺失的 CE2 中断。
- 主线通过 `check-vermeer` 和普通版目标模块构建，普通版无该参数。实验工作树通过调试版镜像构建、`verify-boot`、`verify-modules`。实机结论限于以上诊断组合，未验证主线 AOD 更新后的整套镜像。
## `76c70bcc06dc` · N11 AOD 手掌漏光和调光期间的面板指令

- 国行 OS4.0.2.0.XNKCNXM、6.18.70 `aodfix7`。用户三次遮挡均只变暗。只读采样显示，距离最后报远，光照从约 57 lux 分别降至最低约 2.1、8.8、3.1 lux，均未达到 `916b71c7af5e` 的 1.5 lux 门槛。面板会话未变，亮度随光照更新，未观察到遮挡请求或 DSI 错误。采样时持续读取面板状态，不能据此判断自然休眠表现。
- 增加针对漏光的密集下降判定，要求跨越多个照度范围且有快速下降，保留低照度确认和无时限遮挡。按这三段采样间隔在主机回放，旧版均未关屏，新版三次均给出关屏和恢复请求。逐一去掉其中一个光感读数后回放，306 组仍各得到三次关屏和三次恢复。光感无法可靠区分所有快速调光与遮挡。
- 本轮未复现用户报告的短暂条纹，尚不能确定与时钟换位的关系。为减少调光和刷新同时发生时的模式切换，已显示 AOD 时将每次连续调光的八条命令改为单独写入七字节 0x51。首次进入、移开遮挡和失败重试保留完整序列。另修复指纹高亮结束后仍被遮挡时只写零亮度却记录为已关屏的路径。
- 主机测试覆盖调光、DOZE 与 DOZE_SUSPEND 往返、指纹结束时关屏失败及重试、单步关灯、缓慢变暗、短暂遮挡和长时间遮挡后恢复。新版本的实际亮度、时钟换位、指纹和休眠唤醒仍需实机复测。
- 基于 `edc258b3ad63` 构建 6.18.70 `aodfix8` 调试版。通过 `check-vermeer`、`check-board-off`、`verify-boot`、`verify-modules` 和 AnyKernel3 载荷回读。缺少 `qemu-aarch64`，跳过帧历史并发测试。随包 SukiSU 有 66 个导入符号不在内核导出表内，未记录符号 CRC，实机加载待验证。

## `916b71c7af5e` · N11 AOD 遮挡、亮度恢复和休眠唤醒

用户刷入 `aodfix7` 后反馈 AOD 遮挡和移开测试正常。以下按测试版本记录排查过程，`aodfix3` 至 `aodfix6` 为中间构建，未单独提交。

### N11 快速遮挡漏判及休眠后亮度滞留

- 在国行 OS4.0.2.0.XNKCNXM、6.18.70 `aodfix6` 上只读检查。标准距离只报远距，面板会话跨休眠保持，DSI 无错误。连续三次遮挡均进入零亮度并恢复，随后一次约 8 秒的遮挡仅调暗。光照在约 28 毫秒内从约 58 降至 6 lux，跳过第二个中间采样。按传感器时间回放复现漏判。
- 另有多组采样相隔数秒却在同一批送达，移开后的亮度回升也曾延迟数十秒。`418e83cdd20b` 引入的 SEE 睡眠通知节点允许唤醒，承载它的 ADSP SMP2P 设备却默认禁用唤醒。`aodfix7` 通过板级设备树和驱动原有的唤醒中断路径启用该通道，实际送达时延和待机耗电尚未量测。
- 增加一次中间读数后陡降并继续下降的判定。保留 800 毫秒确认和无时限遮挡。单次明暗跳变立即更新亮度，同批样本不回放过时的亮度。按相同采样间隔回放，原版漏掉的两段快速变化均触发关屏并在回升后恢复。此模拟不验证休眠唤醒、实际画面或传感器的采样密度。
- 基于 `a83ad9c1d54c` 和国行 OS4.0.2.0.XNKCNXM 构建 6.18.70 `aodfix7` 调试版。`check-vermeer`、`check-board-off`、`verify-boot`、`verify-modules` 及 AnyKernel3 载荷回读通过，缺少 `qemu-aarch64` 跳过帧历史并发测试。随包 SukiSU 有 66 个导入符号不在内核导出表内且未记录符号 CRC，尚未实机验证加载。

### N11 休眠后手掌遮挡仍只变暗

- OS4.0.2.0.XNKCNXM、6.18.70 `aodfix5` 实机只读核对。用户连续测试两次均只变暗。面板会话跨多次休眠仍为同一奇数，无 DSI 错误。光照从约 45 lux 连续快速降至 1 lux 以下，默认非唤醒光感第一次延迟约 6 秒送达，第二次遮挡和移开事件成批送达。两次重新订阅距离后都报 5 cm。此前 6 次明显下降中仅一次有近距事件，正好未重订阅。不能据此断定重订阅是唯一原因。
- `aodfix6` 停用 `8359a1cd71ba` 引入的光照下降时重订阅距离逻辑，保留 `f92081e2dfb0` 的近距去抖。优先订阅唤醒型光感，按采样时间识别连续多级快速降至近全暗的动作。将两次实机手势的代表性变化加入主机测试，同时覆盖单步关灯、缓慢调暗、延迟整批送达、长期遮挡、恢复和注册失败回退。
- 新版遮挡、移开、快速调光误判率、待机耗电和指纹唤醒尚待实机验证。
- 基于 `5b80715884be` 和国行 OS4.0.2.0.XNKCNXM 构建 6.18.70 `aodfix6` 调试版。主机按 8 段光感下降过程做模拟，在无新距离事件且按时送达的条件下均触发遮挡，模拟光照回升后恢复。`check-vermeer`、`check-board-off`、`verify-boot`、`verify-modules` 和 AnyKernel3 载荷回读通过，缺少 `qemu-aarch64` 跳过帧历史并发测试。随包 SukiSU 有 66 个导入符号不在内核导出表内且未记录符号 CRC，加载待实机验证。

### N11 无遮挡约十秒后熄灭

- 在 OS4.0.2.0.XNKCNXM、6.18.70 `aodfix4` 上只读检查。系统仍处于 DOZE_SUSPEND，近期距离样本均为远距。一次系统休眠成功后，面板会话从奇数变偶数，请求与已应用档位从低亮归零，电源通知数和 DSI 错误数未变，面板重新准备耗时约 250 ms。另一次距离订阅约 9 秒后释放。没有发现固定十秒关屏计时器。
- 对照 `cf370b0c5386` 的会话处理和 `d6e3d7555107` 的面板供电路径，MSM 系统休眠时临时停用显示桥也会清空会话并下电。`aodfix5` 在 s2idle 期间保留稳定 AOD 的面板状态和会话，恢复时跳过冷初始化。
- 主机还复现了独立的误判：`aodfix4` 在远距事件后静默、约 9.2 秒时照度从 60 降到 10 lux，约 10 秒时发出遮挡命令。本次取消仅凭照度隐藏时钟，沿用 `8359a1cd71ba` 的距离重订阅并增加一次延迟复测。仍需近距持续 500 毫秒，遮挡期间无恢复时限。
- 主机模拟覆盖无近距时光照突变、持续遮挡、移开恢复、高亮和低亮及遮挡状态下多次休眠、正常关屏和中断恢复。新镜像的实际显示、传感器唤醒、指纹和功耗待实机验证。
- 基于 `5b80715884be` 和国行 OS4.0.2.0.XNKCNXM 构建 6.18.70 `aodfix5` 调试版。`check-vermeer`、`check-board-off`、`verify-boot`、`verify-modules` 及 AnyKernel3 载荷回读通过，覆盖层内 AOD 客户端与本轮产物一致。缺少 `qemu-aarch64` 跳过帧历史并发测试。随包 SukiSU 模块有 66 个导入符号不在内核导出表内，未记录符号 CRC，尚未实机验证加载。

### N11 持续遮挡期间保持熄灭

- `aodfix3` 仅凭光感确认遮挡后，即使传感器没有新事件，也会在 30 秒时恢复时钟。主机模拟复现了这次定时恢复。
- `aodfix4` 删除该时限。光感和近距确认遮挡后，在同一 AOD 会话内等待新远距事件或符合条件的照度持续回升。模拟遮挡满 30 秒和 1 小时均保持熄灭，远距事件和照度回升两条恢复路径均通过主机测试。
- 基于 `5b80715884be` 和国行 OS4.0.2.0.XNKCNXM 重建 6.18.70 `aodfix4` 调试版，`check-vermeer`、`check-board-off`、`verify-boot`、`verify-modules` 及 AnyKernel3 载荷回读通过。缺少 `qemu-aarch64` 跳过帧历史并发测试。实际遮挡、移开和随包 SukiSU 加载待实机验证。

### N11 长时间显示后遮挡只降亮度

- 用户反馈 AOD 显示十秒以上再遮挡只会变暗。`8359a1cd71ba` 在光照骤降时重订阅距离传感器，原测试在重订阅后主动送入近距事件。在 `5b80715884be` 上按历史样本模拟时钟显示 15 秒、照度从 60 降至 10 lux、距离无新事件，亮度更新后没有待执行的关屏计时。该复现不能确认固件存在固定的十秒超时。
- `aodfix3` 对距离持续静默且照度骤降的情况增加限时遮挡判断，保留近距去抖和光照回升恢复。主机模拟覆盖重放远距、分段下降、短暂掠过、关灯、近距接管和超时恢复。阈值、休眠唤醒和实际面板表现待实机验证。
- 基于 `5b80715884be` 和国行 OS4.0.2.0.XNKCNXM 构建 6.18.70 `aodfix3` 调试版。主机 `check-vermeer` 通过，缺少 `qemu-aarch64` 跳过帧历史并发测试。`check-board-off`、`verify-boot`、`verify-modules` 及 AnyKernel3 载荷回读通过，覆盖层内的 AOD 客户端与本轮编译文件一致。另查随包 SukiSU 模块有 66 个导入符号不在内核导出表内，模块未记录符号 CRC，加载情况未验证。

## `38e7e07c7120` · 将原线 WoW 诊断移植到 SM8975

- 重新应用 `004e79dd025d` 的默认关闭诊断。保留新版链路恢复失败清理，跳过 M3 的决定单独保存，恢复时不清除其他调用者的禁止省电投票。noirq 在任一条件生效时保存 PCI 状态。
- 下方旧基线的时序、门铃与 TCP 测试结果仅供对照。合并后的诊断路径尚未实机验证。

## `c4780e57f200` · Kiwi 冷启动等待 CNSS Daemon 超时

- SM8975 首包在 OS4.0.2.0.XNKCNXM 上七模块已加载，控制节点存在。守护进程连接后立即断开，排队的 CalDB 备份进入 RDDM 复用路径并等待约 42 秒，随后 FW ready 超时，WLFW 内存响应报 `-107`。本次故障发生在启动阶段。
- Vermeer DT 没有 `caldb-rddm-reuse-supported`。CNSS2 让 RDDM 校准数据保存、恢复与 QMI 能力声明共用设备树和禁用位判断，保留正常校准和崩溃转储。新增测试覆盖支持位、禁用位、上传和下载组合。修复包 `a41b30f6bad1` 在同一 ROM 的 A 槽实测冷启动成功，七模块加载，BDF、RegDB 和 HDD 状态正常，STA 获得 IPv4，Android 网络验证通过。该包未包含后续移植的 WoW 诊断开关，尚未验证长时间待机。

## `9705b95360bb`、`627b8b03db7c` · Vermeer 外部 WLAN 切换至 OnePlus SM8975

- 以小米导入 `6ddb7823` 为三方基线，把 `5b80715884be` 上的板级差异回放到 OnePlusOSS `android_kernel_modules_and_devicetree_oneplus_sm8975` 的 `oneplus/sm8975_c_17.0_oneplus_16` 分支，固定 `b1a6ffbfd3a9feebc904fcbfbfd1226d2cd2b437` 的 `vendor/qcom/opensource/wlan/` Kbuild 子集。没有切换内核侧 PCIe、ACK 配置、ABI 或固件。
- 新版把模式 2 解释为 ALWAYS_ON，且 PM 通知仅覆盖 SCMI。Vermeer Kiwi 单独识别 pwrseq，恢复 HOST 链路语义、挂起时恢复互斥及唤醒后重放。延续系统 WoW 留 M0、WAKE#、L1 引用、DMA 隔离、受控 BAR 访问和运行时 M3。保留 HAL 写排空、HIF 中断门控、TX 过渡、早到 peer map 和 RX ADDBA 重放。
- 去除默认生效的 OnePlus 私有编译选项、事件、天线电源、延迟扩展、无 RSN 特例和两处无条件 BUG。沿用 ACK cfg80211 原型，保留 10 个密钥和站点回调的 netdev 检查、ROC 源地址拒绝及小米 NUD 模式 4 通知。无 AST 的普通 peer 在逻辑删除后才进入 INACTIVE。
- OS4.0.2.0.XNKCNXM、debug、KASAN、SukiSU 主机验证通过。226 项单元测试，7 个 WLAN 模块及 1077 项 CRC，22 个 EROFS 模块及 3012 项 CRC，173 个标签，关闭板级配置抽编 52 个对象。预编译 SukiSU 模块默认跳过符号及 CRC 审计。首包实机故障见上节，下文小米基线的待机结果不适用于本次构建。

## `004e79dd025d` · Kiwi 系统 WoW 恢复时序实验

- 基于 `5b80715884be`。旧故障样本中主机唤醒指示发送后约 293 ms 先报告 RDDM，随后 PMO 等待返回超时。该顺序无法确认断言起点。PCIe 的 `pld_exit_power_save()` 直接返回成功，启用 `HOST_WAKEUP_OVER_QMI` 会跳过 WMI，未提供实际 QMI 通知。
- 将跳过 M3 的决定与 `disable_pc` 投票分开保存。增加调试开关，在退出 M3 并释放总线锁后、恢复 HDD 前可选等待 450 ms，以观察此时是否已上报 RDDM。等待同时推迟 HIF 和 PMO，无法单独证明 WMI 是触发源。主机测试覆盖 noirq 保存 PCI 状态及投票不被改写。
- OS4.0.2.0.XNKCNXM、A 槽、6.18.70 v2 debug、vendor_boot SHA-256 前缀 `7ce3f6859955`。拔线熄屏后一次系统 WoW 挂起成功，APSS 累计睡眠增加约 91.4 秒，RTC 唤醒。以 M3 恢复完成日志为零点，+273.8 ms 出现 WAKE#，+285.8 ms 报 RDDM，+457.7 ms 才调用主机恢复，随后读出相同 cmnos 断言。本轮未发送 WMI host wakeup，排除其为本次崩溃的必要触发条件，断言实际发生时间仍未知。系统未重启，后续 phy0 -11。关闭两项实验开关后正常重启，Wi-Fi 恢复。
- 同一镜像默认跳过 M3，已建立 TCP 连接的首字节回显约 12 ms。拔线熄屏后，在约 238.35 秒的连续睡眠中发送第二字节，等候 160 秒未收到回显，WAKE# 计数不变，最终由 RTC 唤醒。恢复时 WMA 报 BPF_ALLOW，但未打印可核对的包头，无法确认该事件对应测试流量。整轮成功挂起 5 次，未重启，Wi-Fi 仍在线。插线期间的预试不计入结果。
- 两轮的长睡眠中 APSS 驻留增加，但 AOSD、CXSD、DDR 统计均显示零。需先核对计数来源和板级投票，再用相同拔线窗口的电量计差值评估底电；不能据此把待机耗电归因于 M0。
- 同一 `7ce3f6859955` 镜像，保持 M3 与恢复后 450 ms 延迟，单独关闭 RC0 自动 DRV 交接，once 为 0。约 47 和 28 秒休眠均恢复，随后 APSS 驻留增加 210.88 秒，RTC 唤醒。MHI 恢复后 366.6 ms 出现 WAKE#，378.6 ms 报 RDDM，466.1 ms 才开始主机恢复，仍为相同断言。LPASS 自动交接并非必要条件。未改动 PCIe L1 退出流程。
- 在受保护的 RC0 恢复路径增加可选执行环境、状态采样和 M0 请求前等待，用于比较链路激活与 MHI 状态转换的先后关系。模拟测试覆盖运行时 PM 跳过、等待期间关闭访问窗口、链路不可用时释放资源及正常恢复。
- 同一 ROM、槽位和内核，诊断版 vendor_boot SHA-256 前缀 `33656d870f99`。使用相同 2442 MHz 网络，关闭自动交接，保留恢复后延迟，增加采样与请求 M0 前等待。APSS 驻留增加 117.416 秒，RTC 唤醒。L1 退出后及 481.014 ms 后两次采样均为 AMSS/M3，第二次采样后 0.328 ms 主机和设备均为 AMSS/M0。相对 M0 后采样，+278.577 ms 出现 WAKE#，+290.568 ms 上报 RDDM，+479.642 ms 才开始恢复 HDD。仍为 cmnos_thread_patch.c:1170。设备在请求前没有报告 RDDM，且完成 M0 转换；不能证明固件线程在睡眠期间正常，也不能把 M0 请求与同步执行的门铃更新或 L1 抑制释放分开归因。
- 同 ROM、A 槽、2442 MHz，诊断版 vendor_boot 前缀 `135645e2225f`。保留 M0 前等待、HDD 前延迟、关闭自动交接。将 L1 恢复调用延迟约 900 ms。APSS 驻留增加 94.329 秒，M0 后 +300.342 ms 报 RDDM，+959.648 ms 才调用 L1 恢复。释放 L1 抑制并非必要条件。
- 同一镜像只增加 wake vote，APSS 驻留增加 126.021 秒。M0 后 refs=1、wake=1，+391.807 ms 报 RDDM，+479.642 ms 归还引用后 refs=0、wake=1，+959.636 ms 才调用 L1 恢复。两次均为 RTC 唤醒和相同 cmnos 断言。排除 M0 转换末尾立即撤销唤醒引用为必要条件，仍需区分唤醒门铃置位和其他写入。错误态不保证清除硬件唤醒门铃。
- 门铃诊断利用初始化已有的 CHDBOFF 和 ERDBOFF 读值，在 CNSS 寄存器访问锁内记录已发出的低字写入类别，锁外打印。不额外读取 BAR，不记录 DMA 地址，不改变门铃内容。
- 诊断版 vendor_boot 前缀 `4f5e20c56110`，沿用 L1 延迟且不增加 wake vote，门铃基址均已采到。三次正常恢复（APSS 驻留增量约 31.94、35.31、4.76 秒）与一次崩溃（100.86 秒）均记录 `W+ E0 E1 C21 W- E0`。C21 对应自动补充缓冲区的 IPCR 接收通道，窗口内未见 CMD 或 C20；未记录门铃值、逐次写入时间和设备消费进度。故障轮 M0 后 293.641 ms 报 RDDM，早于 L1 恢复调用，仍为相同断言。三轮实验均已关闭开关，失联后使用正常重启。

## Vermeer 拔线热复位与 Kiwi STA WoW 规避

- 根因实测：SN0/SH0/CN0 睡眠投票下限被放开（`vermeer_allow_*_idle=1`）时，拔 USB 进 s2idle 触发 SoC 直接热复位（不走 Linux `panic()`，`panic=0`/禁 lockup panic 后仍复现）。`board.config` 设 `bcm_voter_vermeer.vermeer_allow_{sn0,sh0,cn0}_idle=0` 后，Wi-Fi 关闭、`state1` 开启下拔线静置超 12 分钟未重启，`suspend_stats` 成功 9 次完整 s2idle，各核 `state1` 累计增加约 130–155 秒。内建参数权限为 `0655`，`metis.c` 补 `<linux/platform_device.h>` 修复编译。
- Wi-Fi WoW 崩溃链路：系统挂起时 `cnss_pci_suspend_bus()` 把 MHI 送进 M3（`CNSS_MHI_SUSPEND`）。正常 WoW 下前几次短睡眠（27–60 秒）退出正常，但连续睡到约 100 秒后主机发 `WMI_WOW_HOSTWAKEUP_FROM_SLEEP_CMDID` 时固件不发 wakeup_host_event，约 290ms 后 `cmnos_thread_patch.c:1170` 断言进入 RDDM；SSR 在 RDDM 下跳过 MHI RESET 并报 `RAMDUMP DOWNLOAD MODE is not a valid EE`（`err=-5`），恢复失败后 `phy0` 持续 `-11` 阻塞后续 s2idle。
- 已排除：关闭系统 WoW 调制 DTIM（`is_mod_dtim_on_sys_suspend_enabled=false`）、去掉 `WMI_WOW_FLAG_SYSTEM_SUSPEND_WOW`、PDEV suspend（`gSuspendMode=1`，与 MHI M3 冲突报 SYS ERROR）、PERST#/控制器硬复位恢复（链路卡 `PRE_DETECT_QUIET`/`POLL_COMPLIANCE` 超时，相关 `pcie-qcom.c`、`vermeer_pcie.h`、`cnss2/main.c`、`cnss2/pci.c` 改动已撤回）。
- 最终规避：`cnss2/pci.c` 的 `cnss_pci_suspend()` 对 `vermeer_rc0` 置 `disable_pc=true`（跳过 `cnss_pci_suspend_bus()`，MHI 留 M0），`cnss_pci_resume()` 还原；`suspend_noirq` 的 `disable_pc` 分支调 `pci_save_state()` 防 D3hot。保持正常 `gSuspendMode=2` WoW，休眠期 Wi-Fi 在线。
- 实机验证：拔线静置 38 分钟，`boot_id` 不变、`suspend_stats` success=24；系统 WoW 进出 29 次，最长连续睡眠 229.8 秒（另 189.3、182.7、124.5、123.4 秒等），`cmnos=0 / RDDM=0 / SYS ERROR=0`，Wi-Fi 保持连接可 ping。偶发 `cnss: Failed to suspend host driver, err=-11/-16` 为可重试挂起失败。另测 8 次入站 TCP SYN 探测未触发 WLAN 唤醒（期间持续 s2idle 120 秒、无 `WLAN WAKE#`，由 RTC 唤醒），推送场景的 WoW 唤醒待进一步确认。
- 主机验证：完整 `images` 构建、`verify-boot`、`verify-modules` 通过。

## Vermeer BCM 睡眠投票模块化（未提交）

- 将 `ee26385f41a0`、`47c57861d4aa` 和 `911938d12293` 涉及的睡眠下限、空闲参数和 MC0 合成投票判断移入 `bcm-voter-vermeer`。通用 voter 在聚合后和 SLEEP 提交时调用已注册的策略，RPMh 导出 `vermeer_cache_mc_floor`。
- 内建参数前缀由 `icc_bcm_voter.` 改为 `bcm_voter_vermeer.`。同步迁移 SN0、SH0、CN0 的启动参数，MC0 继续使用默认值 0。

## Vermeer 互连路径和调试开关（未提交）

- 将 `a3fe06ee9bdd` 引入的子节点查询改为标准 `of_icc_get()`。Metis 独立声明 DDR 路径，CPAS 父节点按名称提供 AHB 和三条 AXI 路径，子节点保留端口解析所需的数据。
- 将 `23bb803adc73` 的测试客户端跳过条件移到 DTS 根属性 `xiaomi,icc-disable-test-client`，保留统计和拓扑。同步日志由 `xiaomi,icc-log-sync-state` 控制。

## Vermeer IPCR 发送超时、故障下电串行化和 MHI 唤醒引用（未提交）

- 对照 ACK 6.18.70 的 QMI 发送和 QRTR 流控路径。发送时持有 WLFW 生命周期读锁和 QMI sock_lock，等不到 RESUME_TX 可能阻塞接收和销毁。Vermeer Kiwi 的 IPCR 信用等待与 WLFW socket 发送缓冲等待各设 1 秒上限。流控超时不清除待确认计数，确认请求发送失败会唤醒等待者。该时限是待实测的策略值，不是整个 QMI 事务的期限。
- 直接故障通知改用预分配的队列项交给 CNSS event_work。PM 期间暂存，POST 后仍由同一线程处理。异步重启中再次故障走终止清理，避免 recovery_work 与 event_work 并发下电。
- RC0 单独跟踪 force wake 持有者。DEV_ERR_NOTIFY 后允许配对释放，拒绝新请求。下电在 PM 锁内关闭入口，锁外等待最后一次释放。未排空则保留映射。MHI 发送完成及通道复位都归还上行引用，下电后记录残留 pending_pkts、dev_wake 及 RTPM_ID_MHI 获取和归还次数，不强制清零。
- 本轮 26 项 Python 静态检查及两项 Git 差异检查通过。未编译或上机，既有有线日志未证实发生上述死锁或计数泄漏。

## Vermeer CNSS 同步事件、WLFW 事务与异步重启（未提交）

- CNSS 事件工作线程拒绝向自身同步投递，避免等待唯一的消费者。上电完成量在投递前重置。固件启动超时采集工作线程栈时在事件锁下取得任务引用，工作线程退出前清空指针。
- WLFW 的 30 处事务从初始化到等待或取消持有读侧保护。断连重建与最终销毁串行执行，先排空事务，再停止 RX 工作，避免 NET_RESET 在释放期间替换 socket。4 处以毫秒传入的等待统一转换为 jiffies。旧 debug 配置 HZ=250，默认 10000 毫秒原先会被当作 10000 jiffies。该差异不能解释为实机已发生的超时。
- 统计请求成功取得的 RC0 runtime PM 引用在 FW_DOWN 或 WLFW 断连后仍需归还，重新上电保留未配对计数。get_station 依据本次请求配对 get/put。
- Kiwi 异步重启期间 PM PREPARE 返回忙，直到 FW_READY 和主机重初始化完成或失败清理结束。复用 60 秒恢复时限，经事件队列按先后处理超时与 FW_READY。超时处理依赖队列继续运行，不能解开已阻塞的工作线程。
- 只做源码与静态测试，未编译或实机验证。已有待机日志没有给出 CNSS 自等待或 QMI 销毁竞争的直接证据。

## Vermeer IPCR 重建与 CNSS 恢复互斥（未提交）

- 有线待机样本可确认 IPCR 早期恢复失败，未见 QMI 超时或阻塞任务栈。QRTR 单目标流控上限为 10，发送可能在 QMI 应答计时前等待。该计数不等于待发队列长度。
- 仅 vermeer Kiwi 实际拆除通道时，在端点锁下隔离发送，重置流控并唤醒等待者。跨复位的旧发送返回 ENETDOWN。父设备恢复后才重建通道，接收缓冲补齐前保持离线。保留 M3 通道时不清计数。复位有待确认计数时限频记录 flow pending 和 high_water_flows。
- CNSS 用 event_lock 串行判定 PM 与恢复处理入口。处理期间拒绝本轮休眠，PM 期间合并同原因故障并请求唤醒，POST 后再提交。通知回调不等待工作完成。只做源码检查，尚未编译或验证实机复位。

## Vermeer WLAN 休眠期间的发送超时（未提交）

- 同一批有线 ADB 采样的 15 次 wlan0 TX 超时都在 WoW 进入与总线恢复成功之间。真机 DIAG 和 LOOPBACK 没有绑定驱动。未发现这些超时触发固件恢复或 panic 的证据。
- HDD 在 PMO 拒绝休眠时撤销停队，暂停失败则提前退出。STA 和 SoftAP 在 cfg80211 休眠与恢复回调期间跳过 DP 超时处理，覆盖停队早于挂起标记和恢复清标记早于开队的窗口。保留网络核心 watchdog。尚未编译或上机验证。

## Vermeer IPCR 在 M3 中保留 QRTR 通道（未提交）

- OS4.0.2.0.XNKCNXM、6.18.70-android17-6-4k-vermeer-v2 有线 ADB 采样。5 次 RTC 和 1 次电源键唤醒到 IPCR resume_early 失败相隔 10.053–10.173 秒，另有一次 late suspend 中止。共 14 次通道复位失败、7 次早期恢复失败、15 次 WLAN 发送队列 watchdog。运行模块未提供 srcversion，无法逐字节确认与工作树一致。
- 核对 ACK 6.18.70 net/qrtr/mhi.c、MHI host 和当前 CNSS。M3 时 CNSS 阻断 MHISTATUS，读取失败会被 QRTR 当成需要拆除通道。仅匹配 vermeer RC0 的 CNSS Kiwi，依照受锁保护的 M3 状态或 RC0 隔离状态保留通道，resume_early 配对跳过重建，父设备继续负责退出 M3。未解除 BAR 保护。
- 只做源码检查，未编译或实机验证修改。该记录定位唤醒延迟，未确认重启原因。

## Vermeer 持续失联时的 s2idle、MHI 故障与 HAL 调度（未提交）

- 核对 6533b7618f7c、当前板级 DTS、ACK 6.18.70 的 PCI PM 和 DesignWare 子总线映射。RC0 的 1 MiB 配置窗口使用 iATU，配置访问受 link_up 检查。下电失败后允许串行事件再尝试一次隔离或恢复。只有 WLAN 主机停止、PERST# 保持并读回、配置和 BAR 阻断、控制器工作及唤醒引用满足检查时，才允许隔离状态下的 s2idle。保留 DMA 映射、主控投票和复位，不报告 WoW/M3。noirq 仅在内存中加载并丢弃探测快照。deep、原生 ECAM 及隔离未确认时仍拒绝该路径。
- Kiwi RDDM 超时改用缓存状态提交恢复事件。合并同一轮 MHI 故障，事件投递失败归还标记，保留原有单次自动重启限制。已收到 SYS_ERROR 且等不到 RDDM 时按固件致命故障处理。固件出错时通过受检查的 DMA 停止流程强制关闭 MHI。
- HAL 合并待执行的工作通知，保留 4 ms 批次预算，争锁后在唤醒引用外退避 50–100 微秒，成功出队才计入延迟分布。退避参数仍需实机标定。
- 本轮通过 15 项 Python 源码检查和有限交错模型及两项 Git 差异检查。未编译、未执行 C 桩或实机验证。隔离时的实际待机功耗、恢复成功率和吞吐变化尚无测量结果。

## Vermeer PERST# 失败重试与 HAL 队列排空（未提交）

- 对照 6533b7618f7c、ACK 6.18.70 MHI 和当前暂存的 RC0 恢复路径。复位失败后记录已读回确认的 PERST#，下一次串行电源事件重新核对隔离、时钟、GPIO 和本地链路状态。已保持复位的端点可继续训练，首次复位仍要求持续 Detect。未确认隔离或链路恢复时不释放 DMA 映射，系统休眠仍可能被拒绝。
- Kiwi 延迟写与时间同步共享 ECAM 的控制器唤醒引用机制，等待 M0 时不持有 bus_lock。单次等待设为 50 ms，工作线程每批至多一轮队列，完成每项后检查 4 ms 预算。两者为本轮选择的试验参数，未做实机标定。争锁时保留队首并在释放唤醒引用后有限重试，原子交换保证外部锁下的更新不会被旧写入清除。
- 11 项 Python 源码检查及 1 项双生产者队列模型通过。模型只覆盖成功唤醒下的有限交错，不验证真实硬件、内核调度或锁依赖。按要求未编译。

## Vermeer RC0 失联复位与 Kiwi M0 寄存器写入（未提交）

- 核对 6533b7618f7c 的 HAL 及 ACK 6.18.70 的 mhi_pm_m1_transition。已有唤醒引用时仍可短暂进入 M2。Kiwi 的 SRNG HP/TP 和 DP TX 强制刷新统一排队。工作线程保留 L1 退出请求，在总线锁外同步请求 M0，实际写入时在 MHI 状态读锁下复查，避免在锁内再次申请唤醒。每批最多处理一轮队列。
- 已隔离的旧实例在后续 CNSS 电源事件中重试停止 DMA。只有主控访问已恢复、端点处于 D0 且根端口多次采样均失联并处于 Detect 时才尝试 PERST#。重新训练后验证配置快照、BME 和 BAR0，再检查 DMA。失败保留隔离，复位后的失败尝试重新拉住 PERST#。没有修改正常休眠的复位策略。
- 仅运行 8 项 Python 源码检查和差异检查。未编译，未实测 PERST#、吞吐、漫游、待机及唤醒，无法据此判定故障已消失。

## Vermeer ECAM L1 退出保护与 DMA 隔离恢复（未提交）

- kiwi_v2 的 HAL 延迟写和 CNSS 时间同步共享 RC0 退出请求。首个使用者检查链路，最后一个释放保护。工作线程申请失败时保留队列，下一轮 HIF 排空可重新调度。仅剩延迟写超时时返回错误，阻止本轮休眠。
- 下电先阻止新申请，再在总线锁外等待。DMA 停止失败时保持 BAR 隔离和映射，后续 CNSS 电源事件仅在运行态和链路可验证时重试。确认停止后完成旧实例下电，清除窗口缓存，再允许正常冷启动。同步下电事件返回实际错误。持续失联或下电中途失败仍可能阻塞恢复。
- 仅进行源码顺序检查，未编译或实机验证，尚不能确认待机复位根因。

## Vermeer HAL 休眠写入和强制下电失败处理（未提交）

- 对照 6533b7618f7c 的 HAL、ECAM 及 ACK 6.18.70 的 MHI 清理顺序。单独解析 kiwi_v2_defconfig 得到 FEATURE_HAL_DELAYED_REG_WRITE=y。Vermeer 独立 MSI 路径在 HIF 排空后以原子计数阻止新直写和工作线程进入，普通恢复时重新调度合并写入。队列按环总数和一个正在完成的槽位向上取整到 2 的幂，先记账再发布。设备状态查询返回负值时不写 BAR。
- RC0 强制下电前无法确认总线主控关闭或事务排空时，保留 MHI 映射、阻断访问并向上返回错误，阻止继续反初始化或自动重新上电。此时 WLAN 可能持续不可用，系统休眠也可能被拒绝。仅 PCI 驱动解绑时由 RC0 尝试保持 PERST#，不在正常待机和恢复中使用。若复位也失败，跳过显式释放固件与 MHI 一致性缓冲区，解绑仍需停止 MHI 子设备和回调，无法保证通道映射全部保留。
- 仅执行配置解析、四项 Python 源码顺序测试和差异检查，未编译和实测。尚未验证故障时在途 DMA、共享中断路径和复位信号。

## Vermeer Kiwi 独立 DP 中断与 MHI 强制下电（未提交）

- 复核 6533b7618f7c 引入的 PCIe HIF 与 ACK 6.18.70 MHI。CE 屏蔽不包含独立 DP 向量，IRQF_NO_SUSPEND 允许排空后重新调度 NAPI，HAL 可直接访问 BAR。RC0 多 MSI 且允许链路休眠时，在排空前同步屏蔽已注册 DP 向量，失败回滚，恢复时延后到 HIF 普通阶段解除。保留 WAKE、单 MSI、INTx 和链路常开路径。卸载时先阻止仍注册的独立 DP 向量调度，再停止 NAPI。
- MHI 强制下电跳过设备复位。RC0 在 PM 锁外同步取消时间同步任务、启动调试和 RDDM 定时器，强制下电前阻断 MHI 寄存器回调，对可达端点在 L1 退出保护下清除总线主控、回读并等待未完成的非发布事务。无法确认时记录错误并继续原有清理。事件 IRQ、tasklet 和状态工作仍由 MHI 核心在下电过程中停止。仅验证源码顺序，未编译或实测，未证明所有 DMA 写入均已完成。

## Vermeer RC0 MHI 访问与关机互斥复查（未提交）

- ACK 6.18.70 的 mhi_pm_m3_transition 先发布 M3，CNSS2 休眠位随后设置。RC0 寄存器回调在受保护唤醒窗口之外同时检查两者，不在回调内重取 pm_lock。系统与运行时总线 PM 入口断言持有 bus_lock。
- 关机时在 bus_lock 内标记 POWERING_OFF，释放后再调用等待 MHI 工作队列的下电操作。仍处于 CNSS 休眠或链路不可访问时走强制下电，休眠位保留到下电完成。仅静态复核，未编译或实测，尚不能认定为复位根因。

## Redmi K70 Vermeer 原厂 L1 退出路径复核（未提交）

- 以 [Vermeer 原厂 PCIe](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/53ef33eacdc4f7ac737451e4cfc91963d59e3956/drivers/pci/controller/pci-msm.c#L7465-L7572) 和 [Vermeer 原厂 CNSS2](https://github.com/MiCode/vendor_qcom_opensource_wlan/blob/2edfe76d29405039f4e441a5607ecc50b721cbdf/platform/cnss2/pci.c#L1797-L1811) 为准。原厂 DRV 快速恢复临时清根端口 LNKCTL.ASPM_L1，普通 MHI 恢复不走该分支。该差异不能证明硬件在所有唤醒情形下都必须清位。
- 当前 RC0 由主机负责 LPASS 交接，CNSS2 配对使用普通 MHI 休眠和恢复。先获取 pm_mutex，再申请 L1 退出，端点配置探测后复核 PARF 请求。保留 ACK 的 LNKCTL 与 ASPM 缓存管理。按要求仅做静态检查，未编译或实测。

## SM8550 RC0 唤醒状态与 L1 回滚复核（未提交）

- 对照 [小米 fuxi](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/pci/controller/pci-msm.c#L2933-L2944) 和 [socrates](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/socrates-t-oss/drivers/pci/controller/pci-msm.c#L7158-L7217) 的同平台代码。RC0 通过 PARF_LTSSM 偏移 0x1b0 低 6 位检查 L0 或 L0s，并检查训练使能位。端点配置读取前后均检查本地状态。保留 ACK 对 LNKCTL 的管理，没有复刻下游直接改动根端口 ASPM 的操作。仅设置 PARF 请求能否唤醒已进入 L1.2 的端点仍需实机验证。
- 驱动设置 REQ_NOT_ENTR_L1 时记录归属，清除后回读，最多尝试三次。恢复失败保留待处理标记，在后续唤醒收尾或主机休眠前重试。若持续失败，主机休眠可能返回错误。CLKREQ 回收排除全一读值，失败保持访问阻断。MHI 单次寄存器访问和窗口关闭共用叶锁，panic/NMI 不等待锁。
- 本轮只检查寄存器定义、源码顺序、测试脚本语法和 Git 差异。新增的状态、故障注入和并发回归用例尚未编译执行，未取得现场 SError 栈。

## Kiwi 从 M3 唤醒时确认 RC0 已回到 L0（未提交）

- 对照 6533b7618f7c 的 CNSS2 路径及 ACK 6.18.70 的 __mhi_pm_resume。MHI 在请求 M0 前先读取 MHISTATUS。单次 PCI 配置读取不能阻止紧接着的 L1 重入，D0 也不能说明 MHI 已退出 M3。
- 仅对 Vermeer RC0 的 17cb:1107，在恢复期间临时设置 PARF_PM_CTRL 的 REQ_NOT_ENTR_L1 并回读，检查端点配置可达，再轮询本地 LTSSM 等待 L0。20 ms 为轮询上限，未包含 PCI 配置事务及 MHI 等待。失败时不进入 MHI，结束时仅撤销本次设置的位。主机 noirq 和 MHI 唤醒互斥，竞争时不等待。CNSS2 在 M3 期间限制寄存器回调，调试总线命令使用 bus_lock。
- 本轮按要求未编译、未运行含 C 编译步骤的主机测试。已检查关键源码顺序、符号声明、测试脚本语法和 Git 差异。未取得复位现场，硬件行为和休眠功耗待验证。

## RC0 恢复与 MHI 唤醒检查（未提交）

- 对照 6533b7618f7c 的 RC0 交接流程。交接失败时主机可能没有配对的恢复回调，回滚后需在本地时钟恢复且链路检查通过后才能解除阻断。链路检查同时要求 DLLLA 置位和 LT 清零，避免在训练期间放行。该检查不能证明已经退出 L1SS。
- CNSS2 在 HIF 清除链路挂起标记和运行时恢复前检查 RC0 阻断、D0、链路与设备断开状态。保留普通恢复阶段的端点配置读取和 MHI 状态等待。设备报告 vermeer-v2 与 s2idle，未取得故障时的链路状态。按要求仅做静态顺序、语法与差异检查，未编译或实测。

## 无线主机测试迁移至 Kiwi（未提交）

- 当前工作树已移除旧 ath12k 和 mac80211 板级扩展，旧测试提取不到目标函数。改用 Kiwi 实际的 PNO 启停和计划转换、扫描终止事件分类、HTT 元数据对齐函数。保留板级路由监控、唤醒包过滤和 PCIe 链路恢复测试，新增 WAKE# 异步恢复和 CNSS2 noirq 访问保护测试。串口检查与当前 ttynull 配置同步。
- 当前工作树运行 `make -f build.mk check-vermeer` 通过 196 项 Python 测试、8 个脚本、10 个配置片段及 ACK 对照。仅做主机检查，未构建镜像。新提供的启动片段显示固件经 ueventd 加载后 QMI 连通，缺少上一轮 PM 阶段和复位前的休眠记录。

## 恢复保留 ABL 的 GENI 串口静音参数（未提交）

- **现象与实机证据**：国行 OS4.0.2.0.XNKCNXM、B 槽。`6.18.68-android17-6-4k-vermeer-v2` 运行期间无 ANR；刷入包含 `4511ecdf3199` 的 `aodfix1` 与 `aodfix2` 后均出现屏幕无法点亮、电源键/触控无响应和 ANR 级联（`PowerManagerService`、`SensorService`、`gxzw_touch`、`PointerEventDispatcher0` 及相机看门狗中止）。两版 ANR 均见 `sensors-service.multihal` 卡在 `close_lookup_sock_fd -> synchronize_rcu_expedited` 的 `D` 状态（`aodfix2` 中 `systemui` 另有线程卡在 `expand_files`/`synchronize_rcu_expedited`），`rcu_exp_gp_kthread_worker` 占用 43%–53% CPU；15:23:41 发生重启，`bootreason=reboot`、pstore 为空、`/data/unencrypted/kmsg_panic_1.txt` 与 `/metadata/kmsg_panic_1.txt` 均为 0 字节，未捕获 panic。重启后显示、AOD、屏下指纹与电源键恢复正常。
- **根因**：`4511ecdf3199` 在 `drivers/platform/xiaomi/vermeer/boot.c` 中过滤了 ABL 传入的 `qcom_geni_serial.con_enabled=0`，撤销了 `ca0517bc163f` 的运行期串口静音保护，使 `ttyMSM0`（传统同步控制台，`con_enabled=Y`，`console_loglevel=4`）在运行期持锁禁本地中断同步发送 `<0>`/`<3>`/`<11>` printk。实机 `aodfix2` 在运行 651.72 秒时，达标输出 3,059 行（574,427 B，按 115,200 波特率估算约 49.86 秒 UART 发送），`init: Control message` 间隔 17.4–23.0 ms、`IQspmhal` AVC 突发间隔 20.9–21.8 ms，直接阻断 CPU 响应 IPI，触发 `csd_lock` 空转并拖慢 `synchronize_rcu_expedited()`。`aodfix2` 同时开启 `kasan=on kasan.mode=sync`，可能放大额外开销；`smcinvoke` 的 `qtee_shmbridge_deregister` 在 `compat.c` 中为返回 0 的桩实现，已排除该处 `-EBUSY` 死循环。
- **修复**：从 `drivers/platform/xiaomi/vermeer/boot.c` 移除 `qcom_geni_serial.con_enabled=` 过滤逻辑，保留 `kasan=*`、DMA 和性能 governor 过滤、`alt_pstore` 以及 `board.config` 中的 `console=ttyMSM0,115200n8 earlycon`（`a9c000.serial` 继续绑定以完成 `sync_state()`，earlycon 仅覆盖早期启动，Oops 与 panic 仍绕过 `console_enabled` 同步输出）。更新 `vendor/xiaomi/vermeer/scripts/test_alt_pstore.sh` 断言 `boot.c` 不再过滤 `con_enabled=` 且 `qcom_geni_serial.c` 保留 Oops/panic 输出旁路，并同步更新 `README.zh-CN.md` 和 `README.md`。
- **验证（主机侧，未刷机）**：`make -f build.mk check-vermeer` 与 `git diff --check` 通过（162 项 Python 单测通过、1 项跳过，8 个 shell 契约测试、175 项配置覆盖及 ACK 基线 `5286e61c8c8e87c6ba1116c7b70bfe55185b71e4` 与 20 个共享路径）。使用同版 OS4.0.2.0 ROM 输入在独立目录 `out/confix1-debug-sukisu` 构建默认调试版 SukiSU 包（`6.18.70-android17-6-4k-vermeer-confix1`，日志无 warning/error；构建包含工作树中既有的未提交 `aod.c`/`config.mk` 修改）。`verify-boot verify-modules` 通过（15 个 EROFS 模块、1935 项符号 CRC，沿用 `--skip-ksu-symbol-check`）；`.config` 含 `CONFIG_SERIAL_QCOM_GENI_CONSOLE=y`、`CONFIG_XIAOMI_VERMEER_ALT_PSTORE=y`、`CONFIG_KASAN_HW_TAGS=y` 及 `kasan=on kasan.mode=sync`；`vmlinux` 不再含 `ABL GENI console mute arguments`，保留 `ABL KASAN boot arguments`、`qcom_geni_serial.con_enabled`、`vermeer_alt_pstore_mount` 和 `vermeer_alt_pstore_panic`。产物 `AnyKernel3-vermeer-debug-sukisu.zip`（47,611,291 B，SHA-256 `4008852d29e47d8c2c8169b7b86b75e993a7e772da2912e22b61a8ec5dde70d1`），`boot.img` `f021643f715ab2c0e33ae8ba5156219af851630145a8ecf39cbb0631f7f2709d`，`vendor_boot.img` `129f7cd517126508965479145c2246e13d237e19035c59eeced18746697286d2`，`init_boot-sukisu.img` `7c8e6a73654ed38224d5a06c4b49954f3f30666570874f037f9a7af50832284f`。
- **未覆盖风险**：尚未刷入或实机验证；刷入后需确认 `/sys/module/qcom_geni_serial/parameters/con_enabled` 为 `N`、运行期无 `Vermeer: ignored ... GENI console mute` 日志，且待机与开关屏不再出现上述 RCU/ANR 卡死。运行期 `K70PRE` 等调试日志及 `init` 对缺失服务的报错仍会进入内核日志环与 `logd`，本轮未改。

## 6.18.70 构建参数与内置 KASAN 状态（未提交）

- 核对 `4511ecdf3199` 和 `f92081e2dfb0` 的配置脚本时发现，DDK 构建固定追加 `kasan=off`。本轮指定 `VERMEER_KASAN=1` 后，`vermeer.requested` 和 `.config` 仍为关闭。现按开关生成启动参数，并检查最终值。

## N11 遮挡后距离状态停滞（未提交）

- OS4.0.2.0.XNKCNXM、6.18.68 `aodfix1`（`cdedf5c3861b`，6.18.70 对应 `f92081e2dfb0`） 实机仍在 DOZE_SUSPEND，距离订阅存在，最后一次距离事件为近，光感已回到约 70 lux，面板仍为 `applied=3` 且 `errors=0`。另一轮时钟显示超过 15 秒后，光感从约 60 lux 降至约 10 lux 再恢复，未见对应的近距事件。无法据此确定固件是否存在固定十秒超时。
- 光照骤降时重新请求距离初值，光照持续回升时解除滞留的遮挡。主机模拟验证状态机，距离初值、暗处和休眠表现待实机确认。

## N11 全天显示五分钟后暂停（6.18.68 验证版本 `cdedf5c3861b`）

- 国行 OS4.0.2.0.XNKCNXM、内核 `6.18.68-android17-6-4k-vermeer-v2`，全天显示开启且未遮挡。只读检查时 MiuiDozeService 请求 OFF，面板已下电，低功耗命令错误为零。最近一次标准距离订阅正好持续 300 秒，距离报远，NonUi 为 0，最近十次 Aod Wakeup 均为 3。系统闹钟统计中存在 BrightnessOffAlarmTimeout。
- 实机与本地同版 MIUIAod.apk 哈希一致。MiuiDozeScreenBrightnessController 收到 3 会安排 300000 毫秒后检查并暂停显示，5 选择低亮并取消该定时。覆盖层只转换专用传感器的 3 档。此次没有修改系统设置或应用。
- `cf370b0c5386` 的客户端收到近距立即写入遮挡，`9e8b919f0eb7` 的面板序列会实际关闭显示。增加近距去抖和可见亮度写失败后的限次重试。用户确认 `aodfix1` 在无遮挡时超过五分钟仍显示。遮挡与移开后恢复另行排查。

## Kiwi 待机交接复查与跨启动日志（未提交）

- 对照 03b58940597c、0fc29e9da988 及 OS4.0.2.0.XNKCNXM 的报告。两个文件槽均已预打开，挂载 pstore 文件系统也已成功。板级 DT 缺少 ramoops 后端所需内存。历史 5.15 的探测错误不能证明本次复位原因。
- 用 memblock 分配 4 MiB no-map 区域，按分配结果注册 ramoops，末尾独立预留 256 KiB 给阶段字和 panic 尾部。设备休眠期间跳过文件 I/O，保留普通任务直接写入，重启后按长度和 CRC 校验未落盘记录。跨启动保留取决于固件和内存布局。
- CNSS2 在 HIF 的 suspend_noirq 前再次检查 M3、唤醒和待发包。状态失效时提前中止。RC0 交接、回收、解除访问限制及 CNSS2 恢复各阶段只记录进度，保持原有时钟、链路检查和 PCI 核心配置恢复顺序。
- kiwipm2 主机验证通过 30 项专项测试、52 个关板对象、启动布局、7 个 WLAN 模块的 1000 个 CRC 和 22 个 EROFS 模块的 2935 个 CRC。System.map 确认板级注册介于 ramoops 和 arm64 资源占用之间。现有暂存的无线改动导致 4 项旧 Python 测试和 test_wifi_wow.sh 失败，在 0fc29e9da988 隔离应用待机和日志改动后 194 项测试及脚本通过。使用输出目录的构建规则启用同步 KASAN。预置 SukiSU 的独立严格检查未通过，内核版本及 66 个符号不匹配。尚无本轮实机结果。

## Kiwi RC0 运行时唤醒与系统休眠交接（未提交）

- 2026-12-26 09:53 的 OS4.0.2.0.XNKCNXM 报告来自 A 槽，启动计数 523，内核后缀 kiwi70r3。重启原因记录为 reboot。重启后系统休眠成功和失败计数均为零，有 45 条 WLAN 运行时唤醒记录。板级转储的历史 panic 属于 5.15，未取得本轮复位前的调用栈，无法确认故障原因。
- 对照 0fc29e9da988 的 CNSS 接入。RC0 使用板级 WAKE# 取代 CNSS 自带 GPIO 处理后缺少异步恢复请求。仅在端点正在或已经运行时休眠时请求恢复，避免在硬中断睡眠或触碰 BAR。设置 DPM_FLAG_NO_DIRECT_COMPLETE，确保 PCI 核心调用 CNSS 系统休眠流程。若运行时 M3 尚未退出则中止本次系统休眠，避免重复挂起。保留运行时 PM、s2idle 和 GPIO 限时唤醒。
- kiwipm1 主机测试覆盖运行时电源状态与唤醒策略组合。当前工作树 30 项 Kiwi/WLAN 测试及 52 个关板对象通过。现有无线核心暂存改动在应用本修复前后均有四项 ath12k 测试报错。单独在 1e3e66a40a8a 应用本修复时 188 项主机测试和专项检查通过。待实机验证。

## Vermeer 外部 Kiwi v2 与 RC0 待机交接（未提交）

- 起点为 main `78588754e242`，ACK 6.18.70 `8591b9b10dc0` 和压缩提交 `5286e61c8c8e` 均对应树 `5b5ecc4ae439bc2a49cdcebcc586d317bd661ec8`。核对 `5c76ef9accfd` 的 M3 链路检查。与 new-wifi `a88a74ce39e5` 的控制器、ASPM、probe 和 pwrseq 差异没有移入。无对应复位现场，不能认定唯一根因。
- 按 MiCode `36df473046706a5259942e1bf7222108dbbb860f` 的 Git blob 校验归档。以该版本为 WLAN 底稿，对照本地 `e370058bb5b4` 中的 CNSS、HDD、漫游、HAL、加载及主机测试适配，保留小米私有功能和 Kiwi v2 所需硬件头，规范导入文件空白。ACK 6.18.68 到 6.18.70 的 cfg80211.h 无差异。用原型匹配的包装函数适配 ops，保留严格 CFI 和命名空间校验。没有厂商 hwid 接口，国行构建按驱动 NUD 通知配置处理，其他地区未验证。
- 控制器只在 Vermeer SM8550 RC0 联网 M3 的 s2idle 路径交接。端点先停时间同步、经 HIF 和 MHI 休眠，late 阶段在 pm_lock 下检查 M3、唤醒引用和待发包，释放锁后保存配置。保留 D0 时由 PCI 核心恢复配置，不能用链路 UP 代替 MHI 恢复。运行时 PM 在 bus_lock 外取得 QMI 使用引用。板级 pwrseq 独占共享供电。
- RC0 子设备 noirq 完成后发布访问阻断标记；链路查询在读 DBI 前检查标记，全一状态不能算 DLLLA。LPASS 交接失败时仅在时钟恢复后解除阻断，恢复阶段先取回时钟并确认链路。失败后保留阻断，避免 CNSS、MHI 和下游配置探测误读。此时可能需要重启才能重新使用无线设备。该保护不能覆盖任意异步物理掉链或证明所有并发路径无竞态。
- 以 OS4.0.2.0.XNKCNXM 构建 release ThinLTO + SukiSU，版本后缀 kiwi70。核对该 OTA 的 modem 分区含国行板文件和法规库。193 项主机测试及专项检查、52 个关板对象、三镜像布局和 172 个 SELinux 标签通过。22 个 EROFS 模块、2934 项 CRC 通过，其中 WLAN 7 个模块、999 项 CRC。AK3 清单与 XZ 解压载荷通过。仓库预编译 SukiSU 为 6.18.65，额外严格检查发现 66 个符号未导出，名称可在 System.map 找到，缺少 CRC 记录。尚未实刷，加载、功耗、漫游和长期稳定性待验证。

## 修复 alt_pstore /data 槽位在 vold 挂载与 SELinux 下未生效（bugreport-vermeer-2026-12-26-07-40-47）

- **问题**：07:40 bugreport 显示内核命令行已为 `kasan=on kasan.mode=sync`，`Vermeer: ignored 1 ABL KASAN boot arguments` 与 `... GENI console mute arguments` 均生效，WLAN 正常；但启动日志只有 `Vermeer alt_pstore: armed /metadata/kmsg_panic_1.txt`，`/data/kmsg_panic_1.txt` 不存在。根因是 `/data` 由 `vold`（pid 429）挂载，而 `mount.c` 把 `vermeer_alt_pstore_mount()` 放在 `task_pid_nr(current) == 1` 分支内，`/data` 挂载回调从未调用；同时设备 SELinux 策略中没有任何域被允许在 `/data` 根目录 `system_data_root_file` 执行 `file:create`（`vold` 仅有目录级 `create/add_name/write` 等权限），因此不能在 `/data/kmsg_panic_N.txt` 直接创建普通文件。
- **修复**：`drivers/platform/xiaomi/vermeer/mount.c` 将 alt_pstore 的 F2FS `/data`、`/metadata` 挂载回调移出 PID 1 判断，使 `vold` 挂载 `/data` 时也会 arm；`drivers/platform/xiaomi/vermeer/alt_pstore.c` 把 `/data` 槽位目录改为策略允许 `vold` 创建/写入且符合 `/data/unencrypted(/.*)?` 上下文的 `/data/unencrypted`（`/data/unencrypted/kmsg_panic_1.txt` 到 `kmsg_panic_10.txt`），`/metadata/kmsg_panic_1.txt` 继续作为回退。挂载函数先保存挂载进程凭据再预打开槽位，预打开失败或文件被 unlink 时 panic 路径使用保存凭据与 PID 1 根目录现场创建；同步修正 Kconfig help 缺失文本、契约测试与 README。
- **验证（主机侧）**：`make -f build.mk check-vermeer` `rc=0`（163 项 Python 单测、8 个 shell 测试含更新后的 `test_alt_pstore.sh`、179 项配置覆盖/10 片段、ACK 树与 20 个共享路径）；`./build.sh --debug --sukisu OUT_DIR=out/wlan515-c KBUILD_BUILD_VERSION=v2` `rc=0`，构建日志无 warning/error，`vmlinux` 含 `/data/unencrypted/kmsg_panic_1.txt` 与 `/metadata/kmsg_panic_1.txt` 字符串；同参数 `verify-boot verify-modules` `rc=0`（22 个 EROFS 模块与 2869 项符号 CRC、A/B 与 Boot Control、OTA init_boot 首阶段 fstab/模块列表、启动布局全部通过）；`git diff --check` `rc=0`。产物 `AnyKernel3-vermeer-debug-sukisu.zip`（45,306,236 B，SHA-256 `6ee01501fededffcbf00a31fbf3481d4f9283eb9708268b8427ee6c314421885`），`boot.img` SHA-256 `7bcd68ea4e237fe55dc3047805d77f93b4d754cc84b361cb22bcf167ea2578b9`，`vendor_boot.img` `f1ef458b0621d1b67967f6ca3465006e17673f9476048b03c1e072809eeedb6b8`，`init_boot-sukisu.img` `1443fc462a38d3ad2732d360c43d1b45fe0efac28d1a80c4be13bdffe8ef5b09`。
- **未覆盖风险**：尚未刷入并重启设备验证；刷入后需确认启动日志同时出现 `Vermeer alt_pstore: armed /data/unencrypted/kmsg_panic_1.txt` 与 `armed /metadata/kmsg_panic_1.txt`，再验证 panic 写入与槽位轮转。旧的 `/data` 根目录槽位不再使用。
## 修复 ABL 参数覆盖 KASAN 与 GENI 串口静音（bugreport-vermeer-2026-12-26-07-00-30）

- **bugreport 结论**：设备已运行 `6.18.68-android17-6-4k-vermeer-v2`，`/proc/cmdline` 显示内置 `CONFIG_CMDLINE` 后拼接了 ABL chosen `bootargs`。ABL 尾部带 `kasan=off`，覆盖内置 `kasan=on kasan.mode=sync`（`early_kasan_flag()` 后解析者生效），虽然 `CONFIG_KASAN=y`、`CONFIG_KASAN_HW_TAGS=y` 且 cmdline 含 `kasan=on`，运行时 KASAN 实际处于关闭状态。ABL 尾部还带 `qcom_geni_serial.con_enabled=0`，使 `console_enabled=false`，`qcom_geni_serial_console_write()` 在非 oops/panic 路径直接返回，普通实时 printk 被静音（只有 earlycon 阶段有输出），这是串口实时日志未生效的原因。`/metadata/kmsg_panic_1.txt`（ino 92）已由 alt_pstore arm 创建，说明 10 槽位路径生效；普通应用访问被 SELinux 以 `unlabeled` 拒绝属正常权限边界，读取需 root/adb。
- **修复**：`drivers/platform/xiaomi/vermeer/boot.c` 的 `vermeer_filter_bootargs()` 在合并 ABL 参数时新增两类过滤：
  - 过滤全部 `kasan=` / `kasan.*` 令牌（以空格覆盖），KASAN 开关与模式只由内置 `CONFIG_CMDLINE` 决定：默认 debug 为 `kasan=on kasan.mode=sync`，普通版为 `kasan=off`。
  - 过滤 `qcom_geni_serial.con_enabled=` 令牌，让 `qcom_geni_serial` 保持默认 `console_enabled=true`，`ttyMSM0` 在 earlycon 交接后继续实时输出全部 printk 与 panic 日志。
  - 复核时发现 `alt_pstore.c` 的 `/data` 主目标行缺失并已恢复，确认 `/data` 与 `/metadata` 两个目标都在；Kconfig `XIAOMI_VERMEER_ALT_PSTORE` help 更新为 10 槽位说明；`test_alt_pstore.sh` 新增 ABL KASAN/GENI 过滤契约检查。
- **验证（主机侧）**：`check-vermeer` `rc=0`（163 项 Python 单测、8 个 shell 测试含 `test_alt_pstore.sh`、179 项配置覆盖/10 片段）；`./build.sh --debug --sukisu OUT_DIR=out/wlan515-c KBUILD_BUILD_VERSION=v2` `rc=0`，日志无 warning/error，`boot.o` 重新编译，`vmlinux` 含 `Vermeer: ignored %u ABL KASAN boot arguments` 与 `Vermeer: ignored %u ABL GENI console mute arguments`；同参数 `verify-boot verify-modules` `rc=0`（22 个 EROFS 模块、2869 项符号 CRC、A/B 与 Boot Control、首阶段 fstab/模块列表、启动布局通过）；`git diff --check` 与 `git diff --cached --check` 均 `rc=0`。产物 `AnyKernel3-vermeer-debug-sukisu.zip`（45,313,229 B，SHA-256 `39138bfbac2036dbb3a11c2b9181734b44fc8421735ae0de4270cb753fc53747`），`boot.img` SHA-256 `9530bfd4e8c1d05cffb3bbb6672cf4adf7c8ea1de7d8045da13db3ef863068de`，`vendor_boot.img` `f1ef458b0621d1b67967f6ca3465006e17673f9476048b03c1e072809eeedb6b8`，`init_boot-sukisu.img` `1443fc462a38d3ad2732d360c43d1b45fe0efac28d1a80c4be13bdffe8ef5b09`。
- **未覆盖风险**：未刷写/重启设备；需刷入新包后确认 `/proc/cmdline` 中不再出现生效的 `kasan=off` / `qcom_geni_serial.con_enabled=0`（被过滤为空格），dmesg 出现 `Vermeer: ignored ... ABL KASAN boot arguments` 与 `... GENI console mute arguments`；调试 UART 接线确认 earlycon 后 `ttyMSM0` 持续输出；再验证 panic 落盘与 KASAN 报告。

## alt_pstore 保留最近 10 份重启日志（未提交）

- `drivers/platform/xiaomi/vermeer/alt_pstore.c` 由单文件 `/data/kmsg_panic.txt` 改为每个目标文件系统最多 10 个轮转槽位 `kmsg_panic_1.txt` 到 `kmsg_panic_10.txt`（`VERMEER_ALT_PSTORE_MAX_LOGS=10`；`/data` 为主路径，`/metadata` 为备用路径，同名槽位）。
- 挂载时由 PID 1 以挂载凭据扫描槽位：优先复用已存在的 0 字节空占位文件（避免无 panic 重启不断占用新槽位），其次选择编号最小的缺失槽位，10 个槽位都已有非空日志时选择 `mtime` 最早的槽位；预打开选中槽位且不截断旧内容。panic 时覆盖写入、按新长度截断、调用 `file_update_time()` 刷新时间后 `vfs_fsync()`，下次挂载轮转到下一个槽位，最多保留 10 份历史 panic 日志，第 11 次覆盖最旧一份。
- `CONFIG_MAGIC_SYSRQ=y` 已在 `arch/arm64/configs/vermeer/board.config` 中开启，本次确认 `out/wlan515-c/.config` 中为 `CONFIG_MAGIC_SYSRQ=y`、`CONFIG_MAGIC_SYSRQ_SERIAL=y`；`test_alt_pstore.sh` 也校验该选项。
- 同步更新 `test_alt_pstore.sh`（槽位宏、选槽逻辑、`file_update_time`、`CONFIG_MAGIC_SYSRQ=y` 契约）、`README.zh-CN.md` 与 `README.md`。
- **验证结果（主机侧）**：`check-vermeer` `rc=0`（含 `test_alt_pstore.sh`，179 项配置覆盖/10 片段）；`./build.sh --debug --sukisu OUT_DIR=out/wlan515-c KBUILD_BUILD_VERSION=v2` `rc=0`，构建日志无 warning/error，`vmlinux` 含 `vermeer_alt_pstore_mount` 与 `vermeer_alt_pstore_panic`；`verify-boot verify-modules` `rc=0`（22 个 EROFS 模块、2869 项符号 CRC、A/B 与 Boot Control、首阶段 fstab/模块列表、启动布局通过）；`git diff --check` 与 `git diff --cached --check` 均 `rc=0`。产物 `AnyKernel3-vermeer-debug-sukisu.zip`（45,313,646 B，SHA-256 `0c1cb7c395a0609b3e9b8d599c91712c1b0f02bc08b62fa4b2e364084284b8bd`），`boot.img` SHA-256 `7b5ced39a51c87adf3387b1af79fb18bfccecd25f9cd9b612a192d0be8005408`，`vendor_boot.img` `f1ef458b0621d1b67967f6ca3465006e17673f9476048b03c1e072809eeed6b8`，`init_boot-sukisu.img` `1443fc462a38d3ad2732d360c43d1b45fe0efac28d1a80c4be13bdffe8ef5b09`。
- **未覆盖风险**：未 commit、未刷写/切槽/重启设备，无真机结果；10 槽位轮转、mtime 刷新及 `/data`、`/metadata` 下 SELinux 创建权限需真机多次触发 panic 后确认；空占位文件按 0 字节判断，若外部清空某个日志文件会被当作占位槽位复用。

## Vermeer panic 日志文件转储（alt_pstore）、默认 debug/KASAN 与实时串口日志（未提交）

- **参考实现与取舍**：参考 [Ynkcc/kpm_alt_pstore](https://github.com/Ynkcc/kpm_alt_pstore)（KPM 在 `smp_send_stop` 挂钩）的功能，按本仓库禁止 inline hook/运行时改指令的规则改为内核内建板级驱动 `drivers/platform/xiaomi/vermeer/alt_pstore.c`，在公共 `kernel/panic.c` 的 `vpanic()` 中、`kgdb_panic(buf)` 之后和 `panic_other_cpus_shutdown()`（停其他 CPU）之前调用 `vermeer_alt_pstore_panic()`；关闭 `CONFIG_XIAOMI_VERMEER_ALT_PSTORE` 时头文件内联空实现，保留 ACK 行为。默认配置 `CONFIG_XIAOMI_VERMEER_ALT_PSTORE=y`（`depends on PRINTK`）。
- **转储行为**：`mount.c` 在 PID 1 成功读写挂载 F2FS `/data` 或 `/metadata`（非 bind/remount/move/ro）时调用 `vermeer_alt_pstore_mount()`，以挂载进程凭据预打开 `/data/kmsg_panic.txt` 和 `/metadata/kmsg_panic.txt`（`O_WRONLY|O_CREAT|O_NOFOLLOW`，`0644`，不截断已有日志）。Panic 时用 `atomic_cmpxchg` 防重入，仅在 `in_task()` 且 `preempt_count() == PREEMPT_DISABLE_OFFSET`（vpanic 自身只做了一次 preempt_disable）的普通任务上下文执行：`kmsg_dump_rewind()` + `kmsg_dump_get_buffer(..., true, ...)` 复制最新日志到 256 KiB 静态缓冲；`local_irq_save()` 后临时 `preempt_enable_no_resched_notrace()` + `local_irq_enable()`，`override_creds()` 切换为预打开时的 PID 1 凭据，从偏移 0 `kernel_write()` 覆盖、必要时 `vfs_truncate()` 到新长度并 `vfs_fsync()`，随后恢复抢占/中断；`/data` 失败回退 `/metadata`，文件被 unlink 时通过 PID 1 的根目录与凭据用 `file_open_root()` 现场重建。日志保留到下次 panic。
- **限制**：panic 来自硬中断/NMI/持锁原子上下文、panic 本身发生在 VFS/存储路径、或早于 `/data`/`/metadata` 挂载时不会落盘；未调用 `panic()` 的 watchdog 死机不会触发。`/data` 根目录新建文件的 SELinux 权限未在离线环境验证，故保留 `/metadata` 回退。
- **默认 debug/KASAN 构建**：`build.mk` 默认 `VERMEER_DEBUG=1`、`VERMEER_KASAN=1`，`VERMEER_BOOT_LOG` 默认随拆分布局为 1（独立布局为 0）；`build.sh` 菜单默认（回车/1）改为调试版并新增 `VERMEER_KASAN` 传递（调试版 1、普通版 0），`--sukisu` 未选模式时按默认调试版；同步更新 `test_build_menu.py`、README 和 `AGENTS.md`。`config.mk` 中 `VERMEER_KASAN=1` 将内置命令行从 `kasan=off` 改为 `kasan=on kasan.mode=sync`（`GKI_DDK_COMPAT=1`）。`arch/arm64/configs/vermeer/board.config` 显式开启 `CONFIG_DEBUG_INFO`、`CONFIG_DEBUG_INFO_DWARF5`、`CONFIG_KALLSYMS`、`CONFIG_KALLSYMS_ALL`、`CONFIG_MAGIC_SYSRQ`、`CONFIG_PSTORE`、`CONFIG_PSTORE_RAM`、`CONFIG_PSTORE_CONSOLE`、`CONFIG_PSTORE_PMSG`、`CONFIG_DEBUG_KERNEL`、`CONFIG_FRAME_POINTER`、`CONFIG_STACKTRACE`。
- **实时日志串口**：`board.config` 的 `CONFIG_CMDLINE` 由 `console=ttynull` 改为 `console=ttyMSM0,115200n8 earlycon`，显式开启 `CONFIG_SERIAL_QCOM_GENI=y`、`CONFIG_SERIAL_QCOM_GENI_CONSOLE=y`、`CONFIG_SERIAL_EARLYCON=y`；对应 DTS `serial0`（`serial@a9c000`，`qcom,geni-debug-uart`）。早期由 `qcom_geni` earlycon 输出，随后由 `ttyMSM0` 控制台实时输出（含 panic 日志）。
- **验证结果（主机编译/镜像校验，非本次实机结果）**：
  - 配置：`make -f build.mk OUT_DIR=out/wlan515-c VERMEER_DEBUG=1 VERMEER_BOOT_LOG=1 VERMEER_KASAN=1 VERMEER_DEBUG_SU=1 KBUILD_BUILD_VERSION=v2 config` `rc=0`；`.config` 中 `CONFIG_CMDLINE` 含 `console=ttyMSM0,115200n8 earlycon ... kasan=on kasan.mode=sync`，`CONFIG_XIAOMI_VERMEER_ALT_PSTORE/DEBUG/BOOT_LOG=y`，上述 12 项调试配置与 3 项串口配置均为 `y`。
  - 构建：`./build.sh --debug --sukisu OUT_DIR=out/wlan515-c KBUILD_BUILD_VERSION=v2`（默认 `all`）`rc=0`，日志无 warning/error；`vmlinux` 含 `vermeer_alt_pstore_mount` 与 `vermeer_alt_pstore_panic` 符号。产物 `AnyKernel3-vermeer-debug-sukisu.zip`（45,312,178 B）SHA-256 `61bf2c6a4ac32f3177e563d77310062853d42ec9e4d09e10842fb11d62f626f9`；`boot.img` `cc96c1ad14393febc51118e10d490f30bb658a680a6db59d507e39d854d4c22d`，`vendor_boot.img` `f1ef458b0621d1b67967f6ca3465006e17673f9476048b03c1e072809eeed6b8`，`init_boot-sukisu.img` `1443fc462a38d3ad2732d360c43d1b45fe0efac28d1a80c4be13bdffe8ef5b09`。
  - 校验：同参数 `verify-boot verify-modules` `rc=0`（22 个 EROFS 模块与 2869 项符号 CRC、A/B 与 Boot Control、OTA init_boot 首阶段 fstab/模块列表、启动布局全部通过）；`check-vermeer` `rc=0`（163 项 Python 单测、8 个 shell 测试含新增 `test_alt_pstore.sh`、179 项配置覆盖/10 个片段、ACK 压缩根与 20 个共享路径）；`check-board-off` `rc=0`（关闭 `XIAOMI_VERMEER` 编译 51 个公共对象），另用同一 board-off 配置补编 `kernel/panic.o` `rc=0` 且 `llvm-nm -u` 无 `vermeer_` 引用；`git diff --check` 与 `git diff --cached --check` 均 `rc=0`。
- **未覆盖风险**：未 commit、未 push、未刷写/切槽/重启设备，本次无真机结果。需真机验证：调试 UART 接线后从 earlycon 到 `ttyMSM0` 的实时日志（确认 UART 引脚/电平与 115200 8N1）；用 Magic SysRq 的 crash 功能触发 panic 并等待 `panic=35` 重启，确认 `/data/kmsg_panic.txt`（或 `/metadata/kmsg_panic.txt`）已写入 panic 原因/当前 CPU 栈并在下次 panic 覆盖，同时验证 `/data` 根目录 SELinux 是否允许 init 创建该文件；调试版默认开启 `kasan=on kasan.mode=sync` 与诊断后启动时间、内存占用和稳定性；panic 日志转储在 VFS/存储自身故障、NMI/硬中断 panic 下按设计跳过。SukiSU 预编译 `kernelsu.ko` 仍沿用 `--skip-ksu-symbol-check`。

## GPU VM_BIND 映射生命周期

### UNMAP 对象保活与 VM 关闭等待（`21fc30bb9a94`）

- 国行 OS4.0.2.0.XNKCNXM、A 槽、启动计数 245、内核 `6.18.68-android17-6-4k-vermeer-kiwiref`。用户报告刷入 `20acfee7ef1a` 对应镜像后仍会卡死重启。复位后的启动原因为 `reboot`，`vendor.minidump.crash_reason=Normal`，pstore 仍没有可校验的阶段记录，无法确定上一轮复位发生在内核、用户空间还是待机阶段。
- 同次启动在 26.666 秒接受 `com.miui.home` 的 Flutter 渲染线程第 100 次提交后，27.153 秒出现 `gpu fault: ttbr0=000000091089b000 iova=0000000104cac000 dir=READ type=TRANSLATION source=CP`。`a6xx_irq` 记录 ring 2、`fence ffffffb9`、`ib1=0000000104CAC000`、`ib2=0000000104CAA000`，随后 `a6xx_recover` 完成并恢复 GPU 提交。用户空间的 `1.raster` 线程在该故障后因 Impeller `HostBuffer::Create` 分配失败而收到 SIGABRT；本轮没有 Kiwi 固件断言或 `wiphy_suspend/resume` 返回 `-11`。
- 对照小米 13 参考提交 `53ef33eacdc4f7ac737451e4cfc91963d59e3956` 的 [msm_gem.c](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/53ef33eacdc4f7ac737451e4cfc91963d59e3956/drivers/gpu/drm/msm/msm_gem.c) 和 [msm_gem_submit.c](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/53ef33eacdc4f7ac737451e4cfc91963d59e3956/drivers/gpu/drm/msm/msm_gem_submit.c)，旧提交路径会在每次 GPU 提交时 pin BO 并增加 active 计数，直到提交退休才撤销。当前 ACK 的异步 VM_BIND 会在 ioctl 返回时关闭 VMA，但页表删除要等串行任务真正运行；6.18.68 在该窗口没有为 UNMAP、重映射的删除半段或替换旧映射保留 fence，也没有预留 fence 槽，内存回收器会把这些对象当成空闲。`msm_gem_vm_close()` 还只等待 GPU submit 的 fence，未覆盖仍有依赖等待的 VM_BIND 任务，任务释放队列引用也早于最后一次使用 VM。
- `21fc30bb9a94` 移植后续上游修复。UNMAP 入队时为对象预留 fence 槽，任务 fence 同时附加到被删除映射的对象；VM 的 `last_fence` 合并 VM_BIND 任务，关闭 VM 前等待全部提交和绑定任务；释放任务时最后才放下可能持有 context 和 VM 引用的 submitqueue。Vermeer 的 PRIME 导入对象继续使用 BOOKKEEP，保持原有防等待死锁策略，同时让 MSM 回收器查询 BOOKKEEP 时仍能看见任务尚未完成。
- 该提交通过 203 项主机测试，新增检查覆盖 UNMAP fence 槽预留、失败传播以及映射和未映射对象的 BOOKKEEP/KERNEL 分类；关闭 `CONFIG_XIAOMI_VERMEER` 后编译 64 个公共对象通过。SukiSU 发布构建生成 Build ID `f17e80761f772bbbfc81e0a4c7cb1608385475e4`，包 SHA-256 为 `d80728ae939490e3516ce73a8e4019c32d141bd3f53f35328d020c26876de0bc`；`verify-boot` 和 `verify-modules` 校验 22 个 EROFS 模块、2921 项符号 CRC 和 168 个 SELinux 标签全部通过。新镜像尚未刷入，需要实机确认 launcher 启动时不再出现 GPU 地址转换故障，并继续观察长时间运行和待机复位。
- 同次实机启动后续运行超过 1700 秒，`wlan0` 保持 up，系统累计 s2idle 成功 39 次、失败 66 次；其中一次 `wiphy_suspend returns -22` 对应 QCACLD 的 `Connection is in progress, rejecting suspend`，随后恢复界面并重新发起休眠。接电状态下 AOSD、CXSD 和 DDR 低功耗计数仍为零，本提交未改变该功耗限制。

## PQ 主屏合成与线性 AB30（未提交）

- 国行 OS4.0.2.0.XNKCNXM，B 槽，启动计数 1172，`hdrplay6`。用户确认壁纸和息屏唤醒正常，天空仍有色块。相册提供 3840×2176 RGBA1010102、BT2020_ITU_PQ，主屏仍合成到 RGBA8888。
- 临时显示库只在实体屏有 PQ 图层时请求 10 位。渲染目标切换到 RGB10_A2，退出后回到格式 1。两次播放均停在封面，第二次记录到 384 次 Composer3 原子提交返回 -22。恢复服务时 init 重启 Zygote，用户观察到软重启，内核运行时间连续。启动计数 1174，确认原厂库恢复、日志 Off、测试挂载和文件已移除。
- ACK 的 MDP 已有线性 ABGR2101010 解包定义，DPU 平面格式列表缺失该项，DRM 原子检查会拒绝它。`hdrplay7` 对 Vermeer 的 SM8550 DPU 补齐该格式，配套按同版 ROM 哈希选择的可选显示库。未刷机，仍需验证连续扫描输出、天空渐变和息屏恢复。

## 相册播放杜比视界和 HEVC HDR10+（`bf9558264fb7`）

- 国行 OS4.0.2.0.XNKCNXM，B 槽，启动计数 1167，`hdrplay5` 临时测试。将线性 P010 转为 RGBA1010102 后，用户确认桌面、锁屏壁纸和控制中心模糊正常。连续批量读取后，HDR10+ 和杜比视界的转换分别平均耗时 14.89 毫秒（167 帧）与 13.92 毫秒（409 帧），用户反馈流畅。10 位视频图层未消除天空色块，主屏仍为 8 位。
- 强制实体屏分配 AB30 后卡在息屏显示。恢复服务时 SurfaceFlinger 等待 `msm_gem_vma_map`，两个 VM_BIND 工作线程在释放 PRIME 对象时等待预留锁。源码显示提交路径和释放路径加锁顺序相反，采样未核实锁地址。已撤销所有测试挂载并恢复 Off，经授权正常重启一次，启动计数 1171，确认原厂显示库和 8 位主屏恢复。`hdrplay6` 不包含强制主屏格式的改动，在 Vermeer 上将 VM_BIND 导入对象操作引用的释放移到 MMU 锁外。整包冷启动壁纸和锁等待修复待实机验证。
- `hdrplay5`（普通版、`LTO=none`、SukiSU）通过启动镜像、15 个模块、1935 项 CRC 与安装包回读检查。主机测试 146 项中 1 项因缺少 QEMU 跳过，QC2 的 ASan 与 UBSan 测试通过。预编译 SukiSU 仍有 66 个导入符号未匹配，无 CRC，未刷入整包验证。
- 国行 OS4.0.2.0.XNKCNXM，B 槽，启动计数 1166，`hdrplay4` 临时库验证。QC2 允许对杜比视界建立处理链，但匹配过滤器时要求标志中的 0x201 一致。普通杜比解码器的 0x202 导致图像转换器被排除。仅对该注册项改用 0x2 后，杜比视界 Profile 8 输出从 P010 切为 NV12，用户确认绿屏消失、颜色正常。4K 固定六块改为最多八个线程动态领取 16 行，实测转换调用平均耗时从 23.32 毫秒（862 帧）降至 10.17 毫秒（921 帧），用户确认慢动作感消失。耗时包含映射和同步，未测屏幕呈现帧率。
- HDR10+ 的固定 2×2 抖动减轻了色带，仍有色块。打散空间相位和逐帧移动阈值未消除色块。`hdrplay5` 保留杜比流畅复测时的固定阈值表。重新绑定小米壁纸后，1224×2656 的 Venus NV12 导入 EGL 失败。临时请求 RGBA1010102 时 HEVC 组件报告不支持，回到 P010 后 EGL 仍失败。先前壁纸恢复发生在切换 FFmpeg 软件解码后。已撤销测试挂载、删除测试文件并将日志恢复 Off。
- 国行 OS4.0.2.0.XNKCNXM，B 槽，启动计数 1164，`hdrplay3` 上相册两段视频仍绿屏，动态壁纸导入 P010 失败。临时将缺少 KGSL 的解码回退格式设为 Venus NV12 后用户确认壁纸正常。QC2 增加线性 P010 到 NV12 的 CPU 转换后，用户确认 4K HDR10+ 画面和 HDR 观感正常，但帧率很低。杜比视界仍输出 P010 并绿屏，未确认背景模糊恢复。转换只保留高 8 位，未验证动态元数据输出。
- 试用并行转换和第二版临时 QC2 基础库期间，用户反馈未播放视频时设备自动重启。启动计数变为 1165，启动原因仅为 reboot，pstore 为空。未确定原因。已确认临时挂载消失、三份库哈希恢复、临时文件删除、日志级别恢复 Off。`hdrplay4` 未打包基础库实验改动，保留 NEON 分块转换，实机稳定性和帧率未验证。
- `hdrplay4`（普通版、`LTO=none`、SukiSU）通过启动镜像、15 个模块、1935 项 CRC 和安装包回读校验。主机测试 145 项中 1 项因缺少 QEMU 跳过。预编译 SukiSU 的 66 个导入符号不在导出表中，未提供 CRC，未验证该版实机加载。
- 国行 OS4.0.2.0.XNKCNXM，B 槽，启动计数 1163，`hdrplay2` 上两段视频均有解码输出但用户反馈全绿。杜比 OTT 着色器需要 ANGLE 不支持的 `GL_EXT_YUV_target`，输出 EGLImage 创建失败。HDR10+ 的 Surface 和动态壁纸均使用 YV12，壁纸持续报 EGL_BAD_PARAMETER。系统模糊开关开启，SystemUI 报缺少快照。QC2 在未检测到 KGSL 时强制覆盖为 YV12。`hdrplay3` 保留协商格式，启用同版 ROM 的可选 QTI DV 解码器。模糊与壁纸故障的因果关系、实际颜色和动态元数据效果待复测。
- `hdrplay3`（普通版、`LTO=none`、SukiSU）通过启动镜像、15 个模块、1935 项 CRC 和安装包回读检查。主机测试 145 项中 1 项因缺少 QEMU 跳过。
- 国行 OS4.0.2.0.XNKCNXM，B 槽，启动计数 1162，`hdrplay1` 上相册已选中两种原厂组件，均在 STARTED 阶段首帧前失败。复现 4K 杜比视界和 HEVC HDR10+ 时，分配器分别拒绝 3840×2176 的 P010 请求 `0x10000020410300`、`0x10000020410b00`，随后 QC2 无法分配输出缓冲。能力查询与分配同步增加这两项，保留相机用途精确检查。移除 `34682746da96` 引入的 HDR 显示属性覆盖，沿用原厂声明。
- `hdrplay2`（普通版、`LTO=none`、SukiSU）通过镜像、15 个模块、1935 项 CRC 及安装包回读校验。主机测试 143 项中 1 项因缺少 QEMU 跳过。尚未实机验证该版本的解码、屏幕 HDR 输出和 SukiSU 加载。
- `abedd017db05` 引入的基础覆盖层保留软件编解码器及 AVC、HEVC 硬件编码器，未声明原厂 HEVC 和杜比视界硬件解码器。`d8550ba42302` 中的板级挂载仍用这份清单覆盖三个入口。针对相册播放报错，OS4.0.2.0.XNKCNXM 的 DDK 构建从同版 vendor 恢复两个普通解码器，保留 `ca4454a72223` 的线性编码适配。未收到相册错误日志，尚未实机确认首帧及 HDR 显示效果。
- 同版 ROM 的普通版 `hdrplay1` 使用 `LTO=none`，已分别打包无模块版和 SukiSU 版。预编译 SukiSU 有 66 个导入符号不在内核导出表中，无 CRC 记录，未验证实机加载。启动镜像、15 个模块、1935 项符号 CRC 和 AnyKernel3 压缩载荷校验通过。覆盖层回读的两项解码器声明与原厂一致。主机测试 142 项中 1 项因缺少 QEMU 跳过。

## GT9916 熄屏双击亮屏

- GT9916 在 `8d0a33ec6cfc` 中已处理休眠固件双击，但 `a72dad5a547b` 增加的 Doze 坐标识别只上报单击。`73df481a07bf` 补充指纹区外的双击配对，独立检查两种手势的开关，保留首次单击即时显示图标的请求。主机测试覆盖连续点击、时间和距离边界、无效触点与固件按键分发。
- 国行 OS4.0.2.0.XNKCNXM 的 `dtap2` 普通版采用 `LTO=none`，启动镜像、15 个模块和 1935 项符号 CRC 校验通过。带 SukiSU 的 AnyKernel3 包回读一致。未验证 SukiSU 导入符号、实机加载及手势效果。

## ThinLTO 导出符号版本

- `2c86169baaa0` 将 Vermeer 默认构建切换到 ThinLTO，符号版本由 `genksyms` 生成。ACK 的 `vendor_hooks.h` 在 `__GENKSYMS__` 下跳过了 tracepoint 宏定义。用相同编译参数重放两个文件的预处理结果，`genksyms -w` 在 Hook 声明处报语法错误，随后漏掉四个导出。直接补入 `tracepoint.h` 还会改变这两个文件中已有的九项 CRC。
- `2ed89d8cd2af` 修复 `cpufreq_frequency_table_verify`，`6d072d70b325` 修复 `inet_rcv_saddr_equal`、`inet_sk_get_local_port_range` 和 `inet_csk_get_port`。仅在 Vermeer 的 genksyms 预处理阶段排除对应的 Hook 头文件，保留正常编译、运行时 Hook 和关闭板级配置时的 ACK 行为。
- OS4.0.2.0.XNKCNXM、v2 的普通版和调试版 ThinLTO 分别核对 19004 和 19005 个内核导出，只有以上四项从零变为非零。两版 modpost 均未再报告 `version generation failed`。启动镜像、15 个模块与 1935 项 CRC 校验通过，四个 AK3 包回读一致。预编译 SukiSU 仍有 66 个导入不在导出表中，无 CRC 记录。140 项主机测试与关闭板级配置的 50 个对象编译通过。`LTO=none` 单独编译两个目标文件，`gendwarfksyms` 也生成了全部四项版本。未刷机。

## Wi-Fi 保持关联期间网关失联

- OS4.0.2.0.XNKCNXM、Vermeer v2。网络栈记录中，01:39 至 01:52 有 37 条 IPv4 和 51 条 IPv6 网关邻居告警，包含同一次中断的反复重试。01:51:21 网络验证记录 TCP 收包为零，随后 DNS 探测约 12.5 秒超时。框架忽略了断开请求。两次只读采样显示网关共用 MAC，2.4 GHz 关联持续、收发计数增长，采样时已恢复。留存内核日志未见相应固件崩溃或 PCIe 掉链，无法据此确定最初丢包发生在哪一端。
- `6fb8075079e8` 只接收 IPv6 路由器失败。mac80211 探测调用的全局节电重算会跳过支持动态节电的 ath12k。`8b6eac10a6ea` 已支持通过 `BSS_CHANGED_PS` 调整单接口节电。`977e80f1e720` 复用该通知，在同一关联的双栈网关失联时给邻居重试保留 5 秒活动窗口。普通链路检查不触发窗口，探测提前收到 ACK 不缩短窗口，断开时撤销延迟任务。尚未刷机验证恢复率、待机耗电与热点兼容性。
- 同版 OTA 的普通版与调试版均通过启动镜像、15 个模块和 1935 项 CRC 校验。四个 AK3 包的清单及压缩载荷回读一致，保留短视频显示库修复。主机 140 项测试、Wi-Fi 专项与关闭板级配置的 48 个对象编译通过。两版均有 4 个未生成版本的导出符号，本轮编译的 DDK 模块未引用它们。SukiSU 预编译件有 66 个导入不在内核导出表中，无 CRC 记录。

## 短视频返回首页卡死

- OS4.0.2.0.XNKCNXM、Vermeer v2、哔哩哔哩 9.24.0。01:42 输入超时，8 份 Scout 快照和 02:18 的同进程采样均显示，输出线程经 ANGLE 提交帧等待 LegacySurfaceTexture 主锁，渲染线程更新纹理时等待 ANGLE 全局锁。Chronos 换帧也等该全局锁，应用主线程停在 `nativeOnSurfaceDestroyed`。稍后的四份 SurfaceFlinger 崩溃记录均来自额外启动的 root 进程，采集命令中有未经引用的管道表达式。系统合成进程一直存活。此次修改未涉及 Wi-Fi。
- `e5cc6d5edd93` 沿用 `d8550ba42302` 中的显示库挂载点。将帧历史写入、更新和断开连接的三对锁地址调整为 ConsumerBase 的监听器锁，回调分发前释放。纹理操作仍持主锁。帧号为对齐的 64 位独立读写，跨线程先后次序需要实机验证。主机 QEMU 用原始 ARM64 时间戳函数和模拟历史回调复现旧版超时，修复版完成 10000 轮。未刷机。
- `2d6c045ef0f3` 修复 `38d62c73ce4b` 引入的构建回归。实际 OTA 的 QNN 有多条相同 MOV 和两处相关解锁。按条件分支、MOV 和独占加载定位入口，按清理调用后的解锁定位出口。已核对结果与迁移前的 SHA-256 一致。
- 同版 OTA 普通版 ThinLTO 构建通过 140 项主机测试、两种启动组合校验、15 个模块与 1935 项 CRC 校验。两包清单和解压后的内核、覆盖层及 OTA 布局设备树与构建结果一致。显示库保留原属主、权限与 SELinux 标签。4 个未生成版本号的导出符号未被本次 DDK 模块引用。预编译 SukiSU 有 66 个导入不在内核导出表中，无 CRC 记录，加载待验证。

## Droidspaces 6.18 支持

- 增加 `droidspace.config`，启用 Droidspaces GKI 指南要求的 SysV IPC、POSIX 消息队列、IPC/PID 命名空间、IPv6 NAT、macvlan、用户命名空间、iptables 集合和 tmpfs ACL。GKI 已有的 `CONFIG_CFS_BANDWIDTH` 与 `CONFIG_CGROUP_PIDS` 保持开启。
- 将 `task_struct` 的 SysV IPC 字段放入末尾已有的 Android kABI reserve 槽位，保持调度字段和厂商模块使用的前部偏移不变。此前把字段插入 `sched_entity` 前会改变大量偏移，已修正，旧镜像不要继续使用。
- `make -f build.mk check-vermeer` 通过 138 项测试及 ACK 树检查。配置合并和 `GKI_DDK_COMPAT=0` 的全内核编译通过，尚未完成实机刷写、`verify-boot`、`verify-modules` 或容器运行回归。

```bash
# 查找文档变动、对照源码、追踪后续修改
git log --oneline -- README.zh-CN.md
git show 76a84d001e2a -- README.zh-CN.md
git show 76a84d001e2a -- vendor/xiaomi/vermeer/recovery/
git log -G 'system_ext|boot-hal' -p -- vendor/xiaomi/vermeer/recovery/
```

## 日常调度、图形和录像（尚未提交）

- 将 `camera_compat.py` 中五类二进制/配置补丁迁移到 `camera_patch.c`。C helper 按指令或文本模式定位分配器、QNN 清理分支、SNPE 超时写入、相机 HAL 路由和 Sat `FeatureMask`，再计算相对分支距离，避免依赖固定文件偏移。Python 仍校验原始和结果 SHA-256，构建依赖已加入该 C 源文件。`make -f build.mk check-vermeer` 通过 138 项主机测试和规则检查，未进行实机录像或性能回归。
- 将需要编译的补丁工具集中到 `vendor/xiaomi/vermeer/scripts/native/`，保留 Python 构建入口和原有测试发现路径。同步更新镜像构建依赖及 KernelSU KMI 测试的编译路径。

- OS4.0.2.0.XNKCNXM 的后置 HDR10+ 4K/30 原厂分配器拒绝 P010 `usage=0x10000040430322`，导致编码视频流无帧。覆盖层只对白名单 usage 放行线性 P010，恢复 `enablePreviewFusion`，并关闭 DXG、CMS 传感器模式切换阈值。LDC 增加输入快照和大帧三 stripe 并行处理。此前只读复现还观察到跨镜头后 SOF 停止，当前修改已完成主机验证，尚未刷机复测，因此录像连续性和实际停帧修复仍未实机确认。

- 对照 OS4.0.2.0.XNKCNXM 的 Kalama 启动脚本，`b26bf6b20894` 的启动投票接口未提供脚本做除法所需的两个迁移节点。补齐双边界百分比读写，将其用于 `c3285778e392` 的 WALT 唤醒容量判断，保留早期 cpuset 和启动信号兜底。`4d58a4d48f6a` 的 Metis 在提频前发布提示，带宽请求失败时可能仍保留需显式撤销的提示。改为成功后再发布。
- MSM GPU 挂起时取消延迟工作可能同时取消了提频下限的释放。Vermeer 在取消完成后主动清零本驱动的请求。移除紧急级别频率采样，限定 `abedd017db05` 的 10 ms 轮询和 30% 阈值只用于本板。增加离线 K70PM 配对统计，区分不同域的有效窗口。
- `c47e6146ed89` 的 QC2 相机路径只识别相同编号的描述符。补充 DMA-BUF 设备号和 inode 比较，避免同一缓冲重复映射和复制。保留 `4736c59c15d7` 的预览融合设置和 `31e74c5528a7` 的 P010 分配器回退。
- OS4.0.2.0.XNKCNXM 的三份 ROM 输入与 OTA 清单哈希一致。`p1` 普通版 ThinLTO 通过 136 项主机测试及专项检查、关闭板级配置的 48 个共享对象编译、两份启动组合校验、15 个模块和 1935 项 CRC 校验。八份选板树和两个 AK3 的载荷回读一致。临时目录回放原厂脚本的迁移计算和 cpuset 写入通过。modpost 仍有 4 个未生成版本的导出符号。本地默认 SukiSU 模块未通过符号检查，改用 guest10 所用的已识别 KG6 预编译件，仍有 66 项导入未导出且缺少 CRC。未刷机，未验证模块加载、调频、录像或待机功耗。

## qcrosvm 启动报告

- `76c0a767f042` 在只读报告中分列管理服务、进程可见性和内核保留的启动结果。原报告只筛选近期固件与 GPU 日志，无法在日志滚动后区分来宾认证失败与后续复位失败。用模拟 ADB 回放 guest10 的状态字段后，报告正确识别认证校验失败并保留独立的清理错误。132 项主机测试和专项检查通过。未改变内核启动流程，未在手机验证报告。

## guest10 分段固件回归检查

- `69762843cf4e` 用合成的 OS4 分段固件运行实际 MDT 解析、加载及固定来宾的预留区写入代码。逐字节检查 4 MiB 区域，覆盖非零初始内容、分段间隙和尾部填充，并验证第 2 段截断或清零区越过元数据边界 1 字节时拒绝加载。主机 129 项测试和专项检查、11 项 ASan 和 UBSan 测试、8 项 QEMU ARM64 测试通过。同版 OTA 的独立布局对照在主机及 QEMU ARM64 下均一致。
- 再次只读核对 A 槽启动计数 191，认证状态未变。当前内核日志中认证时段的记录已被覆盖，SCM 跟踪事件未开启。未确认已有的持久化启动日志来自这次启动。上述检查只验证交接前的内容，不能确定 RM 拒绝原因。未修改内核或重新刷机。

## guest10 实机复测

- 国行 OS4.0.2.0.XNKCNXM、A 槽启动计数 191，运行内核 Build ID 与 guest10 Debug 一致。qcrosvm 使用 run_backend_v2。固件由 ueventd 回退加载，交接前回读匹配，未发生写入超时。开机约 4.644 秒时 RM 拒绝 VM_AUTH_IMAGE，返回校验错误 8。认证阶段的通知与后续状态查询均确认来宾初始化失败。复位和 GET_LOG 请求仍未实现，保留 VMID。qcrosvm 在设置固件名阶段退出，qvirtmgr 仍运行。
- 相比启动计数 190 的 guest9，清零 SCM 权限描述符保留字段后，首次失败的请求、错误和阶段均未变化。失败发生在创建 vCPU 之前，当前证据无法确定 RM 内部拒绝原因。

## guest9 实机复测与 guest10 的 SCM 描述符

- 国行 OS4.0.2.0.XNKCNXM、A 槽启动计数 190，内核 Build ID 与 guest9 Debug 一致。qcrosvm 进入 run_backend_v2，固定来宾请求到达固件认证阶段。交接前回读匹配，RM 认证返回校验错误 8，通知和状态查询都表明来宾初始化失败。复位与日志请求均不支持。qcrosvm 在设置固件名失败后退出，未到创建 vCPU 的步骤。崩溃消息中的文件描述符错误与内核记录的 -22 不一致，用户空间在记录错误后再次取 errno，不能据此认定句柄无效。
- `08b1d8698a1c` 对照原厂 secure_buffer.ko 的清零分配和 qcom-scm.ko 的内存归属调用。6.18 的 TZ 内存池复用时不保证清零，guest9 的每个 24 字节目标权限描述符只初始化了前 20 字节。Vermeer 现在显式清零末尾保留字段，覆盖借出与恢复。未更改 VMID、PAS ID、权限或签名认证。尚无证据证明保留字段影响 RM 认证。
- `a278a4cbc37a` 使用非零内存和实际 SCM 结构复现修复前的测试失败，检查单目标、多目标、交接失败和恢复。按原厂模块的报文格式核对 40 字节借出、40 字节配置和 12 字节认证请求。主机 128 项测试及专项检查、关闭板级配置的 46 个公共对象、10 项 ASan 和 UBSan 模拟测试及 7 项 ARM64 用户态模拟测试通过。使用同版 OTA 的固件，在主机和 QEMU ARM64 下运行 MDT 解析、分段加载及预留区写入代码，4 MiB 结果与分段、签名元数据和零填充组成的参考数据逐字节一致。模拟没有执行真实 SCM 或 RM 调用。
- guest10 的 ThinLTO Debug 和 Release 反汇编均确认每项描述符的末尾 16 字节清零。两版通过启动镜像、15 个模块与 1935 项符号 CRC 校验，分别核对 8 份设备树，四个 AK3 的清单、XZ 载荷回读一致。modpost 仍有 4 个导出符号未生成版本，KG6 模块有 66 项导入不在内核导出表中且缺少 CRC。尚未实刷，待核对认证结果和来宾运行状态。

## guest9 固定来宾的 OS4 设备接口

- 对照同版 qcrosvm 与 gunyah.ko，创建 VM 后由设置固件名的请求完成加载、认证、初始化和资源发现。原厂运行树所用的固定来宾采用绑定调度，用户空间创建一个控制 vCPU，在运行请求中启动 VM 并等待退出。
- `1fb2b6b43a35` 在 Vermeer 的旧版 RM 上注册仅支持 cpusys_vm 的 /dev/gunyah，保留调试状态并移除并行的 sysfs 启动入口。仅处理原厂的五个必要 ioctl。提前关闭、准备超时和启动失败进入清理流程，运行后的退出通知由常驻通知回调接收。未改变固件内容、内存交接参数或认证条件。
- `222cb1367b44` 增加接口、权限、调用次序、取消和提前退出测试。128 项主机测试及专项检查通过，关闭板级配置编译 46 个公共对象通过。9 项来宾模拟测试通过 ASan 和 UBSan 检查，另以主机线程和信号量模拟 1200 次工作线程与 ioctl 交互。
- OS4.0.2.0.XNKCNXM 的 guest9 ThinLTO Debug 和 Release 均通过启动镜像、15 个模块及 1935 项符号 CRC 校验。两版各 8 份设备树和四个 AK3 的清单、XZ 载荷回读一致。modpost 仍有 4 个导出符号未生成版本，沿用的 KG6 模块有 66 项导入不在内核导出表中，缺少符号 CRC。未实刷，待核对 qcrosvm 选择的接口、认证错误 8 和实际运行状态。

## qcrosvm 原厂 5.15.197 实机对照

- 国行 OS4.0.2.0.XNKCNXM、A 槽启动计数 189。运行内核及 gunyah、gh_rm_drv、mdt_loader、secure_buffer、qcom_scm 五个模块的 Build ID 均匹配同版 OTA。开机约 3.763 秒时 VM 50 就绪，约 3.767 秒时内核确认来宾开始运行。开机超过 115 秒后 qcrosvm 仍持有 /dev/gunyah、VM 和 vCPU 0 的文件描述符，来宾线程位于 gh_vcpu_ioctl。
- 原厂没有 load_guestvm_cpusys_vm 启动节点。实际加载设备为 gh-secure-vm-loader@2，运行树指定 PAS ID 35、VMID 50 和 0x80a00000 起始的 4 MiB no-map 预留区，没有 qcom,no-shutdown。原厂同样通过 ueventd 回退加载固件。单独加载的 b03 与 MDT 中 180 字节头部后的 16320 字节逐字节一致。
- 对照启动计数 188 的 guest8，同一设备和 ROM 可以运行该来宾。6.18 的固定 sysfs 入口与原厂设备接口存在差异，尚不能据此认定 RM 认证错误 8 的原因。主机 check-vermeer 的 127 项测试与专项检查通过，本次未更改内核。

## guest8 实机复测与 qcrosvm 请求布局

- 国行 OS4.0.2.0.XNKCNXM、A 槽启动计数 188，内核 Build ID 与 guest8 Debug 一致。MDT、b01 和 b02 的 SHA-256 均与同版 OTA 的 modem 镜像一致。直接读取失败后 ueventd 加载成功，交接前回读匹配。认证请求收到 RM 校验错误 8，认证阶段的通知和后续查询均指示来宾初始化失败。复位未实现，VMID 保留。qcrosvm 在 boot_vm_v1 收到 EINVAL 后退出，qvirtmgr 进程与 running 属性仍在。
- 引导树未提供 RM 日志描述，本机 RM 明确回复 GET_LOG 未实现。此结果不能指明校验失败原因。原厂宿主树两处加载器均指定 PAS ID 35，未据来宾树中的其他属性更改该值。
- `239969ef29a1` 用实际请求打包函数逐字节核对同版 gh_rm_drv.ko 的 40 字节配置和 12 字节认证布局，覆盖认证错误返回和成功回复。127 项主机测试及专项检查、7 项 ASan 和 UBSan 来宾模拟测试通过。测试不覆盖 RM 内部认证，仍缺同版原厂内核运行结果。

## qcrosvm 认证阶段的失败通知与 guest8

- 国行 OS4.0.2.0.XNKCNXM、A 槽启动计数 187，运行内核与 link1 调试版一致。固件回退加载成功，交接前回读一致。RM 在认证阶段返回校验错误 8，同时通知来宾初始化失败，清理后的状态查询也返回来宾状态 8。两个 8 分属不同字段。主机尚未调用 VM_INIT，复位请求未实现，启动树缺少 RM 日志描述。qvirtmgr 服务仍在运行，qcrosvm 已退出。
- `51accb922ca0` 为 Vermeer 旧版 RM 校验借出、配置、回收和日志回复。借出结果不明时保留 VMID 和预留区，配置结果不明时先复位。调试版在上述失败条件下尝试一次只读 GET_LOG，限制回复等待时间和映射范围，只记录最近一次目标来宾认证的日志分类。未改变 PAS ID、来宾签名校验或启动顺序。
- `3fc11012b73a` 补充异常回复、保留内存、查询条件和环形日志测试。126 项主机测试及专项检查通过，关闭板级配置编译 46 个公共对象通过。6 项来宾模拟测试通过 ASan 和 UBSan 检查。
- guest8 的 ThinLTO Debug 与 Release 均通过启动镜像、15 个模块和 1935 项符号 CRC 校验。两版各 8 份设备树、四个 AK3 包的清单与 XZ 载荷回读一致。modpost 仍有 4 个导出符号未生成版本。沿用 guest2 包中的 KG6 模块，仍有 66 项导入不在导出表中，缺少 CRC 记录。未实刷 guest8，尚未确认旧版 RM 支持 GET_LOG，也未确认认证失败的原因。

## WCN7850 待机唤醒时 PCIe 掉链与 link1

- OS4.0.2.0.XNKCNXM、A 槽，pno1 启动计数 186。约 827 秒时 RTC 触发唤醒，WCN7850 从 D3hot 返回 D0 已不可访问，随后 QRTR 准备失败，MHI 报 SYS ERROR。WoW 恢复请求复位，约半秒后新一轮休眠再次向失效固件下发命令，触发本地断开。约 90 秒后 IPCR 通道复位失败。共记录 39 次 MHI 启动失败，故障后出现 35 次 WLAN WAKE# 唤醒。读取时 RC0 在 D0，数据链路未激活且未训练，端点停在 D3cold，wlan0 已关闭。不能确定最初掉链的电气原因，也不能用唤醒数估算耗电。
- `3a574df09960` 为 Vermeer RC0 的 M3 路径增加链路检查，避免在保留固件时直接拉低复位。等待超时后停止本次开机后续 LPASS 交接，对停滞的链路最多重启一次训练。正在训练或寄存器不可读时不切换训练开关。
- `3b2cb139386a` 对具备 GPIO 唤醒条件的 WCN7850 WoW M3 路径保存 D0 配置，保留 ASPM 和固件低功耗。固件启动后恢复 2 秒 MHI 等待，避免 QRTR 和错误处理继承 90 秒下载超时。复位期间阻止重复休眠，WoW 恢复失败请求复位时增加 10 秒唤醒窗口。
- `902f875420d6` 覆盖 D0 保存条件、链路训练和超时、固件启动失败、恢复保护和二次休眠。125 项主机测试及专项检查通过，关闭板级配置编译 45 个共享对象通过。
- link1 使用同版 OTA 构建 ThinLTO Debug 和 Release，均通过启动镜像、15 个模块与 1935 项符号 CRC 校验。两版各 8 份设备树与四个 AK3 的清单、XZ 载荷回读一致。modpost 仍有 4 个导出符号未生成版本。沿用 guest7 的 KG6 配套模块，仍有 66 项导入及缺少 CRC 的警告。未实刷 link1，待验证联网长待机、唤醒重连和电量变化。

## qcrosvm 认证失败与 guest7

- 国行 OS4.0.2.0.XNKCNXM、A 槽启动计数 186，运行 pno1。固件交接前回读一致，RM 配置成功。认证请求 0x5600000a 返回校验错误 8，未进入 VM_INIT。复位请求未实现，清理保留 VMID。启动树缺少 RM 日志描述，qcrosvm 进程已退出。旧版仅在等待 READY 后记录启动通知，历史记录中的 `vm_status=-1` 不能排除更早的通知。
- `51e42173a3da` 修复 Vermeer 的 SCM 内存归属回写截断 VMID 50 的问题。此前加载器没有使用该回写值，不能据此解释认证失败。对照同版原厂模块，配置和认证请求的长度、元数据位置、PAS ID 与当前实现一致。
- `2579ea3e5b6e` 使用 SCM 返回的归属掩码恢复内存，捕获配置和认证阶段的失败通知，拒绝用提前到达的 READY 放行。调试版在认证校验失败且复位未实现时，完成启动结果通知后查询一次保留的来宾。仅此只读查询设 500 毫秒回复超时，原始认证和清理结果各自保留。
- guest7 的 125 项主机测试、专项检查和关闭板级配置的 44 个对象编译通过。ThinLTO Debug 与 Release 均通过启动镜像、15 个模块及 1935 项符号 CRC 校验。两版各 8 份设备树及四个 AK3 的清单、XZ 载荷回读一致。modpost 仍有 4 个导出符号未生成版本。SukiSU 使用此前 guest2 包中与构建脚本摘要匹配的 KG6 模块，仍有 66 项导入及缺少 CRC 的警告。未实刷 guest7，尚未确认 RM 拒绝原因和来宾启动结果。

## WCN7850 息屏断线后计划扫描

- 国行 OS4.0.2.0.XNKCNXM、A 槽、启动计数 183 的 `tx1` 在三次熄屏断线后均出现 PNO 启动重试耗尽。最后一轮 nl80211 计划扫描返回错误 95。固件公开网络检测能力，驱动却未注册运行时计划扫描。最长一次约 2 小时 31 分钟后亮屏才重连。两次 WoW 取消认证事件均在 RTC 恢复后处理，无法据此确定接入点取消认证的原因或 WAKE# 是否漏报。
- 同一轮 59 次系统休眠恢复中，55 次由 RTC、2 次由电源键、2 次由触控触发。熄屏约 2 小时 46 分钟，系统统计放电 124 mAh。其中一段断网期间显示电量从 98% 降至 87%，电荷计数从 2971 降至 2906 mAh。两种读数变化不一致，不能据此估算无线芯片独立功耗。
- `c79844ce0956` 接入 WCN7850 运行时固件扫描，处理匹配、完成、取消和休眠保留。区分固件唤醒原因与物理中断，给断线、匹配和收包提供有限处理时间。保留原有 DTIM、30 秒固件保活请求、系统闹钟和指纹策略。`7788b99c2395` 增加扫描计划、生命周期和休眠条件测试。
- `pno1` 的 ThinLTO 调试版和普通版通过启动镜像、15 个模块及 1935 项 CRC 校验，四个 AK3 包的 XZ 载荷回读一致。123 项主机单测和关闭板级配置的 43 个对象编译通过。SukiSU 配套模块仍有 66 项导入与缺少 CRC 的警告。尚未实测固件匹配、保持熄屏重连、定向收包唤醒及联网待机功耗。

## ThinLTO 默认配置（尚未提交）

- 基于 `4eb5a888d72c`，Vermeer 从 Kconfig 默认的 `LTO_NONE` 改用 Clang ThinLTO，并提供 `LTO=none` 对照构建。此前用户反馈启用 ThinLTO 后画面停在 Redmi 标志，缺少对应镜像和启动日志，无法确定阻塞阶段。
- 使用 OS4.0.2.0.XNKCNXM 全量 OTA、Android Clang 22.0.2 和默认 DDK 模式构建普通版 `thin1` 与 `none1`。两版均通过 `verify-boot` 和 `verify-modules`，各校验 15 个模块和 1935 项符号 CRC。反汇编确认两版均在扫描设备树前调用板级 `arm64_override_fdt()`，按函数名比对的 1206 个初始化回调顺序一致。未做实机验证。
- 两版内核导出的 18959 个符号名称相同，CRC 全部不同。`GENDWARFKSYMS` 依赖 `!LTO`，ThinLTO 使用 `GENKSYMS`。`thin1` 的 `cpufreq_frequency_table_verify`、`inet_rcv_saddr_equal`、`inet_sk_get_local_port_range` 和 `inet_csk_get_port` 未能生成版本，所构建的外部模块没有导入这四个符号。两版预编译 SukiSU 模块均缺少 CRC 记录，另有 66 个导入不在内核导出表中，未验证加载。

## 图形缓冲区导入与 VM_BIND 相互等待

- 国行 OS4.0.2.0.XNKCNXM、A 槽、启动计数 176，运行内核 Build ID 与 `wifi2` 调试版一致。SukiSU 管理器渲染线程在释放 GEM 句柄时阻塞，随后 SystemUI 导入 PRIME 缓冲区受阻，手势输入超时，系统重启了 SystemUI。此次未见此前的 GMU GPU_SET 超时、GPU 地址转换故障或抢占超时。
- 再次滑动并切换任务时，27 组相距不到 200 毫秒的配对采样同时出现 PRIME 导入在 `dma_buf_map_attachment` 等待 KERNEL fence、VM_BIND 工作线程经 `drm_gem_object_free` 进入 `dma_buf_unmap_attachment_unlocked` 等待预留锁。另有 13 条 GEM 创建或导入等待栈。已据对应内核核对调用点，采样无法直接比对锁对象地址。
- `dcc79fe73a19` 对 Vermeer 上导入对象的 VM_BIND 页表更新使用 `DMA_RESV_USAGE_BOOKKEEP`。ACK 原实现标为 KERNEL，导入可能持有预留锁等待同一串行队列内的任务，阻塞其他客户端获取设备的对象名称锁。保留显式同步、实际数据读写的 fence 和回收器等待。`02fa49139fa9` 增加主机模拟及关闭板级配置的编译覆盖。
- 同版 ROM、A 槽、启动计数 177，实机 Build ID 与 `vmbind1` 调试版匹配，KernelSU 模块已加载。用户重复滑动管理器、切换多任务和下拉通知栏，反馈一直流畅。开机后第 151 至 216 秒共采样 100 次，未见前述 PRIME 导入与 VM_BIND 解除映射相互等待，未见 GEM 句柄阻塞。复查时 SystemUI、SurfaceFlinger 和管理器进程未更换，本次启动未见新增 ANR 或 GPU 超时。仅覆盖短时复测，随机卡死仍需长期观察。

## WCN7850 发送缓冲区对齐与握手排查

- OS4.0.2.0.XNKCNXM、A 槽、启动计数 179，运行内核 Build ID 匹配普通版 `thin1`。休眠成功计数为零时，5 GHz 和 2.4 GHz 共出现六次原因 15，重连日志可见反复收到握手消息 1 并尝试发送消息 2。另两次 5 GHz 连接完成握手，DHCP 未获得地址，约 18 秒后框架因 IP 配置丢失主动断开。临时关闭节电 30 秒未恢复，已还原。未运行同源码关闭 LTO 的对照测试。
- `4d756487d8c2` 修复 WCN7850 对齐路径在首尾空间均不足时替换并释放 skb、后续仍引用旧控制块的问题。Vermeer 只扩展数据区，扩展失败时由调用者释放原 skb。调试版增加限频的 EAPOL 发送完成记录。`e72820321524` 覆盖 127 种非零偏移、扩容失败后重试与关闭板级配置的对象编译。故障现场没有记录命中该分支，仍需实机验证 `tx1`。

## Wi-Fi 待机断流与恢复

- OS4.0.2.0.XNKCNXM、A 槽、启动计数 175 的 guest6b 在联网验证通过并息屏后出现 IPv6 路由器邻居探测失败，随后 DNS 超时。系统持续显示关联，数小时后本地以原因 4 断开。重连时同一 BSSID 的频率由 5240 MHz 变为 5220 MHz，接入点返回状态 53，supplicant 清除了 PMKSA 缓存。缺少内核日志，无法确定换信道时间、固件是否上报 CSA 或 WoWLAN 设置是否失败。
- `773fe899f4f1` 在 Vermeer 上回滚部分成功的 WoWLAN 协议卸载、硬件过滤、保活和 PNO 设置，回滚失败时请求固件恢复。固件报告 CSA 时为关联的普通 STA 预留接收后续信标的时间。
- `6fb8075079e8` 在普通单链路 STA 的 IPv6 路由器邻居失败时请求 mac80211 复查接入点，按关联限频。断开时注销回调并撤销排队任务。保留固件节电、s2idle 和用户空间的认证缓存管理。
- `4f5bebfccd17` 增加邻居类型与接口筛选、计时回绕、断开取消、CSA 和 WoWLAN 部分失败注入测试。wifi2 尚待拔线长待机、路由器换信道、重连与耗电实测。

## Wi-Fi 开机连接与扫描恢复

- 在 `29c6e69220bb` 的基础上修正普通硬件扫描优先级未写入 WMI 命令的问题。启动超时后先检查迟到的启动事件，再带原请求编号和 vdev 进入取消流程。此前 STARTING 状态无法匹配 CANCELLED 回复，可能额外等待 3 秒。仅在取消命令提交成功且再次超时时请求固件恢复。
- OS4.0.2.0.XNKCNXM 的 guest1 历史排查摘要记录了 5 GHz Wi-Fi 7、160 MHz 下多次关联后收到原因 15。为避免反复尝试同一组参数，对同一 STA 和 BSSID 增加 120 秒的 HE、最高 80 MHz 兼容窗口。主机模拟覆盖原因码、链路类型、带宽、BSSID、到期及扫描取消。兼容性假设、首次联网耗时和故障恢复效果待实机验证。

## OS4 预读和服务接口复查

- `c56464f70941` 增加采样与取回计数，`c875f7e0f788` 修复版本探测。此前国行 OS4.0.2.0.XNKCNXM A 槽启动计数 149 的调试版上，iorapd 识别 3.0.0。计算器 HOT 启动去掉预热后每组 6 次，预读关闭和开启的 TotalTime 中位数分别为 97.5 和 101.5 毫秒，两组均未发起采样。开关恢复 false，服务停止。另行手动采样一次返回空记录，未证实预读命中或加速。
- 同版 vendor 的 `init.target.rc` 引用 20 个 MIGT 参数。对照 `f6dc468f8e00` 的 `game_attrs`，仍缺 `force_reset_runtime`、`force_stask_to_big`、`fps_variance_ratio`、`glk_fbreak_enable`、`glk_freq_limit_walt`、`mi_freq_enable`、`mi_viptask`、`stask_candidate_num`、`super_task_max_num` 和 `target_delta`。另有 28 个 Metis 参数和两个 MIST 参数。原厂 `libturboschedmanager.so` 的 `triggerBoostAction` 使用 Metis 的 `mi_boost_duration` 和 `/dev/metis`，后者与 `/dev/migt` 共用设备标签。静态引用无法证明运行时调用或调度效果。
- 同版 `vendor.vm-mgr` 默认 disabled，`vmmgr` 引用 `/sys/kernel/load_guestvm/boot_guestvm`。该路径与 qcrosvm 报错中的 `load_guestvm_cpusys_vm` 不同，不能据此认定两者共用启动接口。

### guest6b 实机复测

- 国行 OS4.0.2.0.XNKCNXM，A 槽启动计数 170。运行 `d4cd52b2117b` 对应的 guest6b Debug，Build ID 匹配，设备上的五个来宾固件与同版 OTA 逐项核对 SHA-256 一致。完成内存交接和 RM 配置后，认证请求 0x5600000a 返回错误 8。交接前 `readback=match`，未进入初始化，复位请求返回未实现。qcrosvm 因 -22 退出，管理器的属性仍显示 running。
- `auth_log=absent` 表示启动设备树未提供该诊断所需的日志描述。运行树和内核也无 RM 日志入口，本次无法取得 RM 拒绝认证的内部原因。同版原厂内核的 qcrosvm 运行结果仍缺实机对照。

### guest5b 实机复测与 guest6b RM 日志诊断

- 国行 OS4.0.2.0.XNKCNXM，A 槽启动计数 169，guest5b Debug 的 Build ID 匹配，KernelSU 已加载。交接前 `readback=match`，认证请求仍返回 RM 错误 8，尚未进入初始化。复位请求返回未实现，qcrosvm 因 -22 退出。
- `d4cd52b2117b` 对照同版 `tz_log_dlkm.ko` 的设备树描述和日志读取逻辑，调试版仅在两份设备树确认 Gunyah 预留区范围后，读取已声明的日志。原厂驱动把头部第二个字解释为可读字节数。诊断只检查认证期间新增的最后 4 KiB，`boot_status` 仅记录固定类别。长度不增长的情况下，无法区分无新消息和缓冲区内容被覆盖。
- guest6b 通过 118 项主机测试和关闭板级配置的 40 个对象编译。Debug 和 Release 都完成 `config`、镜像构建、`verify-boot` 和 `verify-modules`，各校验 15 个模块及 1935 项符号 CRC。两种模式分别复核八份打包设备树，四个 AK3 的清单和 XZ 载荷通过回读校验。Release 不含日志读取代码。SukiSU 仍有 66 项导入及缺少 CRC 的警告。guest6b 的日志描述可用性和认证结果待实机确认。

### guest5b 来宾元数据写入顺序与预留区清零

- `990f88940b2b` 对照同版原厂 Gunyah 驱动，将 MDT 元数据写入提前到加载固件分段之前，同时移除了预留区清零。主机模拟将 4 MiB 预填为 0xcc，用国行 OS4.0.2.0.XNKCNXM 的 MDT、b01 和 b02 运行各版的 `stage_image`，模拟分段复制和内存映射，发现 guest5 会将 3657087 字节未覆盖的内容随整块内存借给来宾。
- `8851211fb20b` 恢复交接前整区清零，保留元数据先写及分段范围限制。上述模拟中 guest5b 与 guest4 的最终 4 MiB 逐字节一致。加载顺序对 RM 认证的影响待实机确认。
- guest5b 编译时工作树包含并行开发的 ath12k 扫描恢复改动。117 项主机测试、关闭板级配置的 39 个对象编译通过。Debug 和 Release 均通过启动镜像、15 个模块及 1935 项符号 CRC 校验。四个 AK3 包的清单和三项 XZ 载荷回读一致。SukiSU 仍有 66 项导入和缺少 CRC 警告。

### guest4 交接前回读实机复测

- 国行 OS4.0.2.0.XNKCNXM，A 槽启动计数 167、168，均匹配 `08963d5e4bb3` 对应的 guest4 Debug 构建 ID。两次均通过固定 VMID 确认，交接前 `readback=match`，配置完成后认证 RPC 返回 8，未收到 VM 状态通知，写入方未超时。复位请求返回未实现，保留 VMID。两次 qcrosvm 都因启动返回 -22 退出。计数 167 时管理器属性仍显示 running。
- 计数 168 时五份来宾固件与同版 OTA 的 SHA-256 分别一致。回读只覆盖主机交接前的元数据副本、ELF 头和两个加载段，无法证明 RM 看到的内容或签名认证结果。原厂资源管理器驱动也把原始错误 8 映射到 -22。当前没有 RM 内部日志，无法确认具体拒绝原因。
- 同版 vendor_boot 的八份原厂设备树均无 `qcom,no-shutdown`，原厂宿主驱动依赖该属性选择永久转交内存。来宾设备树的 `vm-attrs` 不能替代这一宿主属性。离线对照本地 OS4.0.3.0.XNKCNXM 镜像包，b00、b01 和 b02 相同，b03 和 MDT 内容不同。未混用固件，未改变认证或内存归属策略。

### guest3 认证回复与 guest4 交接前检查

- 国行 OS4.0.2.0.XNKCNXM，A 槽启动计数 165，`guest3` Debug 的 Build ID 匹配，KernelSU 已加载。五份固件与同版 OTA 逐项核对 SHA-256 一致。RM 在认证请求 0x5600000a 返回原始错误 8（按 ACK 定义为校验失败），尚未进入 VM_INIT，也没有 VM 状态通知。复位请求返回未实现，保留 VMID。qcrosvm 已退出，服务属性仍显示 running。
- `08963d5e4bb3` 对照原厂资源管理器驱动处理固定 VMID 的空回复和 4 字节回复，释放回复缓冲区，编号异常时停止交接。调试版在交给 SCM 之前回读已写入区域，比对元数据副本和 OS4 的 ELF 头、两个加载段的 SHA-384。该结果仅用于定位，保留 RM 认证及失败清理。主机以真实 OTA 数据核对通过，分别改变两个段和元数据可识别对应差异。
- `guest4` 构建包含工作树未提交的 Wi-Fi 重试改动。117 项主机测试和专项检查通过，关闭板级选项编译 40 个对象。Debug、Release 均通过启动镜像、15 个模块及 1935 项符号 CRC 校验。四个 AK3 包的清单和 XZ 载荷回读一致。SukiSU 仍有 66 项导入和缺少 CRC 警告。未实刷 guest4，尚未确认认证失败的根因。

### guest2 实机复测与 guest3 认证诊断

- OS4.0.2.0.XNKCNXM，A 槽启动计数 163，`guest2` Debug 的 Build ID 匹配，KernelSU 已加载。五个来宾固件文件与同版 OTA 逐个核对 SHA-256 一致。内存交接、借出和配置成功，认证返回 -22，未进入初始化。清理返回 -95，未释放 VMID。启动早期日志已滚出，无法由 errno 确定 RM 原始错误。
- `dfeb2dc39312` 在调试版的固定来宾线程中分别保留启动和清理的最后一条完整 RM 回复的请求号、错误码和长度。原厂认证请求的参数类型、PAS ID、请求大小和元数据布局与现有代码一致，未改认证参数。若写入方在借出或配置期间放弃等待，返回后进入清理。
- `guest3` 构建包含主工作树未提交的 Wi-Fi 握手重试改动。115 项主机测试及专项检查通过，关闭板级配置编译 40 个对象。Debug、Release 均通过启动镜像、15 个模块及 1935 项符号 CRC 校验。四包清单及三项 XZ 载荷回读一致。SukiSU 的 66 项导入和缺少 CRC 警告仍在。未实刷，认证失败原因待确认。

### guest1 实机复测与 guest2 的 RM 认证路径

- OS4.0.2.0.XNKCNXM，A 槽启动计数 159，`guest1` Debug 的 Build ID 一致，KernelSU 已加载。qcrosvm 进入 `boot_vm_v1`，等待 READY 时收到状态 8，OS 和应用状态均为 0，未发生写入超时。PAS 关闭返回 -22，未释放 VMID。qcrosvm 因 EIO 退出，qvirtmgr 的来宾属性仍为 running。
- 同版 OTA 的 5.15.197 内核及 vendor_boot、vendor_dlkm、system_dlkm 中未发现旧版启动节点字符串。system_ext 中 qcrosvm 的 Build ID 与崩溃记录一致，包含设备接口和旧版 sysfs 路径。原厂 `gunyah.ko` 的 `gh_vm_ioctl_set_fw_name`、`gh_provide_mem` 和 `gh_vm_configure` 显示固件经内存交接、RM 配置、认证和初始化。静态对照未证明原厂实机启动成功。
- `ffdf642b2759` 在 Vermeer 旧版 RM 上沿用受限的固定来宾入口，改用上述安全加载顺序。使用同版 modem 固件核对两个加载段和 16500 字节签名元数据，尾部偏移 0x3fb000，无重叠。115 项主机测试与专项检查通过。Debug 和 Release 均完成 `config`、构建、`verify-boot`、`verify-modules`，各校验 15 个模块和 1935 项符号 CRC。四个 AK3 包清单及解压载荷一致。SukiSU 的 66 项导入及缺少 CRC 警告仍在。未实刷 guest2，内存交接、RM 认证和启动仍需设备验证。

### guest1 来宾认证与失败清理

- `7605d6376569` 对照 OS4.0.2.0.XNKCNXM 的 `mdt_loader.ko` 分段加载失败路径和 ACK 的 `qcom_q6v5_pas` 元数据管理。此前 `cpusys_vm` 使用一次性 MDT 接口，PAS 初始化后立即释放元数据，分段加载或认证失败会直接释放 VMID。现保留元数据至认证返回，PAS 初始化成功后遇错先关闭 PAS，关闭失败则保留 VMID。忽略认证前的旧通知，锁存首次初始化失败、退出或复位通知。调试版保留通知阶段、OS 和应用状态及清理结果。
- 同版 ROM 输入下，114 项主机测试及专项检查通过。Debug 与 Release 分别完成 `config`、构建、`verify-boot` 和 `verify-modules`，每版校验 15 个模块和 1935 项符号 CRC。四包的 ZIP、两份摘要清单及三项 XZ 载荷回读一致。SukiSU 预编译模块有 66 项导入不在内核导出表，且无 CRC 记录。未刷机，尚未确认 wake4 状态 8 的根因或 guest1 实机启动结果。

### wake4 复测和 v1.0 预发布包

- OS4.0.2.0.XNKCNXM，A 槽启动计数 157，运行 `wake4`，调试内核 Build ID 一致。KernelSU 已加载，Wi-Fi 已连接。来宾请求已完成 MDT 加载和 PAS 认证，等待 READY 时收到初始化失败状态 8，返回 -5，调用方未超时。未确认来宾内部失败原因。
- `cf7423e3a7cb` 将 AK3 的内核、原始 legacy LZ4 覆盖层和实际嵌入 vendor_boot 的设备树分别以 XZ -9e 压缩。对照原 wake4 Debug 普通包和 SukiSU 包，分别减少 250764 和 250762 字节，三份载荷还原后逐字节一致。114 项主机测试及脚本检查通过。Release 与 Debug 均校验启动镜像、15 个模块和 1935 项 CRC。四个 ZIP 均通过清单检查，在 QEMU 用户模式中用包内 ARM64 工具修补同版原厂镜像副本，核对输出长度、内核、设备树、覆盖层、fstab 和模块选择。未在 Recovery 实刷新版 ZIP。

### wake3 来宾启动错误与 wake4 诊断

- 国行 OS4.0.2.0.XNKCNXM，A 槽启动计数 156，运行 `wake3`，Build ID 一致，KernelSU 已加载。开机约 280 秒时 2.4 GHz Wi-Fi 仍连接，尚未尝试系统休眠。来宾加载器已绑定，启动节点存在且标签为 vendor_sysfs_guestvm。RM 接收中断有活动，qcrosvm 报启动返回 EIO 后退出。观察到 cpusys_vm 线程三组 DAC 能力拒绝，固件也可由 ueventd 回退加载。早期内核日志已滚出，无法确认失败步骤或将其归因于权限。
- `0e44fc0c5055` 参照原厂加载顺序保留映射至 PAS 认证结束，并在交给安全固件前执行写屏障。仅调试版提供 root 只读的 boot_status，用于区分固件请求、MDT、PAS、来宾就绪和 RM 启动错误。未改变认证条件、权限策略或再次尝试启动来宾。该时序调整对 EIO 的效果待实测。
- `wake4` 调试内核 Build ID 为 `35058f1615005035ee43d1891f24dc1d66b957fa`。113 项主机测试及脚本检查通过。普通配置编译 7 个相关对象，确认不含状态节点。关闭板级配置抽编 39 个公共对象。启动镜像、15 个模块、1935 项符号 CRC、两份 ZIP 清单和内核一致性校验通过。SukiSU 导入和 CRC 限制同下。未刷写本版。

### wake2 实机复测与 wake3 来宾加载器

- 国行 OS4.0.2.0.XNKCNXM，A 槽启动计数 155，运行 `wake2`，Build ID 与本地调试镜像一致。KernelSU 模块已加载。约 112.5 秒隐藏指纹图标，169.47 秒和 175.69 秒由 GT9916 的 Doze 路径识别单击，系统分别在约 12 和 8 毫秒后请求显示图标。用户确认图标亮起、Wi-Fi 正常，复查 2.4 GHz 仍连接。约 200 秒时系统休眠成功和失败计数均为 0，这一轮仅覆盖 Doze。
- 同次启动拔线熄屏复测，s2idle 成功 2 次，先由 RTC 唤醒，最后一次实际休眠约 185.75 秒，由 Goodix 触控 IRQ 唤醒。恢复时记录到固件单击，随后系统请求显示指纹图标。用户确认图标亮起且 Wi-Fi 正常，接回后 2.4 GHz 连接处于 COMPLETED。另有 4 次休眠尝试中止，3 次最后活跃源为 eventpoll，1 次 alarmtimer 返回 -16。未测整夜耗电、跨频段重连或长时间稳定性。
- `86fd5a9ee534` 的旧版资源管理器、两路中断和辅助设备均已注册。cpusys_vm 驱动存在但未绑定，qcrosvm 仍因启动节点缺失而退出。未保留探测错误码，无法确认具体失败分支。`076a76666aa0` 对照 SM8550 来宾加载器，在探测时校验 SCM、资源管理器及固定预留区，取消对可选 PAS 能力查询的依赖。启动仍须通过 MDT 加载和 PAS 认证。补充加载阶段的错误日志及失败路径测试。
- `wake3` 调试内核 Build ID 为 `b88b3566c99d1884a17578e0ac56f32c03164ddf`。112 项主机测试及脚本检查通过。普通配置编译 7 个相关对象，关闭板级配置抽编 39 个公共对象。两种配置的请求和生效配置与上版仅版本字符串不同。启动镜像、15 个模块、1935 项符号 CRC、两份 ZIP 的清单和内核一致性校验通过。SukiSU 导入和 CRC 限制同下。本版尚未刷写，来宾加载器绑定与启动结果待验证。

### wake1 复测与 wake2 调试镜像

- 国行 OS4.0.2.0.XNKCNXM，A 槽启动计数 154，运行 `wake1`，KernelSU 已加载。用户复测单击未亮指纹图标，Wi-Fi 正常。前 304 秒内未见此前的握手原因 15 或扫描启动超时。约 135 秒进入 Doze，140 秒隐藏图标，约 229 秒才首次尝试系统休眠。采样结束时休眠成功 0 次、失败 5 次，无法从这次复测判断深度待机后的重连和功耗，也无法确定用户单击的准确时刻。
- `a72dad5a547b` 补充面板息屏而系统仍处理坐标时的单击识别。按面板通知、设备唤醒权限和 ROM 手势掩码过滤，保留指纹按压与普通输入。休眠期间每轮仅首次手势中断提供 250 毫秒保护，有效单击继续保护 1 秒。不改变系统定时器取消休眠的行为。
- `wake1` 已保留资源管理器的两组队列和中断，但没有注册 RM 中断或固定来宾启动节点，qcrosvm 仍报告节点缺失。对照同版 gh_ctrl 和 gh_msgq，`86fd5a9ee534` 增加经设备树、运行级别、原厂 UID、API 版本检查的旧版识别和队列收发。保留 PAS 认证和固定来宾限制，不为旧版队列开启额外的中断唤醒。尚未实测资源管理器注册和来宾启动。
- `wake2` 调试内核 Build ID 为 `3a623bee9b4c47e3841120de5c5ad5c35215690d`。110 项主机测试和脚本检查通过。普通配置编译 7 个相关对象，关闭板级配置后抽编 39 个公共对象。两种配置均通过板级配置校验。启动镜像、15 个模块、1935 项符号 CRC 和两份 ZIP 清单及内核一致性检查通过。SukiSU 模块仍有 66 项导入不在 vmlinux 导出表中，且无符号 CRC 记录，需单独验证加载。未刷写本版。

### 待机唤醒与重连

- 国行 OS4.0.2.0.XNKCNXM，A 槽启动计数 153，运行 `gmu1`。开机约 44 秒已出现原因 15 的四次握手超时，早于保留日志中约 364 秒的首次 s2idle。后续既有握手成功，也有连续收到第 1 帧并尝试发送第 2 帧后超时的记录。ath12k 另有四次硬件扫描启动超时。未见足以归因于 MHI 恢复失败的证据，日志也不能证明第 2 帧已送达路由器。
- `29c6e69220bb` 对普通 STA 采用原生 802.11 发送，避免 EAPOL 单独切换为固件转发。仅在允许设备唤醒且关联成功时保护 4.5 秒，保留 `2444ce24e4f0` 的 WoWLAN 策略。订阅扫描启动失败，扫描开始前出队时唤醒等待方并按失败清理。尚需对照两频段握手、待机重连、吞吐和耗电。
- `8d0a33ec6cfc` 对照 GT9916 原厂模块和同版系统设置的模式 10、16，修正 `32765fcade1e` 中的图标开关和手势类型偏移。按非交互状态过滤手势，唤醒 IRQ 不提前读 SPI，恢复时在复位前核验并分发锁存事件。有效单击上报 KEY_GOTO 并保护 1 秒。未启用实验性掌压和游戏固件命令。运行中的 `gmu1` 早于上述手势实现，尚未实测新版本。
- `wake1` 调试内核 Build ID 为 `3cf21cae972ca88ce12c9afeeab46a46478cd5ea`。108 项主机测试及脚本检查通过。普通配置单独编译相关对象，关闭板级配置后抽编 39 个公共对象。启动镜像、15 个模块、1935 项符号 CRC 和两个 ZIP 内核一致性检查通过。SukiSU 配套模块的导入和 CRC 限制同下。

### 调度、来宾系统、图形与预读

- `4d58a4d48f6a` 对应的 `turbo1` 在 `gmu1` 的未提交修复和 `32765fcade1e` 工作树上编译。对照国行 OS4.0.2.0.XNKCNXM 的 init、原厂模块和 TurboSched 调用，接入 MIGT 10 个缺失路径、Metis 28 个路径和字符设备、MIST 2 个开关。使用有界的调度提示、频率 QoS、互连带宽和延迟请求，未还原厂商私有调度算法。
- `9092175c8d33`。同版 A 槽运行 `gmu1` 时，只读检查见 qcrosvm 因专用启动路径缺失退出。固件和 4 MiB 预留区存在，运行树无 RM 节点。板级切换 FDT 时现检查并转换引导程序提供的队列与中断，在 Vermeer 上对该路径使用 HVC 检查 Gunyah UUID，跳过可选的同步 RM 日志查询。仅经真实 RM 和 PAS 启动固定来宾。参考 OnePlusOSS/android_kernel_oneplus_sm8550 的 `0d8983c498c432ea4e81c400e3dd8ee338890487` 中 `drivers/soc/qcom/guestvm_loader.c`。主机模拟覆盖错误设备树、认证失败、超时和清理。尚未确认 ABL 实际下发的外层资源或来宾启动结果。
- `turbo1` 调试内核 Build ID 为 `a62d329d075981a082d75123f4fdc934f5a7985e`，镜像布局、15 个 EROFS 模块及 1935 项符号 CRC 校验通过。普通配置单独编译受影响对象。两份调试 ZIP 的内核内容一致，SukiSU 组件另有 66 个导入不在 vmlinux 导出表内，缺少模块 CRC，未做本版实机验证。

- 国行 OS4.0.2.0.XNKCNXM A 槽启动计数 151，用户刷入带 SukiSU 的发行版后画面冻结。备份的 boot 内核与本轮发行版 Image 逐字节一致，Build ID `a3e11a081bac50f54583f2e5cf716fb02d56b3f1`。约 39.8 秒出现 GMU GPU_SET 握手超时，随后出现 GPU 地址转换故障、恢复和抢占超时，显示提交线程等待 DMA fence。10 秒内仍有 843 个触控同步帧。iorapd 已停止，采样计数为零。触发原因尚未确定。
- 备份并核验故障版三分区后，恢复启动计数 149 使用的 boot 和 vendor_boot，完整回读一致，init_boot 哈希相同未改写。重启一次后计数 152，运行调试版 Build ID `af9b04a061d8f714958c47c874f5c2a731f384e6`，A 槽成功，SELinux Enforcing。用户确认画面和触控恢复，启动后 57 秒未见相同 GPU 错误。此结果只验证回退，不能证明故障已修复。
- `0de8c7f960b1` 对应的 `gmu1` 调试版（Build ID `8e6c0ea0ee38e2ddb5f07a32141c863598760195`）。ACK 6.18.68 的 `msm_gpu_submit` 未检查运行时唤醒和硬件初始化结果，恢复后也会直接重放。Vermeer 现在仅在初始化超时且 GPU 确实挂起后重新唤醒一次。失败时由 DRM 调度器向调用方返回错误，不分配硬件序号。若复位后的初始化失败，则终止剩余任务并通知等待方。主机模拟覆盖电源管理失败、重试边界及双队列取消。尚未在设备上复现或验证首次 GMU 超时的诱因。

- `9a56a1c7bffb` 修复的 `08f33c116239` 热页扫描可能先耗尽 32 MiB 额度，再在保存阶段丢弃不支持的文件。现将路径和文件大小检查提前，保存时复查，并为进程、地址空间、锁和页表遍历增加计数。主机模拟验证两个不合格映射排在 APK 前面时仍能扫描 APK。此前实机空记录的原因仍待复测。
- `236a91663389` 更新测试。`f6dc468f8e00` 在遮挡时追加 Display Off，原测试仍按亮度包结尾读取 DBV。改为以末条命令起点定位亮度，并按 `32765fcade1e` 核验遮挡时的 HS 0x28、20 毫秒延时和恢复时先发 HS 0x29。仅更新测试。

## OS4 触控恢复与后续服务验证

- `3b4da639aece` 默认关闭 GT9916 掌压和游戏固件命令，保留直接坐标、FOD、手指状态和倍率。旧版开机即失去触控时，掌压状态为 1 的一次采样内中断增加 423 次却无触点事件，临时关闭后恢复上报。系统会重新开启掌压。固件 ACK 无法验证真实触控，观察结果尚不能区分掌压误判与命令竞争。
- 国行 OS4.0.2.0.XNKCNXM 的 A 槽已备份并校验三份启动分区，只更新 `boot_a`，回读通过。启动计数从 144 到 145，恢复版 Build ID `072317cc1abee6883b2f3043fa2fddec572ee859`。Boot Control 成功，SELinux Enforcing。启动阶段仅观察到 0x90 和 0x91，连续三轮采集到 839、1161、297 个同步帧，用户确认点击、滑动和熄屏再亮屏均正常。
- 同一恢复版临时切换 `persist.sys.stability.PrereadEnable`，各组去掉预热后分别统计 5 次 HOT 启动。设置的 TotalTime 中位数从 116 到 119 毫秒，计算器从 132 到 117 毫秒。设置 UID 为 1000，低于采样门槛。开启后守护进程在运行，但采样检查点均无缓存记录，无法据此确认命中或加速。测试后已核对开关恢复 false，服务停止。
- 恢复版仍有 8 条启动警告。后续 `d8ffd12ce5bc` 根据 IPA AP 和 uC 的双单元 DMA 池声明地址和长度位宽，`d220b366c65f` 跳过无法写入源和目的节点的互连调试客户端，保留互连统计。
- `dbd1cb090af7` 增加当前线程的 mi_log 延迟快照，`211a458d53a6` 增加只观察请求的频率看门狗，`386d40122f2a` 增加 MIGT 同进程唤醒链。此版原厂 `migt_mmap` 直接返回 0，未发现页映射。`vendor_init` 对 `/dev/migt` 的 getattr 被拒绝，实际字符设备已有 `migt_dev` 标签。另有 `migt_file` 文件和目录访问拒绝。未放宽权限。
- `d315cfea2357` 根据同版 DTBO 54 和 GT9916 驱动接入实验性专家预设及报点率开关。`e7c433650fbd` 增加 SK hynix CLD 状态查询，未启动整理。`d21defe99d43` 增加板温检查。恢复版实测 39 个热区中缺少原厂虚拟板温所需的六路 ADC5 Gen3 输入，仅有 battery，对应的板温输出为空。
- `poweroffm64` 启动时设置 `u:r:poweroffm64:s0` 返回 Invalid argument，程序标签为 `vendor_file`。`qcrosvm` 所需的 `/sys/kernel/load_guestvm_cpusys_vm/boot_guestvm` 仍缺失。未修改 ROM 策略或创建占位节点。
- 第二轮同 ROM A 槽备份三份启动镜像后更新 `boot_a` 和 `vendor_boot_a`，保持 `init_boot_a` 不变。启动计数 146，Build ID `299a78ebe678199840153bbed2d4d760047bad7a`，约 33 秒进入系统。触控采到 276 个同步帧。mi_log 连续两次返回 64 字节，CLD 等级和操作状态均为 1，FBO 支持位 1、进度 0，健康报告 1025 字节。MIGT 和看门狗均保持默认关闭。两条 debugfs 警告消失，IPA 不再报告缺少地址和长度字段，设备树的两条首次告警转移到 CVP。
- `a60e4116213d` 为 CVP 的三个 SMMU 子节点各声明一个地址单元和一个长度单元，与 EVA 驱动读取的两个 u32 一致。`20d5b164406d` 仅在四个指定显示和 GPU 分支存在启动投票但硬件确认已停时跳过临时引用，保留运行期启用和超时检查。
- 最后一轮同 ROM A 槽重新备份并核验三分区，仅更新 `boot_a` 和 `vendor_boot_a`，两分区完整回读通过。启动计数 147，调试版 Build ID `61cee8f35569e96b3910c82e9e5a4f36ce34381c`。约 31 秒完成启动，Boot Control 成功、SELinux Enforcing、KernelSU 在运行。从开机 0 秒起的日志和启动后复查均未见 `WARNING: CPU`，原来的 8 条警告均未复现。DSI 已连接，SurfaceFlinger 在运行，GPU 固件初次加载失败后从备用位置成功加载，观察到 220 和 680 MHz。一次 12 秒采样收到 621 个触控同步帧和 65 个 BTN_TOUCH 事件。
- 最终版 mi_log 两次读回 64 字节，节点标签为 `proc_mi_log`，UFS 查询与上一版一致。虚拟板温输入缺失、MIGT 拒绝、Guest VM 节点缺失和 poweroffm64 启动异常仍在。未验证实验触控模式、实际游戏负载、激活后的频率看门狗或主动存储整理。普通版和调试版通过镜像校验、15 个 EROFS 模块及 1935 个符号 CRC 校验，关闭板级配置后各编译 30 个共享对象，主机回归通过 89 项。

## OS4 小米服务和内核接口适配

- `9ac05955c4ba` 恢复服务布局、温控、红外和 ICMP。以下子系统按国行 OS4.0.2.0.XNKCNXM 实际模块与服务布局适配，参考 [dada 的 Millet 和 mi_memory 接口](https://github.com/klarnet2009/dada-closed-modules/tree/052862f0c48b492fccd05a9848f389ce06c7f3b4/ported)。未加载原厂 5.15 内核模块。
- `cb61c953acc8` 接入 Millet Binder 状态查询、信号和 TCP 事件。模块 3 的查询 UID 位于字节 72，回复走模块 2，进程、线程与忙闲字段位于字节 112、116、120。
- `7f9f25343c7e` 补 GT9916 掌压命令、状态位和游戏参数打包。`bac800cc8743` 补 MiMD 与异常日志队列。`4624452767a4` 补帧负载、GLK 投票边界和 WALT 的前台渲染线程提示。`08f33c116239` 实现 iorap v3 区间及受限热页采样。`df2583cbcfc3` 补主机回归。
- `9f96feee1626`、`e06a9bf9dfc3`、`2ab774b682e4` 接入 UFS 健康、CLD 等级及 FBO 只读查询。首次调试版实测 `hr` 返回 I/O 错误。6.18 对 0xd0 默认按 10 字节发送，缺少字节 11 的回传长度。固定的 12 字节只读请求在同一 LUN 返回 110 字节，`71442b2deef4` 改为显式设置 CDB 长度。
- 本轮在 A 槽两次备份并核验三分区，只更新 `boot_a`。启动计数从 141 到 143。第二次内核 Build ID `7bf328e411e689a32bc4b14b0be901e6f00988b4`，约 34 秒进入系统，Boot Control 成功，SELinux Enforcing，保留的 KernelSU 模块在运行。50 秒内三次采样 MiMD、minetd、mi_thermald、蓝牙和 millet_monitor 的 PID 均不变，MiMD 回收数发生变化。
- 第二次启动实测 SK hynix UFS 4.0 的 `hr` 返回 1024 个十六进制字符加换行，CLD 等级 1，FBO 支持位 1、进度状态 0。掌压开关收到固件 ACK，模式查询返回边界。Millet 测试查询使发送计数增加 1。iorap v3 合成采样读回 348 字节、一个文件、两个区间并清理缓存，ROM 预读开关仍为 false。异常日志仅测试打开和 poll。未触发存储整理、真实游戏负载和异常上报。
- 启动仍见时钟、debugfs、设备树合计 8 条警告。qcrosvm 缺少 cpusys_vm 启动节点，poweroffm64 一次性服务收到 SIGABRT。板温仍为空，MIGT 默认关闭且存在 SELinux 拒绝记录。未确认这些问题的引入版本。

- 对照国行 `OS4.0.2.0.XNKCNXM` 的 vendor、vendor_dlkm、DTBO 53/54 和 6.18.68 生效配置。`34682746da96` 为保留 Boot Control，曾把蓝牙放到当时停用的 MiMD 路径。新版拆分覆盖层直接运行带原蓝牙标签的独立文件，保留 MiMD 和 minetd 的原厂启动声明，按 ROM 回读 MI_RIC 服务规则。旧覆盖层按已有文件名兼容。
- 在 `895e4813cf4b` 的 Millet Binder 通知和 `9eed547278a8` 的 MiNet 基础上，增加 SIGQUIT、SIGABRT、SIGKILL、SIGTERM 及一次性入站 TCP 通知。排除 ICMP 内嵌 TCP 引用。另按原厂 miicmpfilter 的通用 Netlink 协议接入 WLAN 目标不可达事件。
- 补充 Mi Thermal 与 MiMD 的部分内核接口，启用旧版内存控制器供 ROM 挂载。MiMD 回收按单次 256 MiB 目标限制，不复刻原模块多次扫描。MIGT 默认关闭，最低频率和温控最高频率独立投票。补充 GT9916 用户态手指状态、坐标倍率和 SE9 红外波形发送。
- 普通版与调试版使用同一套 OS4.0.2.0 输入，在独立目录构建。主机测试覆盖 MIGT 频率解析、温控限频输入、Millet 监听上限和单次消费、N11 状态通知、红外 DT 与服务布局。两版均执行镜像和 15 个模块校验。打包校验仍提示 SukiSU 有 66 个导入不在导出表内。
- 国行 OS4.0.2.0 A 槽调试版修正前实测，MiMD 三个分组均有进程，但服务约每 20 秒因写入 `/proc/global_reclaim` 失败而异常退出。原厂 16G 策略请求 393216 页，超过 4K 内核的 65536 页上限。超限请求由返回错误改为按上限回收，主机覆盖 8G 和 16G 策略，修正后实测见上。蓝牙已开启，Millet 累计发送报告从 45 条增至 55 条且无丢弃。板温节点为空，PMIC 板温为零，Thermal HAL 2.0 已连接但温度列表为空，尚未验证温度传递、限频变化及红外发射。

## 蓝牙 PAN 满长 ACL 修复与 IPv4 MSS 优化

- OS4.0.2.0.XNKCNXM A 槽、6.18.68-android17-6-4k-vermeer-v1 实机可配对，打开共享后起初能联网，随后 `bt-pan` 停发。三轮各有 7 次满长 ACL 写入返回 EINVAL，和控制器的 7 个发送额度一致。最后一轮重连时，监测到该连接实际下发 550 个 ACL 包，完成回报也是 550 个。临时限制到 512 kbit/s 仍能复现，已撤销。
- ACK 的 `HCI_MAX_FRAME_SIZE` 包含 1024 字节载荷与 4 字节 ACL 头。用户通道的 `writev` 还包含 1 字节包类型，原长度检查在去掉类型前拒绝 1029 字节写入。仅在 Vermeer 的 WCN7850 用户通道允许这一长度，并核对包类型和载荷长度。首版满长 ACL 对照包撤销 `9e875eff9fa2` 的 IPv4 TCP MSS 880 限制，恢复 ACK 转发逻辑。
- 同一 ROM、A 槽、6.18.68-android17-6-4k-vermeer-v1 调试版实机复测，运行内核 Build ID 与本次构建一致。K70 使用 Wi-Fi 上游共享约 139 秒，断开前 `bt-pan` 已发送 8771 包（7782902 字节），接口错误和丢包计数均为 0。断开时该连接未完成的 ACL 包为 0，重连后新接口双向收发恢复，累计发送至少 6604 包。用户确认持续上网与重连正常，偶有变慢。网页与下载混合负载未控制请求速率，不能据此判断链路带宽。仍有 L2CAP 写入告警，但未重现满长 ACL 写入返回 EINVAL 或持续停发。耳机音频和长时间共享待验证。
- 同一调试版上，K70 经 PAN 向另一台手机提供本地 HTTP 下载。两批交错测试共 10 轮、13.5 MiB，未见 TCP 重传。默认有效数据段 1448 字节和 MSS 960（带时间戳后有效数据段 948 字节）各 4 轮，平均速度分别为 104.4 和 131.0 kB/s，各轮满载 RTT 中位数再取中位数分别为 664 和 421 ms。另两轮在测试发送端限制约 16 段在途数据，平均 128.2 kB/s、RTT 同口径 126 ms。短测未控制无线共存，结果不能直接推算公网性能。
- 第二版仅对来自 `bt-pan` 的 IPv4 转发 PMTU 钳制增加 MSS 960 上限，常规 IPv4/TCP、BNEP 和 L2CAP 头加上数据可装入一次 1024 字节 ACL 载荷。保留满长 ACL 修复，不调整全局发送窗口。
- 同一 ROM、A 槽的第二版 Debug 内核 Build ID 与本次构建一致。Wi-Fi 上游共享期间，转发链 TCPMSS 计数从 0 增至 1877。抽样统计从 `bt-pan` 发出的 IPv4 TCP 包（IP 总长至少 800 字节），4476 包中 2881 包载荷为 948 字节、1223 包为 960 字节，没有载荷超过 960 字节。接口累计发送 9561 包、6439954 字节，发送错误和丢包均为 0，未见原满长写入错误。最快连续 10 秒接口发送均值为 138.2 kB/s，包含协议开销。用户确认上网正常、速度有改善。混合流量未作同一公网负载对照，无法量化提速比例。

## 未提交的 SNPE CPU 线程池自旋修复

- `photo11` 针对 `photo10`（OS4.0.2.0.XNKCNXM B 槽）开机初次进入相机预览严重卡顿、高延迟、画面抽搐且切换模式后缓解的问题。只读采集本次开机实机 `dumpsys media.camera`、`dmesg`、`/proc` 线程统计与 `debuggerd` 堆栈，确认相机首次打开时 `com.mi.node.aiasd.so` 经 `libcamera_scene.so` 回退到 `/vendor/lib64/libSNPE.so` CPU 后端，继承 `nice -19` 并在全部 8 个核心（`0–2` 与 `3–7`）创建 8 个工作线程。该库两处工作线程构造函数均将 `[this + 0x240]` 设为 2000.0 ms，空闲后以 `sched_yield` 忙等，53 秒会话内累计消耗约 129 秒 CPU、触发约 1549 万次非自愿上下文切换，将系统 CPU PSI 推高至 64%–85%，并在开流 120 ms 后立即触发 `cam_req_mgr` 连续 10 次 `WQ congestion, Skip Frame`，首段预览帧率降至 14.6 fps、最大帧间隔达 486 ms（最小间隔 2 ms），切换模式后帧率仍仅 21–25 fps。覆盖层在构建时将 `/lib64/libSNPE.so` 偏移 `0x1b3808` 与 `0x1b3c90` 的 `str x8, [x0, #0x240]` 改为 `str xzr, [x0, #0x240]`，使工作线程直接进入条件变量等待并由分发路径在持锁下唤醒，保留 AI 场景识别与原有 `photo9`/`photo10` 设置。实机复测待完成。

## 跨镜头预览调整（`f265bf65149a`）

- `photo10` 针对双指和轮盘变焦跨越主摄与超广角时双向卡顿数秒的问题。OS4.0.2.0 的 `com.xiaomi.node.smooth_transition.so` 和 `com.qti.feature2.mcreprocrt.so` 均包含预览融合开关的判断信息。关闭该版预览融合以减少切换时的双路处理，保留 `photo9` 的开流设置。尚无此次切换的实机耗时数据。

## 相机首次预览（`203936c4a3a2`）

- `photo9` 针对开机首次预览卡顿、延迟高且切换模式后恢复的反馈。仅 OS4.0.2.0.XNKCNXM 撤回 `e30c7d3d69c2` 增加的开流前请求等待，沿用基础覆盖层的 1 个请求。用户实机复测确认开机首次进入相机的预览卡顿消失。

## 相机适配（`1b6ab454cf4e`，photo4 至 photo8）

- `photo8` 针对 OS4.0.2.0 B 槽 `photo7` 后置 HDR 过曝。用户确认处理停滞已消失，本次核对设备 QNN 库与构建结果一致。相机错误日志两次记录 `0x8001` 模式 RAW HDR 初始化返回 44。该版插件的初始化失败分支取第 0 帧校正，跳过正常多帧合成。原厂 Sat 配置同时提供 YUV 和 RAW HDR，修改仅清除 Sat 的 RAW HDR 位。用户已完成实机测试，未提供分项结果。
- `photo7` 针对 OS4.0.2.0 B 槽 `photo6` 的两次算法超时。后置 RAW HDR 插件均在 `ARC_HDR_RAW_Uninit` 中进入 `libarcsoft_qnnhtp.so+0x557c`。该版库在持有自旋锁时发现 CDSP 句柄为 -1，又试图获取同一把锁。覆盖层仅将无效句柄分支从 `0x5568` 引向 `0x55b4` 的原解锁出口，保留有效句柄清理与 HDR 合成。实机日志没有逐张倍率，尚待复测。
- `photo6` 修复 `8205bc67ad54` 引入的源码程序创建参数错位。OS4.0.2.0 B 槽 `photo5` 相机服务的算法线程在 `cb_create_program_with_source+216` 写错误码时发生 SIGSEGV，随后相机服务报告丢帧和提供程序退出。该版原厂入口会在第五、第六个参数补零和空指针，将错误码指针传入第七个参数。适配层改用专用入口，并在源码程序复用地址时清除旧二进制程序记录。现有日志未确认变焦倍率，尚待实机复测。
- `photo5` 修复 OS4.0.2.0 的 libCB 调用约定。用户反馈 `photo4` 高倍率卡住后低倍率也受影响。只读核对 B 槽内核与适配库哈希后，确认两次相机服务退出分别由算法节点超时和关闭看门狗触发。前者的上下文创建与 Adreno 线程等待同一把锁，后者的 ChiGPUNode 销毁阻塞在释放内存对象。原厂 OpenCL 分派层包围这些调用的全局锁在 `8205bc67ad54` 直接转发时缺失。恢复 libCB 全局锁配对，保留内核参数设置的无锁路径。主机模拟后端覆盖内部释放再获取、缺失解锁符号及并发创建和释放。用户复测录像与拍照切换已流畅，部分照片仍停留在处理中。
- `photo4` 基于 `8205bc67ad54` 排查录像切拍照预览停顿和照片处理不结束。OS4.0.2.0 的 CPU 超分路径原先忽略前置事件且成功时返回空事件，句柄复用还可能命中旧的超分记录。改用 libCB 等待前置事件并按需生成原厂队列完成事件，创建上下文、二进制程序和内核时清除同地址旧记录。主机模拟覆盖事件失败和句柄复用。实机复测故障依旧。

## 双扬声器调音（`298d8b353611`）

提交对应 speaker5，speaker1 至 speaker4 为调试过程中的本地构建。

- **整体外放清晰度和鼓点调整**。用户反馈 speaker4 整体发闷。speaker5 保留两路固定增益和前瞻限幅，收窄低频提升与吉他频段衰减，新增 410 Hz 衰减和 7.8 kHz 提升。主机正弦测试相对 speaker4 两路 400 Hz 降约 1.8 dB，8 kHz 升约 1.6 dB，下路 150 Hz 升约 0.6 dB。OS4.0.2.0.XNKCNXM 的 B 槽启动计数从 1129 增至 1130，镜像回读及运行内核 Build ID 匹配，双功放、均衡器和限幅器启动成功。实际听感待确认。

- **吉他瞬态和人声调整**。用户反馈 speaker3 吉他偏锐、偶发爆音，鼓点偏浅，人声层次不足。speaker4 保持两路固定增益，低频峰值移至上路 240 Hz、下路 215 Hz，提升 1.2 kHz 并衰减 3.55 kHz。联动限幅增加 32 帧前瞻，保留约 1 dB 峰值余量。主机频响、连续峰值和跨块测试通过。OS4.0.2.0.XNKCNXM 的 B 槽启动计数从 1128 增至 1129，镜像回读和内核 Build ID 匹配，均衡器、限幅器及两颗功放启动成功。原曲爆音原因和听感仍待确认。

- **分路低频调整**。用户反馈 speaker2 仍偏单薄。speaker3 上路改为 300 Hz 提升 2.9 dB，下路改为 285 Hz 提升 4.2 dB，下路整体增益从 3.4 调到 4.2 dB。保留 130 Hz 高通和联动限幅。主机四分之一满幅 285 Hz 正弦测试相对 speaker2 上路增加约 0.6 dB、下路增加约 2.7 dB。OS4.0.2.0.XNKCNXM 的 B 槽实测启动计数从 1127 增至 1128，三份镜像回读和运行内核 Build ID 匹配，分路 EQ 和两颗功放启动成功。实际声压及听感待确认。

- **双扬声器音质调整**。speaker2 在 OS4.0.2.0.XNKCNXM 的 B 槽验证。上下路共用 130 Hz 高通、320 Hz 提升 2.4 dB 和 3.5 kHz 衰减 1.2 dB。下路改用固定 3.4 dB 增益，双路联动限幅。主机测试覆盖频响、峰值和跨块连续性。三份镜像回读及运行内核 Build ID 匹配，启动计数从 1126 增至 1127，双路均衡器生效，两颗功放启动成功。实际声学响应未测量。

- **下扬声器音量补偿**。OS4.0.2.0.XNKCNXM、photo15 播放时两颗 AW88261 均为 Music、数字衰减为零。按设备树和 ACF 的声道选择，仅在 Secondary MI2S 独占输出时对 48 kHz、S16_LE 交错双声道 PCM 写入的右路做最高约 3 dB 的补偿，满幅时回到原值。主机遍历全部 16 位采样值，左路不变，右路单调且无溢出。同版 ROM 的 B 槽刷入 speaker1，三份镜像回读与构建产物一致，运行内核 Build ID 匹配，启动计数从 1125 增至 1126。两颗功放启动成功，首次 PCM 补偿日志已出现。用户反馈上下路音量已接近合适，声音仍单薄、缺低频。

## HDR 录像兼容

- `c7301790f5bc` **前置 MFHDR 录像模式与后置停帧**。OS4.0.2.0.XNKCNXM、B 槽、`hdr1` 上，前摄 1080p/30 的 `0x8004` 会话被改为 `0xf010`，MFHDR 融合管线的 MISv2 节点有四个输入、零个输出，配置失败后应用自动退出录像。临时 HAL 在 `EnableVideoHDR` 非零时保留 `0x8004`，融合管线创建并返回首帧，用户确认前置恢复。后摄 4K/30 HDR10+ 能分配 P010，但多次出现 SOF 超时，一次退出时相机服务在 `ChiFeature2Graph::ProcessFeatureMessage` 崩溃。临时调整 EIS 和 HDR 偏好未解除停帧，另一次录制音频 144 帧、视频零帧。`hdr2` 仅纳入有效的会话参数判断，未纳入临时 P010 模式改写或防抖设置。主机测试和镜像校验通过，完整包未刷机。

- `c7301790f5bc` **HDR 录像缓冲分配**。OS4.0.2.0.XNKCNXM、B 槽、`vmbind1` 只读复现时，前置 1080p 和后置 4K 均请求 P010，后置 HDR10+ 管线已建立，录像流 362 次取缓冲采样时产出仍为零。设备分配器与 `abedd017db05` 引入的覆盖层预置文件哈希相同，分配和能力检查均拒绝该 GPU 用途组合。构建时复用受保护分配的信息日志代码空间检查相机输出及编码用途，保留受保护分配路径，省去该条请求日志。原厂 ODM 与覆盖层都声明前置 HDR10+ 显示模式，按用户反馈单独移除此项。该轮未捕获前置崩溃栈，后续实机结果见上条。

## 尚未提交

- **修复偏暗室内 `1.5×`/`1.9×`/`2×` 触发夜景时 `IdealRaw2YuvInstance0` 拒收 YUV 帧**。刷入 `bd3f0673467a`（`6.18.68-android17-6-4k-vermeer-v2`，`MIVISuperNightSupportMask=0x0`）后，偏暗室内光（`luxIndex >= 275`、`darkRatio >= 0.18`）下 `1.5×`/`1.9×` 仍卡在处理中并报 `ChiOfflinePlugin.cpp:1091 [IdealRaw2YuvInstance0] validateRequest failed!`。对比 `mialgo_dumpmeta` 与实机测试确认：① 临时设置 `persist.vendor.camera.aiasd.disableSNSC=1` 无效（`disableSNSC` 仅门控 `0x9002`，`0x8001` 下 `superNightCaptureMode` 仍为 `1`、`xiaomi.supernight.checker` 仍为 `[6 ...]`）；② `1.0×`（`76`）与 `0.6×`（`439`）虽同样 `superNightCaptureMode=1`，但 `xiaomi.supernight.enabled=0`、`mfnr.enabled=1`，故正常；③ `1.5×`（`162`）与 `1.9×`（`285`）在 `xiaomi.mivi.supernight.mode=0` 下仍携带 `xiaomi.supernight.enabled=1`、`xiaomi.supernight.mode=1`、`superResolution.enabled=1`，使 `com.xiaomi.plugin.offlinepostproc.so` 的 `ChiOfflinePlugin::isEnabled()`（`0xb98c: ldrb w21, [x8]`）误开启 `IdealRaw2YuvInstance0` 并拒收 `YUV420_NV12`。在 `camera_patch.c`、`camera_compat.py`、`extract_rom.py`、`overlay.py`、`images.mk`、`verify_boot.py` 与 `mount.c` 新增 SHA-256 校验补丁与挂载，仅将 `0xb98c` 替换为 `mov w21, wzr`（SHA-256 `337812ea... → 525d5f2d...`，保留 `mivi.supernight.mode`、RAW HDR、虚化夜景与 AIUR 检查）。实机可逆 bind-mount A/B 复测 6 张 HEIC（`1.5×`/`1.9×`/`2×` 均带 `AIScene:49`，另有 `1×`/`0.6×`/`5×`）全部 `smallPicture:false`（`1.83–4.82 MB`），`MiCam_Debug_MiviErrorInfoDump.txt` 保持 118 行无新增错误、无新 tombstone、无 SMMU/BPS 故障；临时挂载与调试属性已清理还原。专用夜景模式（`0x800A`）、HDR 触发、`10×`、前摄及整包刷入后回归待复测。

- **关闭 MIVI SuperNight 能力位以修复主摄过曝噪点与超广角卡死**。在 `newwifi1`（`a88a74ce39e5`，已包含 `0027541832cb`）实机复现显示，屏蔽 stub GPU 后 `1×` 仍过曝且噪点过量（`11.30 MB` HEIC），`0.6×` 仍因 `RAW16` `3280×2464` 真实步幅 `6592` 超过缓冲映射长度 `0xf6b000` 触发 `BPS0` SMMU 越界（`iova=0xfd5f6bcc0`、`ECDMERROR`）而卡在处理中并输出 `smallPicture:true`。临时 A/B 测试表明：① 仅将 `Sat.FeatureMask` 从 `374` 调至 `118`（清 `sn` 位）可修复 `1×`/`0.6×`，但 `1.5×` 会在 `MIAISLLInstance0` 因 `dst=RAW16`（`plane[1]=NULL`）与 `src=YUV420_NV12` 触发 `MAWBufferCopy` 空指针 `SIGSEGV`（`tombstone_15`）；② `Sat.FeatureMask=118` 叠加 `MIVISuperNightSupportMask=0x0` 消除崩溃，但 `1.5×`/`1.9×` 落盘 8 帧 `4096×3072` YUV420 并报 `IdealRaw2YuvInstance0 validateRequest failed!`；③ **保持 `Sat.FeatureMask=374`（`0x176`），仅在覆盖层 `camxoverridesettings.txt` 将 `MIVISuperNightSupportMask` 从 `0x3C1F0F1F` 置为 `0x0`**（同步挂载到 ODM 与 vendor 两处），实测 `1×`（`4.28 MB`）、`1.5×`（`2.63 MB`）、`1.9×`（`2.25 MB`）、`0.6×`（`3.70 MB`）均为 `smallPicture:false`，无新 tombstone、无 `MiCam_Debug_MiviErrorInfoDump.txt` 新增错误、无 SMMU/BPS 故障（无 RAW 多帧夜景降噪下 `0.6×` 边缘降噪一般）。所有临时挂载已卸载并核对原哈希。本次在 `camera_compat.py`、`overlay.py`、`verify_boot.py`、`test_camera_video.py` 固化该开关与校验；专用夜景模式（`0x800A`）、暗光场景、HDR 触发、`2×`/`5×`/`10×` 及前摄待整包刷入后复测。

- **相机算法屏蔽 stub GPU**。针对 `v1.2`（OS4.0.2.0.XNKCNXM、正常室内光、自动 HDR 未触发）反馈的 1×–1.9× 过量噪点与过曝、超广角卡处理中及返回后暂无法重开相机，离线排查确认 Route-B 无 `/dev/kgsl-3d0` 时原厂 `libgsl.so` 退回 stub GPU 仍报告伪造 GPU 设备并让 OpenCL kernel 静默空跑，此前 `opencl_mfsr.c` 仅拦截两份 `libarcsoft_mf_superresolution.so`。本次在缺少 `/dev/kgsl-3d0` 时，对经反汇编确认会在 `CL_DEVICE_NOT_FOUND` 上干净退出的 5 个库（`libmi_supernight_raw.so`、`libmialgo_ellc.so`、`libmialgo_aisn.so`、`libmialgo_ie_capture.so`、`libalAI_Seg_CFR.so`）在 `clGetDeviceIDs` 与 `clCreateContextFromType` 返回 `CL_DEVICE_NOT_FOUND` / `NULL`，保留 MFSR、AWB、deblur 及 `librawnrv2_shared.so` 等未确认错误处理路径的调用方；同步在 `camera_compat.py` 补充 `access` / `dladdr` 桩并在 `test_opencl_mfsr.c` 增加主机单测。主机 `check-vermeer`（204 项测试）与 `libOpenCL.so` 交叉编译通过，本环境无 ADB 与实机日志，实际成片和超广角卡顿是否消除待实机复测。

- **仅保留前置 HDR 修复**。撤销 `c7301790f5bc` 的 P010 分配器补丁，保留普通 HDR 会话模式修复和前置 HDR10+ 标识修正。此前实机验证包含分配器补丁，回退后需重新验证前置录制。

- **N11 息屏亮度与遮挡**。在 OS4.0.2.0.XNKCNXM、B 槽、6.18.68-android17-6-4k-vermeer-speaker5 上，强光进入 AOD 时普通光感约 4474 lux，Aod Wakeup 仍报 3，系统目标为 5 尼特，面板请求和应用均为低亮。遮挡测试没有得到可用于关闭显示的 NonUi 近距事件。沿用 `376513322351` 的高低亮序列，增加标准传感器客户端和按会话校验的 AOD 零亮度控制。临时订阅测试读到了光线和远距初值，未验证近距切换。测试进程超时退出后系统仍有订阅，已正常重启原内核并确认清除。正式客户端在退出会话和可处理的错误路径主动取消订阅。用户反馈两档调光、遮挡和指纹恢复均可用，待机功耗待实测。

- **N11 线性调光**。`aod2` 将 `aod1` 的 200/300 lux 双阈值切换改为按光照插值。保持原厂两端亮度码和遮挡优先级，独立记录已发送的亮度码，避免同一指纹配置内跳过中间亮度。主机模拟覆盖 341 至 4095 全部码值、传输失败重试和指纹退出恢复。

- **文件选择器等待冻结应用**。实机复现时，文件选择器在等待被冻结的 MT 管理器。板级驱动补充原厂 Millet 的 Netlink 31 注册握手和 Binder 请求、回复通知。覆盖层保留 ROM 的服务规则，并清理备用覆盖层末尾附加的停服动作。解冻仍由用户态决定。新内核的实际解冻效果、解锁卡顿是否同因均待实机验证。

## 运行时修复记录

- `376513322351` **N11 低功耗显示**。在 `895e4813cf4b` 源码中，DOZE 亮度设置直接返回，查询固定为 0。OS4.0.2.0.XNKCNXM 旧镜像的三轮熄屏采样显示 OFF 后又进入 DOZE，Composer 在面板下电和初始化中等待，不能据此认定所有跳帧同源。本次接入小米亮度、指纹临时退出和 OS4 电源通知，补齐 DTBO 53/54 低功耗命令与主机模拟测试。保留 `9141451d591f` 避免重复切换原生 120 Hz 的约束。在加入供电复用前，实机四轮测试中观察到低亮 AOD 生效，显示正常，未记录低功耗命令错误。
- `376513322351` **N11 延后下电**。上述低功耗版本的 OFF 耗时约 199–213 ms，常见的 OFF 返回到 DOZE 请求间隔约 125–180 ms。普通亮屏关屏后从 Sleep In 起保留供电 350 ms，将 100 ms 睡眠等待和约 43 ms 下电延时移出符合条件的 OFF 同步路径。快速唤醒时补足睡眠等待并完整初始化，超时则下电。新增只读计数和主机模拟测试。OS4.0.2.0.XNKCNXM 供电复用版实机四轮手动熄屏均复用成功，未见回退或低功耗命令错误。SurfaceFlinger 首次 OFF 同步耗时 49–70 ms，DOZE 仍需 279–287 ms。四轮均有指纹动画窗口获取缓冲区等待约 252–273 ms，时间重合不能证明因果。插件冷启动和长期功耗尚未验证。
- `376513322351` **N11 复位时序**。对照 [小米 5.15 显示驱动 c696b2815024](https://github.com/MiCode/vendor_opensource_display-drivers/blob/c696b28150245a9ddd1f2701f071e4b580b44ce2/msm/dsi/dsi_panel.c)，`dsi_panel_set_lp1()` 要求面板已初始化，`dsi_panel_disable()` 发送 OFF 后清除初始化状态。当前 DRM 关闭 DSI 主机后，后台工作只能操作 GPIO 和供电。将复位保持时间与关屏间隙重叠，按原厂命令等待方式减少定时器取整，保留完整初始化并新增耗时统计。OS4.0.2.0.XNKCNXM、A 槽、6.18.68-android17-6-4k-vermeer-v1 实机四轮手动熄屏均进入低亮 AOD，显示正常，复位保持均提前完成 12 ms，无回退或命令错误。首次 OFF 同步耗时 44–48 ms，DOZE 为 250–264 ms，面板准备为 223.8–234.4 ms。指纹动画窗口各轮最长的缓冲区获取等待为 229–243 ms。SystemUI 未记录 Choreographer 跳帧警告，FrameTracker 旧口径仍报告漏帧。样本不覆盖插件冷启动与长期待机功耗。

- `2444ce24e4f0` **WCN7850 待机收信与恢复**。本地原厂 vendor 配置仅请求 `magic_pkt`。原有断线和密钥事件无法覆盖普通单播，RC0 的 WAKE# 也未绑定到无线设备。增加 STA 单播匹配和受设备唤醒开关控制的 GPIO 中断。联网待机沿用空闲 M3 的每次等待 2 秒上限，避免继承固件下载的 90 秒超时。短暂忙时取消本轮休眠，MHI 状态不确定时请求恢复。实际耗电、消息延迟与偶发重启原因仍待实机核对。

## 启动与 OTA 修复记录

- `cd82c916e00a` **Skyward 安装 ZIP 时 system_dlkm 忙**。A 槽 Recovery 在执行安装脚本前移除 `system_dlkm_a` 失败。主挂载空间已卸载该分区，Boot HAL 仍保留私有挂载。启动脚本增加对其余系统逻辑分区的释放和复查。实机临时更新脚本并重启该服务后，残留挂载消失，Boot Control 重新注册，PID 1 的挂载表未变。
- `850945b14ca7` **原厂镜像目录缺少 system-init.rc 时的启动布局**。OS4.0.2.0.XNKCNXM 的 A 槽调试镜像使用了旧版首阶段 fstab。启动日志显示找不到 `vbmeta_system_a`，`mi_product` 挂载失败后 init 继续执行，未记录最终重启原因。配套镜像现在从原厂 vendor_boot 生成挂载表，移除会覆盖它的 DT fstab 和固定后缀，并在校验时与源挂载策略比对。故障镜像回读样本未通过 AVB 检查。

- `3f3163faf7ec` **Skyward 重新挂载 metadata 报忙**。OS4.0.2.0.XNKCNXM 的 B 槽 Recovery 中，metadata 块设备可写，只有 Boot HAL 保留了只读 F2FS 挂载。重启该服务后旧挂载释放，Boot Control 重新注册。启动脚本现主动释放独立挂载空间内的 `/metadata` 并复查。
- `3f3163faf7ec` **Skyward OTA 后恢复目标分区读写**。OS4.0.2.0.XNKCNXM 从 B 更新到 A 成功后，目标槽四个启动分区仍只读，Skyward 回刷 recovery_a 返回 EPERM。实机已确认可单独恢复这四个分区的读写，设置只读标志的进程尚未追踪。为已核对哈希的更新引擎加入同步收尾脚本，保留引擎退出码，避免旧日志触发操作。
- `33c101b54e1b` **Recovery 安装 OTA**。Skyward 切换到内存 VNDK 后，Boot HAL 独立挂载空间仍持有旧 APEX，导致 `unmount /mnt/system_ext: Device or resource busy`。在 [启动脚本](vendor/xiaomi/vermeer/recovery/vermeer-skyward.sh) 内先释放该空间的 VNDK v33，再释放 `/mnt/system_ext`。在 OS4.0.2.0.XNKCNXM 的 B 槽 Recovery 临时重启 Boot HAL 后，旧 loop 已释放，服务重新注册，重试通过 DownloadAction 和 FilesystemVerifierAction。重启进入新版调试内核的 Recovery 后，Boot HAL 正常注册，独立挂载空间已释放旧 APEX 和厂商挂载。
- **OTA 完成写入后出现 `Engine(5)`**。同次重试中，Boot Control 尝试选择 A 槽 XBL 时找不到 `/sys/block/sdb/device/scsi_generic`，`PostinstallRunnerAction` 随后失败。调试版和发布版均缺少 SCSI 通用字符设备驱动。[存储配置](arch/arm64/configs/vermeer/storage.config) 增加 `CONFIG_CHR_DEV_SG=y`。两版构建和镜像检查通过。B 槽新版调试内核在 Recovery 和 Android 均出现 sg4 和 sg5。Android 启动后，旧快照记录从 9 条降到 0，合并状态为 none。完整 OTA 选槽和合并仍待复测。
- `848d66a13d09` **正常启动**。保留日志显示 `/odm` 下 CIT 服务配置已绑定成功，重复探测 `/system/odm` 返回 `-ENOENT`，触发 `VERMEER FSTAB: label verification failed`。[挂载逻辑](drivers/platform/xiaomi/vermeer/mount.c) 改为只校验实际挂载路径。两种路径和两种挂载顺序已做主机模拟。B 槽 Android 已完成启动，首屏提示仍待复核。

## 主机检查记录

- **主机检查**。GitHub Actions 第 18 次运行在 `76a84d001e2a` 上报 `Not a valid commit name`。完整克隆发布分支可复现。仓库根提交 `89a55ea12973` 压缩了 ACK 的提交历史，源码树与上游 `32ad3c73f569` 一致。基线检查按固定提交和树哈希验证祖先，再逐项比较受保护路径。

## 中文指南提交索引

| 日期 | 提交 | 主要变更 |
| --- | --- | --- |
| 2026-12-20 | `376513322351` | N11 低功耗显示、短时供电复用及复位时序优化。 |
| 2026-12-19 | `ed98878ccb83` | 分离中文指南与历史记录，增加 AI 查阅和维护规则。 |
| 2026-12-19 | `76a84d001e2a` | Skyward OTA 等待 COW 块设备节点，修复 Boot HAL 启动时的工具依赖。 |
| 2026-12-19 | `f921e3fee438` | 隔离 Boot HAL 的厂商挂载，允许 Android 写入符合约束的 OTA 合并状态。 |
| 2026-12-19 | `67a3eddf86fe` | N11 探测阶段保持复位，修复 Skyward 解密前的 KeyMint 清单发布。 |
| 2026-12-19 | `fae02e707a06` | 调整首屏和关机日志绘制、刷新和显示交接。 |
| 2026-12-19 | `69ce827ebc4b` | 从 ELF 识别已安装的 KernelSU KMI。 |
| 2026-12-19 | `abd8a181ba23` | 在 CPU 容量归一化后计算 WALT 阈值。 |
| 2026-12-19 | `fe624ce4c27b` | 默认同时打包普通版和 SukiSU 版 AnyKernel3。 |
| 2026-12-19 | `ebd88cc67224` | 恢复 Skyward Boot Control，释放安装 OTA 时需要卸载的分区。 |
| 2026-12-19 | `f337f4dc8c81` | 修复 Skyward 启动、数据访问和 RTC 时钟支持。 |
| 2026-12-18 | `1dfa0fd2c495` | 压缩 AK3 内核载荷，保留兼容的 KernelSU 安装。 |
| 2026-12-18 | `15fc3ac9f409` | 加入 AnyKernel3 打包和 Recovery 当前槽启动镜像修补。 |
| 2026-12-18 | `af298fa02ed6` | 在 `build.sh` 提供发布版和调试版入口。 |
| 2026-12-18 | `a756401bcdfa` | 重写板级指南，统一 AI 与贡献者的维护检查。 |
| 2026-12-18 | `76cc50ae0111` | 添加可选的 sysfs 启动诊断和只读 ADB 报告。 |
| 2026-12-18 | `f39c70397dec` | 将 KernelSU 调试打包设为可选，检查模块导入和 OTA 布局。 |
| 2026-12-18 | `34682746da96` | 按原厂 A/B 挂载顺序启动 OS4 全量 OTA。 |
| 2026-12-18 | `467b52a2bce6` | Wi-Fi HAL 报告 Kbuild 版本，记录 ACK 6.18.68 基线。 |
| 2026-12-16 | `2abf5910f3ca` | 保持 USB 空闲期间的 ADB 命令运行，释放残留触点。 |
| 2026-12-16 | `a075cee400b6` | 限制 WALT 降簇能耗预算并按负载调整。 |
| 2026-12-16 | `c3285778e392` | 统计 WALT 任务窗口，跟踪可选的 EAS 降簇迟滞。 |
| 2026-12-16 | `7b2376286854` | 从 ROM ZIP 提取并校验构建输入。 |
| 2026-12-16 | `a7dd2ba71b6d` | 构建支持 DBS/HBS 双 STA 射频组合的 nl80211 Wi-Fi HAL。 |
| 2026-12-16 | `aeeab8dc6dfe` | 将双 STA 和 WoWLAN 策略集中到平台 Wi-Fi 代码。 |
| 2026-12-16 | `9cdb190f0a44` | 默认按 ROM 构建 `vendor_boot`。 |
| 2026-12-16 | `fdfc98b13ff5` | 匹配 ROM 的 96 MiB 启动镜像大小。 |
| 2026-12-16 | `6e26bbbc6938` | 将 `boot` 和 `vendor_boot` 填充至实际分区大小。 |
| 2026-12-16 | `814c77d85f74` | 将板级资源拆入 ROM 专用的 `vendor_boot`，停止修补 Composer ELF。 |
| 2026-12-16 | `e30c7d3d69c2` | 内建 zram，支持 USB-C 主机切换和主摄预览。 |
| 2026-12-16 | `61961955556a` | WQHD+ 启动时清理 WindowManager 残留的 FHD+ 尺寸。 |
| 2026-12-16 | `01bf8eb665ac` | 为 WQHD+ 启动增加带条件检查的强制尺寸修复。 |
| 2026-12-16 | `b1b43c1fda71` | 隔离 N11 tearcheck 协调逻辑，集中管理 Composer3 补丁。 |
| 2026-12-16 | `d8550ba42302` | 隔离启动、挂载、PCIe 与 XO 板级策略。 |
| 2026-12-16 | `45f555a87434` | 拆分板级支持，将构建迁移到 Make。 |
| 2026-12-13 | `a19033712fbb` | 默认使用 s2idle，GENI 串口在 panic 前保持静默。 |
| 2026-12-12 | `42048a8f5b8a` | 移植 SM8550 WALT CPUFreq 调频器。 |
| 2026-12-12 | `19b13974b12e` | 缩小内核并将 `boot.img` 恢复至 96 MiB。 |
| 2026-12-12 | `c00388b823e1` | 消除默认 DDK 兼容构建告警。 |
| 2026-12-18 | `abedd017db05` | 将 Redmi K70 初始设备支持移植到 ACK 6.18.68。 |

## 历史验证与实现细节

### 启动、显示与休眠

- [早期启动记录](reference/boot-proof.txt) 属于 6.18.32。`a756401bcdfa` 记录过 6.18.68 在 OS4.0.2.0.XNKCNXM 的 B 槽启动，不能据此推断其他槽、其他镜像或 OTA 合并结果。
- `f337f4dc8c81` 记录了 60 Hz 未解决局部闪线。`fae02e707a06` 的首屏用 1440×3200 双缓冲，从最近 4096 条记录提取摘要，之后每 40 ms 检查更新。N11 首次点亮最多等首帧 80 ms。`67a3eddf86fe` 在探测时拉低 GPIO 133，供电和 DSI 就绪后按高、低、高执行 11、1、11 ms 复位。
- `a19033712fbb` 将默认休眠模式改为 s2idle。此前 PSCI `deep` 曾出现卡死重启，长时间待机功耗需按构建单独测量。

### Skyward 与 Virtual A/B

- `ebd88cc67224` 将服务和依赖复制到内存，避免长期映射厂商库。VNDK 迁移按原始偏移和长度创建只读副本，对比文件及 `libbase.so` 后更换挂载。`67a3eddf86fe` 在同一内存文件系统写完 XML 再原子替换空清单，保留已有非空清单。
- `f921e3fee438` 让 Boot HAL 在独立挂载空间释放固件子挂载和 `/vendor`。Android 在 vendor fstab 验证后保存 `misc` 偏移 32 KiB 的原块，校验消息版本 2、魔数 `0x56740ab0`、状态 0–4、来源槽 0 或 1 以及第 8 字节起的保留内容。读取失败时继续保护。整盘写、跨块写和丢弃仍被拒绝。
- `76a84d001e2a` 改用随包 BusyBox 的 `awk` 检查挂载传播。针对 `Engine(7)` 前的 `Can't open COW device`，仅在 Skyward 配置与 fstab 校验通过后，对 `-cow-img` 和 `-cow` 映射等待匹配的主次设备号，最多 1 秒。普通 Android 不等待。
