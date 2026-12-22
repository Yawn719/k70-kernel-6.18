# Vermeer 内核变更历史

[当前构建与安装指南](README.zh-CN.md) · [AI 查阅与维护规则](AGENTS.md) · [板级说明](vendor/xiaomi/vermeer/README.zh-CN.md)

这里按 Git 历史从新到旧索引修改过根目录中文指南的提交。日期取自提交作者。排查时先搜索错误原文或组件名，再用提交号查看当时的文档和实现。旧命令、默认值和实机结果只适用于相应版本。

## GPU VM_BIND 映射生命周期

### UNMAP 对象保活与 VM 关闭等待（`21fc30bb9a94`）

- 国行 OS4.0.2.0.XNKCNXM、A 槽、启动计数 245、内核 `6.18.68-android17-6-4k-vermeer-kiwiref`。用户报告刷入 `20acfee7ef1a` 对应镜像后仍会卡死重启。复位后的启动原因为 `reboot`，`vendor.minidump.crash_reason=Normal`，pstore 仍没有可校验的阶段记录，无法确定上一轮复位发生在内核、用户空间还是待机阶段。
- 同次启动在 26.666 秒接受 `com.miui.home` 的 Flutter 渲染线程第 100 次提交后，27.153 秒出现 `gpu fault: ttbr0=000000091089b000 iova=0000000104cac000 dir=READ type=TRANSLATION source=CP`。`a6xx_irq` 记录 ring 2、`fence ffffffb9`、`ib1=0000000104CAC000`、`ib2=0000000104CAA000`，随后 `a6xx_recover` 完成并恢复 GPU 提交。用户空间的 `1.raster` 线程在该故障后因 Impeller `HostBuffer::Create` 分配失败而收到 SIGABRT；本轮没有 Kiwi 固件断言或 `wiphy_suspend/resume` 返回 `-11`。
- 对照小米 13 参考提交 `53ef33eacdc4f7ac737451e4cfc91963d59e3956` 的 [msm_gem.c](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/53ef33eacdc4f7ac737451e4cfc91963d59e3956/drivers/gpu/drm/msm/msm_gem.c) 和 [msm_gem_submit.c](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/53ef33eacdc4f7ac737451e4cfc91963d59e3956/drivers/gpu/drm/msm/msm_gem_submit.c)，旧提交路径会在每次 GPU 提交时 pin BO 并增加 active 计数，直到提交退休才撤销。当前 ACK 的异步 VM_BIND 会在 ioctl 返回时关闭 VMA，但页表删除要等串行任务真正运行；6.18.68 在该窗口没有为 UNMAP、重映射的删除半段或替换旧映射保留 fence，也没有预留 fence 槽，内存回收器会把这些对象当成空闲。`msm_gem_vm_close()` 还只等待 GPU submit 的 fence，未覆盖仍有依赖等待的 VM_BIND 任务，任务释放队列引用也早于最后一次使用 VM。
- `21fc30bb9a94` 移植后续上游修复。UNMAP 入队时为对象预留 fence 槽，任务 fence 同时附加到被删除映射的对象；VM 的 `last_fence` 合并 VM_BIND 任务，关闭 VM 前等待全部提交和绑定任务；释放任务时最后才放下可能持有 context 和 VM 引用的 submitqueue。Vermeer 的 PRIME 导入对象继续使用 BOOKKEEP，保持原有防等待死锁策略，同时让 MSM 回收器查询 BOOKKEEP 时仍能看见任务尚未完成。
- 该提交通过 203 项主机测试，新增检查覆盖 UNMAP fence 槽预留、失败传播以及映射和未映射对象的 BOOKKEEP/KERNEL 分类；关闭 `CONFIG_XIAOMI_VERMEER` 后编译 64 个公共对象通过。SukiSU 发布构建生成 Build ID `f17e80761f772bbbfc81e0a4c7cb1608385475e4`，包 SHA-256 为 `d80728ae939490e3516ce73a8e4019c32d141bd3f53f35328d020c26876de0bc`；`verify-boot` 和 `verify-modules` 校验 22 个 EROFS 模块、2921 项符号 CRC 和 168 个 SELinux 标签全部通过。新镜像尚未刷入，需要实机确认 launcher 启动时不再出现 GPU 地址转换故障，并继续观察长时间运行和待机复位。
- 同次实机启动后续运行超过 1700 秒，`wlan0` 保持 up，系统累计 s2idle 成功 39 次、失败 66 次；其中一次 `wiphy_suspend returns -22` 对应 QCACLD 的 `Connection is in progress, rejecting suspend`，随后恢复界面并重新发起休眠。接电状态下 AOSD、CXSD 和 DDR 低功耗计数仍为零，本提交未改变该功耗限制。

## 待机重启与时钟启动票

### 互联启动票过滤与时钟同步（`20acfee7ef1a`）

- 国行 OS4.0.2.0.XNKCNXM、A 槽、启动计数 243、内核 `6.18.68-android17-6-4k-vermeer-kiwiref`。用户报告刷入 `519a37f9a6f0` 对应镜像后自动重启。重启后的启动原因为 `reboot`，`bootinfo.pureason=0x80001`、`bootinfo.pdreason=0x2`，未保存到内核 panic 或崩溃转储。pstore 只剩 431717 字节的 pmsg 区域，PM 页签名不匹配，三个阶段槽和镜像均无可校验记录，无法确定复位发生在哪个休眠阶段。该启动随后运行超过 2000 秒，`wlan0` 保持 up，CNSS2 显示 `boot_skip=1 keep_fw=1` 和已接受开启请求。
- 同次启动确认 GCC 和 GPUCC 的 `state_synced` 都为 0，内核报告 `sync_state() pending due to 3d6a000.gmu`。该 GMU 设备树节点包含时钟和电源域，但由 Adreno 通过 phandle 直接控制，不绑定平台驱动。严格 `fw_devlink` 因此一直等待该消费者，GCC、GPUCC 的启动时钟和 `K70XO` 中四路 USB 时钟均保留 `boot_hold=1`。
- 对照小米 13 参考提交 `53ef33eacdc4f7ac737451e4cfc91963d59e3956` 的 [互联初始化](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/53ef33eacdc4f7ac737451e4cfc91963d59e3956/drivers/interconnect/qcom/icc-rpmh.c)、[GCC](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/53ef33eacdc4f7ac737451e4cfc91963d59e3956/drivers/clk/qcom/gcc-kalama.c) 和 [GPUCC](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/53ef33eacdc4f7ac737451e4cfc91963d59e3956/drivers/clk/qcom/gpucc-kalama.c)，确认两处缺失。`519a37f9a6f0` 在探测期提交了全部 BCM，并把未获客户端请求的非 keepalive BCM 写成零票；交接时又重提全部 BCM。参考实现只处理 `keepalive` 和 `MM0 early keepalive`，其他 BCM 继续保留固件启动配置，直到真实客户端接管。
- `20acfee7ef1a` 将互联探测期和最终交接都限制为只提交 `keepalive` 与 `keepalive_early`，并在初始化 BCM 时检查错误、跳过共享 BCM 的第二次启动票提交。Vermeer 的 GCC、GPUCC、CAMCC、DISPCC 和 VIDEOCC 现在安装同时调用 `clk_sync_state()` 与 `of_genpd_sync_state()` 的回调，顺序与显示时钟驱动一致。GCC 在匹配 `xiaomi,vermeer` 时为本轮启动请求 `fw_devlink` 延迟同步超时，显式命令行 `fw_devlink.sync_state=` 仍优先；关闭 `CONFIG_XIAOMI_VERMEER` 时不编译该接口，ACK 默认行为不变。
- 该提交通过 202 项主机测试，新增检查覆盖 BCM 过滤、五个时钟驱动的同步回调及 Vermeer 专属超时入口。关闭 `CONFIG_XIAOMI_VERMEER` 后编译 64 个公共对象通过，并确认 `CONFIG_FW_DEVLINK_SYNC_STATE_TIMEOUT` 未启用。SukiSU 完整构建生成 Build ID `86977dd0b6326ace6f9c0c4a5bbaec987aa4c367`，包 SHA-256 为 `bebd58dfbcc01a296fa6cecd435aed4c85ee92ad00be8141ecfa2801408c116e`；`verify-boot`、`verify-modules` 校验 22 个 EROFS 模块、2921 项符号 CRC 和 170 个 SELinux 标签全部通过。新镜像尚未刷入，仍需实机确认 GCC 和 GPUCC 的 `state_synced` 变为 1、`3d6a000.gmu` 的等待告警消失、USB 四路时钟的 `boot_hold` 归零，以及拔线息屏后不再自动重启并开始累计 AOSD、CXSD 和 DDR 低功耗计数。

## Vermeer WLAN 切换到 Kiwi v2

- `d971b8cae8c0` 将 `drivers/net/wireless`、`net/mac80211` 和 `net/wireless` 恢复到 ACK 6.18.68。此前 ath12k 的待机策略、日志和实机结论仅适用于对应旧版本。

### Kiwi 真实固件恢复与 SH0 单变量实验（`450d2d37383f`）

- OS4.0.2.0.XNKCNXM、A 槽、启动计数 245、内核 `6.18.68-android17-6-4k-vermeer-kiwiref`。本次临时加入 `icc_bcm_voter.vermeer_allow_sh0_idle=1`，保留 MC0、SN0 和 CN0 的最低票。实际挂起快照中 `K70RPMH(in_susp#1)` 只剩 MC0、SN0 和 CN0 为非零，`suspend_residency.py` 统计 `MC0_nonzero=1`、`SH0_nonzero=0`，说明 SH0 单变量放宽生效。即使如此，AOSD、CXSD、DDR 以及 DDR LPM 0/3/4/11 仍全部为零，其他最低票同样阻止低功耗计数增长。实验配置已恢复，未提交。
- 同次启动约 133.392 秒时，Kiwi 的 MHI 进入 RDDM，内核记录 `Firmware crash reason: cmnos_thread_patch.c:1170` 和 `Asserted in:0x1c8fc98:0x1c99f08, line#2370`，随后开始固件恢复、停止 WMI 并重置 HDD 适配器。约 30 秒后转储保存超时，关闭 MHI 时端点仍停在 `RAMDUMP DOWNLOAD MODE`，再次上电返回 `RAMDUMP DOWNLOAD MODE is not a valid EE for power on` 和 `-EIO`，最终记录 `Kiwi recovery stopped, error -5`。此后已关闭的 WLAN 仍让 `wiphy_suspend` 连续返回 `-11`，共有 13 次系统休眠被中止。
- `450d2d37383f` 在 Vermeer 的 Kiwi 恢复流程关闭链路前，调用 RC0 的 `vermeer_pcie_reset_endpoint()` 拉低 PERST 100 毫秒并等待链路恢复，最多轮询 200 毫秒，让端点从 RDDM 回到 PBL 后重新执行 MHI 上电。该路径仅匹配 domain 0 的 `17cb:1107`、`xiaomi,vermeer` 和 `qcom,pcie-sm8550`，不影响正常关机或普通挂起。`cnss_pci_suspend()` 在恢复状态未结束时返回 `-EAGAIN`，`cnss_pci_resume()` 跳过总线操作。驱动模块未启用时，`wlan_hdd_cfg80211_suspend_wlan()` 直接返回成功，避免 Wi-Fi 已关闭后继续阻断系统休眠。
- 该提交通过 196 项主机检查、完整启动镜像校验、22 个 EROFS 模块与 2921 项符号 CRC 校验，以及 64 个关闭板级配置的公共对象编译。真实断言后的恢复仍需实机核对 `K70PCIE: Kiwi endpoint reset over PERST`、`Kiwi recovery completed after host reinit` 和后续联网状态，尚未主动触发固件断言验证。
- OS4.0.2.0.XNKCNXM、A 槽，启动计数未取得，内核 `6.18.68-android17-6-4k-vermeer-kiwiref`。内核、`cnss2` 和 `kiwi_v2` 的 Build ID 均与本轮 `450d2d37383f` 构建产物一致，命令行不再包含 SH0 实验参数。冷启动后 `boot_skip=1`、`keep_fw=1`、`boot_status` 各项为零，原厂 `libwifi-kiwi.so` 已被 Wi-Fi 服务映射，`wlan0` 完成关联和 Android 网络验证，链路层统计持续递增，APF v4 能力可用。运行超过 160 秒未复现上一轮的固件断言。
- 同次启动在约 296 秒自然息屏后进入 s2idle。读取时系统累计休眠成功 5 次、失败 8 次，`DRV RC0 handed to LPASS` 与 `DRV RC0 reclaim: 0` 各出现 4 次，交接后 `K70XO` 中 PCIe 0 的 AUX 和 PHY RCHNG 引用消失。期间没有 `wiphy_suspend returns -11`、`Kiwi recovery starting` 或固件断言。采样时仍连接 USB，MC0 和 SH0 保持非零活动票，`K70XO` 保留 USB 时钟，AOSD、CXSD、DDR 及 DDR LPM 仍为零。真实 RDDM 后的 PERST 恢复分支本次没有触发，仍待自然断言或独立受控测试核对。
- 该启动延长到约 340 秒时，RTC 唤醒后的 PMO 恢复等待固件失败，Kiwi 随后进入 RDDM、固件在 `cmnos_thread_patch.c:1170` 断言并开始恢复。约 30 秒转储保存超时后，`450d2d37383f` 的端点 PERST 路径在 372.025 秒返回 `K70PCIE: Kiwi PERST recovery failed: -110`，随后读取设备 ID 为 `0xffff`，第二次 PERST 仍超时，最终记录 `Kiwi recovery stopped, error -5`。已恢复的关闭态挂起逻辑不再让 `wiphy_suspend` 连续返回 `-11`，但恢复失败后的系统恢复仍在 378.350 秒报 `wiphy_resume returns -11`。实机证明只翻转端点 PERST 不足以在 RDDM 后重建链路。
- `50ce7b108e38` 将恢复路径改为完整重建 Vermeer RC0。`vermeer_pcie_reset_endpoint()` 先回收可能交给 LPASS 的时钟，再关闭主机控制器和 PHY，保持 PERST 后执行 `qcom_pcie_host_init()`，随后通过 `dw_pcie_setup_rc()`、`dw_pcie_start_link()` 和 `dw_pcie_wait_for_link()` 重新配置根端口、启动并等待 LTSSM。失败日志增加 LTSSM 与链路状态。CNSS2 在禁用设备前检查 `pci_is_enabled()`，恢复失败时将链路标为 DOWN，并在 ramdump 清理阶段保留链路错误；WLAN 主机未启用时，cfg80211 外层恢复回调也直接成功。该提交通过 197 项主机检查、完整启动镜像、22 个 EROFS 模块与 2921 项符号 CRC，以及 64 个关闭板级配置的公共对象编译，仍待刷入实机验证。
- OS4.0.2.0.XNKCNXM、A 槽、启动计数未取得。刷入 `50ce7b108e38` 后，内核、`cnss2` 和 `kiwi_v2` Build ID 与本地镜像一致。约 191 秒时 RTC 唤醒后的 PMO 恢复再次触发 Kiwi 固件断言；30 秒转储超时后，新 RC0 重建在 222.536 秒成功拉起 `PCIe Gen.2 x2` 并记录 `K70PCIE: Kiwi endpoint reset over PERST`。MHI 随后读到正确的 `0x1107` 设备、加载 `amss20.bin` 并进入 READY，但停在 `Wait for device to enter SBL or Mission mode`，60 秒后 `Power_ON` 返回 `-110`，清理阶段第二次 RC0 重建成功后恢复以 `-110` 停止。本次 `wiphy_suspend` 和 `wiphy_resume` 均未再返回 `-11`。结果说明控制器的 PERST 与 LTSSM 重建已经恢复 PCIe 链路，但芯片内部状态没有完成重启。
- `e610370d756e` 对照小米 13 的 CNSS2 断电上电流程，增加来自现有 PCI pwrseq 消费者的 `pci_pwrctrl_pwrseq_power_cycle()`。Kiwi 恢复时在 RC0 主机控制器和 PHY 保持关闭、PERST 保持有效期间，通过 WLAN 目标将使能拉低并保持 100 毫秒，再重新上电并等待 pwrseq 的 100 毫秒上电延时，之后才初始化 RC0 和 MHI。共享供电继续由 pwrseq 的单元引用计数管理，蓝牙在线时不会关闭共享电源。该提交通过 199 项主机检查、完整启动镜像、22 个 EROFS 模块与 2921 项符号 CRC，以及 64 个关闭板级配置的公共对象编译，仍待刷入实机验证。
- OS4.0.2.0.XNKCNXM、A 槽、启动计数未取得。刷入 `e610370d756e` 后，内核、`cnss2` 和 `kiwi_v2` Build ID 均与本地镜像一致。约 259 秒时 RTC 唤醒触发固件断言，恢复在 290.001 秒记录 `K70PCIE: Kiwi WLAN power cycled`，随后在 290.326 秒拉起 `PCIe Gen.2 x2` 并记录 `K70PCIE: Kiwi endpoint reset over PERST`。MHI 读取 `0x1107`、加载 `amss20.bin` 后进入 READY，并在约 291 秒前完成重启，没有等到 60 秒超时。随后另一个此前排队的 RDDM 恢复事件在第一轮仍等待 `FW_READY` 时进入处理，以 `-EIO` 调用中止流程，触发第二次 WLAN 重上电和 RC0 重建，并在 291.536 秒记录 `Kiwi recovery stopped, error -5`。`boot_status` 的 `hdd` 仍为零，说明恢复不是主机驱动探测失败。
- `074cc311625f` 在 `cnss_plat_data` 增加原子 `kiwi_recovery_pending`，`cnss_schedule_recovery()` 为 Kiwi 占用该状态后才排队事件，已有恢复事件等待或处理中时直接丢弃重复原因，`cnss_driver_recovery_hdlr()` 在所有退出路径释放。恢复处理器在 `cnss_bus_dev_powerup()` 成功后记录 `Kiwi MHI restarted, waiting for firmware ready`，便于区分 MHI 重启成功和后续固件就绪。该提交通过 200 项主机检查、完整启动镜像、22 个 EROFS 模块与 2921 项符号 CRC，以及 64 个关闭板级配置的公共对象编译，仍待刷入实机验证。
- OS4.0.2.0.XNKCNXM、A 槽、启动计数 241，运行 `074cc311625f` 对应镜像。内核、`cnss2` 和 `kiwi_v2` Build ID 均与本地构建产物一致。约 274.65 秒时 Kiwi 再次由 PMO 唤醒触发固件断言，后到的重复 RDDM 原因 2 被合并一次。恢复依次完成 WLAN 断电重上电、RC0 重建、PERST 复位和 MHI 重启，并在 307.74 秒记录 `Kiwi recovery completed after host reinit`。本次只有一次恢复启动、一次完成，没有恢复中止、PERST 失败、`wiphy_suspend/resume` 返回 `-11` 或 `RAMDUMP DOWNLOAD MODE` 错误。恢复后 `boot_status` 全零，原厂 HAL 保持接管，`wlan0` 自动重连并通过 `VALIDATED`。采样时内核已运行约 693 秒，恢复后继续运行约 386 秒，未再次触发固件断言；期间继续存在 s2idle 成功样本，但四项互连最低保护下 AOSD、CXSD、DDR 计数仍为零。

### 互联启动票交接与低功耗排查（`519a37f9a6f0`）

- 对照小米 13 的 [BCM voter](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/interconnect/qcom/bcm-voter.c)、[接口初始化](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/interconnect/qcom/icc-rpmh.c) 与 [内核同步流程](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/interconnect/core.c)，并核对设备实际 FDT。运行设备树中的 14 个 qnoc 提供者都指向同一个 `qcom,bcm-voter`，不包含参考源码用于显示和相机的另外四个 RSC voter。此前移植保留了 `MC0`、`SH0`、`SN0`、`CN0` 的永久最低票，s2idle 中四项睡眠票始终非零，AOSD、CXSD、DDR 和 DDR LPM 计数因此无法用于确认低功耗状态。
- `519a37f9a6f0` 限定 Vermeer 的 QNOC 使用返回零的 `get_bw` 桩，避免 ACK 核心把探测期带宽提升为 `INT_MAX`。探测阶段按 Kalama 的 `init` 规则提交全部 BCM，其中 `QUP0`、`QUP1`、`QUP2`、`MC0`、`SH0`、`SN0`、`CN0` 和 `MM0` early keepalive 在 AMC、WAKE、SLEEP 三桶保留 16000。14 个 qnoc 提供者全部同步后，驱动先完成 ACK 的通用 `icc_sync_state()` 记账，再清除 BCM voter 的 `init` 和 MM0 的 early keepalive，并重提全部 BCM。正常阶段按参考实现处理 `enable_mask`，活动时发送 `X=0`、`Y=mask`，空闲 keepalive 仅在 AMC 与 WAKE 保留 1，SLEEP 交给真实请求决定。Vermeer 的 AMC `-EBUSY` 按参考实现忽略，关闭板级配置时仍保留 ACK 的原行为和 `icc_sync_state()` 路径。
- 此前启动 230 已出现一次拔线待机复位，但没有保留可定位阶段的 pstore 内容，无法据此确认完整释放启动票是否为唯一根因。本次修正了该实验相对参考实现仍存在的初始带宽、MM0 early keepalive、BCM 掩码和同步顺序差异，仍需实机核对低功耗计数与拔线待机稳定性。
- 该提交通过 201 项主机测试，新增测试覆盖启动票、交接后归零、MM0 early keepalive、CN0 掩码以及非 Vermeer 的 ACK 分支。SukiSU 调试构建完成，`verify-boot` 和 `verify-modules` 校验 22 个 EROFS 模块及 2921 项符号 CRC，关闭 `CONFIG_XIAOMI_VERMEER` 后编译 64 个公共对象通过。尚未刷入本版。

### LPASS RC0 交接与 L1SS 超时（`9a9122f85088`）

- OS4.0.2.0.XNKCNXM、A 槽、启动计数 236、内核 `6.18.68-android17-6-4k-vermeer-kiwiref`。本次采样累计出现 5 次 `DRV RC0 handed to LPASS` 和 5 次 `DRV RC0 reclaim: 0`，每次唤醒都取回 AP 时钟。`K70XO` 中 PCIe 0 的 AUX、PHY RCHNG 和 CLKREF 引用已消失，接电时剩下 USB 的 4 路时钟。Wi-Fi 保持连接并通过网络验证，读取时内核已运行约 536 秒，系统休眠成功 6 次、失败 13 次，没有复位，也未再出现此前的 WLAN 固件断言。
- 实际进入挂起的 `K70RPMH` 快照不含 CX、MMCX 和 MXC 睡眠票，说明这些电源域在休眠阶段可降到零。保留下来的非零项是 XO 与 MC0、SH0、SN0、CN0 四个互连最低票。AOSD、CXSD、DDR 及 DDR LPM 0/3/4/11 仍为零，因此本次接电采样不能证明拔线深待机。下一次需要在携带 LPASS 交接的版本上拔线并保持息屏，区分 USB XO 票和四个互连最低票的实际影响。
- 休眠中止日志仍有一次 `FW not ready to WOW reason code: 0`，该编号对应固件 `WOW_REASON_NLOD`。QCACLD 返回 `QDF_STATUS_E_AGAIN`，CNSS2 转成 `-EAGAIN`，后续系统重新发起休眠并成功。它属于固件暂时拒绝，不是此前的 WoW 等待超时。
- `9a9122f85088` 对照小米 13 `msm_pcie_drv_suspend`，将 DRV L1SS 超时从固定 5 毫秒改为默认 100000 微秒，并允许设备树通过 `qcom,drv-l1ss-timeout-us` 按微秒覆盖，发送协议时换算为毫秒。动态 TSF 同步未启用时，WLAN 恢复路径也不再报告 `Host TSF sync is not initialized` 错误。193 项主机检查、完整启动镜像、22 个 EROFS 模块及 2920 项符号 CRC、64 个关闭板级配置公共对象通过，改动本身仍待实机验证。

### RC0 交接、互连释放与复位记录（`409989efd8da`、`172595fe35ff`、`cedffa33e528`、`85b58e4b8a1d`）

- 启动 235 的条件诊断显示所有 LPASS 门槛均满足：`opp=1`、`suspended=0`、M3=1、channel=1、aux=1、wake=0、clkreq=0、IRQ 未禁用；唯一阻挡为 `l1ss=0`，因此没有 `DRV handshake`。对照小米 13 `msm_pcie_drv_suspend`，先发送 DRV_ENABLE，再释放时钟，最后发送 ENABLE_L1SS_SLEEP，并未要求交接前已处于 L1SS。现移除该前置条件并保留 CLKREQ、wakeup 和协议错误保护。尚未实机验证。

- 启动 234 刷入 RC0 LPASS 交接版，`Vermeer RC0 DRV channel ready` 正常出现，WLAN 也多次报告 WoW Entry，但没有任何 `DRV handshake`；`K70XO` 仍保留 PCIe 0 的 AUX、PHY RCHNG 和 CLKREF 引用。约 227 秒后再次出现同一 WLAN 固件断言和 `Kiwi recovery stopped, error -5`。当前正为 PCIe 侧和交接函数增加限频条件日志，以确定是 `use_pm_opp`、`irqs_disabled`、M3、L1SS 或 CLKREQ 中的哪一项阻止交接。

- 启动 233 的 MC0 单变量实验仅加入 `icc_bcm_voter.vermeer_allow_mc0_idle=1`，保留 SH0、SN0、CN0 最低票。约 54.229 秒实际休眠中未复位，`K70RPMH` 确认 MC0 消失而另外三项保留；AOSD/CXSD/DDR 及四个 DDR LPM 仍为零，说明 MC0 不是唯一阻塞项。实验配置已恢复，未提交。
- 启动 232 保留四项最低票时得到 6 次成功 DWC3 离线回调和 261.295 秒实际休眠，未复位；约 166 秒后 WLAN 固件在 PMO resume 中断言，30 秒转储后 MHI POWER_ON 返回 -EIO，`Kiwi recovery stopped, error -5`，说明当前真实固件恢复仍不完整。
- 恢复 `77329092b698`/`3a574df09960` 的 RC0 LPASS `pcie_drv` 交接实现，并用 CNSS2 在 WoW Entry/系统唤醒时维护的新 M3 状态替代已删除的 ath12k 通知。仅在 Vermeer、匹配 RC0、LPASS 通道可用、L1SS 已进入且无 pending wakeup 时执行；协议失败保持 AP 时钟并停止后续交接。尚未实机验证。

- 启动 230 去除了 MC0、SH0、SN0、CN0 的最终最低票，开机后 `K70ICC` 已执行、Wi-Fi 验证通过。用户拔线测试后再次死机重启到启动计数 231。启动 230 的复位参数为 `pureason=0x80011/pdreason=0x2`，启动 231 变为 `0x80081/0x80`；`vendor.minidump.crash_reason=Normal`，pstore 没有内核 panic。无法仅凭现有日志判断复位发生在拔线瞬间还是休眠后段，但释放最低互连票与复现相关。
- 原 PM 页位于 console 区域尾部。启动 231 只保留页头签名，三个槽和镜像均丢失，阶段全部为空；pmsg 页的签名和 62 字节数据仍在。现把 4 KiB PM 页改放在 pmsg 区域尾部，pmsg 起始地址不变，并增加清理前的 `K70STORE pm raw`。实验中的初始化票交接与释放最低保护一并回退到 `e6561e397682` 的稳定实现，下一次先隔离新的 DWC3 回调。
- 为隔离新的 DWC3 离线回调，在进入清除寄存器前写入 `vermeer_usb_unplug begin`，完成后写 `end`。若再次复位，PM 阶段可直接区分回调内部与休眠后续阶段。尚未实机验证。

- 启动 229 的拔线窗口约 185 秒，其中成功 s2idle 一次共 76.232 秒，由电源键唤醒；没有新的重启。旧版四项 DDR 独立统计已出现在 `K70PM`，但计数和时长均为零。`K70RPMH` 显示四个 BCM 仍为 `X=0 Y=1`，说明上一轮永久保护仍阻止休眠票下降。元数据未保留，不能据此核对上一轮 PM 落盘内容。
- 对照小米 13 [BCM voter](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/interconnect/qcom/bcm-voter.c) 与 [接口同步流程](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/interconnect/qcom/icc-rpmh.c)，补齐启动期间对 keepalive 和 MM0 early keepalive 的统一睡眠票，在 14 个 qnoc 提供者全部 `sync_state` 后清除 init 并重新提交。该实验移除永久 MC0、SH0、SN0、CN0 保护后出现上述复位，因此后续完整回退到 `e6561e397682` 的稳定互连实现，只保留 USB、PM 记录和统计诊断改动。
- DDR 模式表仍按固件目录读取，但 SM8550 需要 QMP `freqsync` 才更新时长。参考小米 13 [统计驱动](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/soc/qcom/soc_sleep_stats.c)，在挂起准备和恢复后的阻塞通知上下文中发送刷新请求并报告失败。

- OS4.0.2.0.XNKCNXM、A 槽、内核 `6.18.68-android17-6-4k-vermeer-kiwiref`，启动计数 229。电池历史中拔线约 185 秒，期间未见再次启动。休眠成功一次 76.232 秒，由电源键唤醒，另一次被 eventpoll 中止。内核日志起点约 3.31 秒，未保留启动初期的 PM 页和 AOSS 解析信息，不能确认旧记录恢复。APSS 累计毫秒数回退，该窗口不计算驻留率。
- 三个 SoC 域和 DDR 模式 11、d0、d3、d4 均无增长。MC0、SH0、SN0、CN0 均为 X=0、Y=1，XO 仅见 PCIe 0 的 AUX、PHY RCHNG、CLKREF。对照小米 13 [PCIe 驱动](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/pci/controller/pci-msm.c)，该镜像的 Kiwi ECAM 后端未启用 DRV 接管，仍保留链路时钟；当时的互连移植也仍使用永久最低保护。
- gadget 停止成功后出现 `HS-PHY not in L2`，未见原 VBUS 释放标记。K70 设备树运行时禁用 SUSPHY 与 ENBLSLPM，旧处理发生在核心退出后。参照小米 13 [DWC3 挂起流程](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/usb/dwc3/dwc3-msm-core.c)，增加 PHY 断电前的可选回调、离线在位信号回读和有界 L2 等待。新增首次挂起时 PM 页回读与上轮记录摘要。尚未实机验证，无法将此前的重启归因于 USB。

### 拔线在位信号与 DDR 模式统计（`e6561e397682`）

- OS4.0.2.0.XNKCNXM、A 槽、内核 `6.18.68-android17-6-4k-vermeer-kiwiref`。启动 227、228 都由 init 成功启动 CDSP，两次 K70AOSS 目录均通过校验，休眠表为 `0x48`，DDR 模式表为 `0xb8`。启动 227 前 61 秒和启动 228 前 264 秒未观察到 `sleep_statsi.c:532`。
- 用户确认拔线后、接线前自动重启。启动计数由 227 增至 228，系统原因仅为 reboot。PM 页头匹配，但旧环为空，两个槽均无有效阶段，pstore 无可读记录。无法判定重启阶段或拔线时的计数。新增页头附近的镜像记录，保留三个域最近的累计次数，独立校验计数与阶段。
- 启动 228 接电时，系统休眠成功 6 次、失败 6 次，累计休眠 133.877 秒。7 对快照覆盖 135.97 秒，APSS 驻留率 98.43%，三个域均无增长。6 份休眠投票中 MC0、SH0 均为 X=57、Y=666，CN0 为 X=0、Y=1，USB 和 PCIe 保留 XO 引用。对照小米 13 [统计驱动](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/soc/qcom/soc_sleep_stats.c)，补充独立 DDR 低功耗记录与投票分布。接电数据不能代替拔线窗口。
- 对照小米 13 [DWC3 外设停止路径](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/usb/dwc3/dwc3-msm-core.c)，在拔线且 gadget 成功挂起后撤销两处强制在位信号。保持原有接电会话、互连保护和 PCIe 策略。尚未实机验证该差异与重启的因果关系。

### CDSP 启动与拔线互连保护（`64fc7e249d71`）

- OS4.0.2.0.XNKCNXM、A 槽、启动计数 226、内核 `6.18.68-android17-6-4k-vermeer-kiwiref`。用户报告上一轮拔线待机约 4 分钟后重启。本次启动原因仅为 reboot，pstore 无可读记录，原 PM 日志头匹配但游标大于有效长度。未取得重启前的休眠快照。K70AOSS 两张表均使用默认偏移，启动时三个域均为零，复查时系统休眠成功与失败计数均为零。
- 此次 CDSP 在约 4.93 秒上线，35.77 秒报告固件 `sleep_statsi.c:532`，37.64 秒恢复。OS4 在约 34.39 秒请求启动 CDSP，旧内核缺少对应节点。对照小米 13 [Kalama PAS 驱动](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/remoteproc/qcom_q6v5_pas.c) 的手动启动配置，接入原厂 early-boot 请求，保留恢复环境自动启动。AOSS 目录按原厂基址与目录字按位或处理，仍限制在映射范围内且校验记录。
- 接电时 DWC3 保持带宽，拔线时可能释放最后一个真实请求。恢复 `7da502f748b0` 的保守互连保护组合，撤销 SH0、SN0 和 CN0 的启动放宽项。未强制释放 XO 或降低 MC0 保护。沿用 `35b6e41dc769` 的 PM 专页，用独立双槽降低游标损坏造成的信息丢失。上述变更尚未实机验证，不能据此确定重启原因。

### 休眠表定位与持锁统计（`570b19085072`）

- OS4.0.2.0.XNKCNXM、A 槽、启动计数 224、内核 `6.18.68-android17-6-4k-vermeer-kiwiref`，运行 `e4834cd4512e` 对应镜像。Qcril 锁持续 115.916 秒，最后一次可见请求到释放为 60.007 秒。合并两次快照后可见 11 个请求及其回调，首条已晚于持锁起点 8.750 秒。无法确认最初的未完成请求，未改动原厂超时。
- 持锁释放后接电息屏 180 秒，休眠成功 9 次、失败 14 次、累计 154.881 秒，唤醒后联网验证通过。相对启动 223，内核明确记录的接收锁中止从 3 次降至 1 次，接收锁事件增量从 98 增至 191，累计持锁增量从 1781 增至 3399 毫秒。本次另有两次闹钟设备忙中止。无法凭两轮不同流量推断逐包修复的实际节电效果。
- 两轮各 9 份休眠投票快照中 MC0 和 SH0 均非零，同时保留 USB 与 PCIe 时钟，AOSD、CXSD、DDR 无增长。对照小米 13 [fuxi-t-oss 统计驱动](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/fuxi-t-oss/drivers/soc/qcom/soc_sleep_stats.c)，在板级校验固件表位置，无效时保留原偏移。启动日志可区分来源，尚未实机核对。未强制清除互连投票或切换 PSCI deep。
- 启动 223 和 224 都在约 35 秒处出现 CDSP 固件 `sleep_statsi.c:532` 异常后自动恢复，尚未证实与整机休眠统计的关系。

### Kiwi 逐包接收唤醒锁与持锁分析（`e4834cd4512e`）

- OS4.0.2.0.XNKCNXM、A 槽、启动计数 223、内核 `6.18.68-android17-6-4k-vermeer-kiwiref`，运行 `30d01827bbcd` 对应镜像。辅助接口先收到早到的映射，约 18 毫秒后解绑，随后新映射成功。未见无效 Peer 解绑、状态转换或固件唤醒超时告警，联网验证通过。
- 同次启动中 Qcril 部分唤醒锁持续 96.072 秒，在最后一个可见请求后 60.007 秒释放。原厂服务每次请求重新安排默认 60 秒超时。保留的 7 个请求都有 AIDL 回调，日志未覆盖持锁起点，无法确定最早的未完成请求。新增离线配对工具，未更改通信服务超时。
- 持锁释放后接电息屏 180 秒，s2idle 成功 9 次，共 163.15 秒，RTC 唤醒 7 次，USB 唤醒 2 次。11 次中止中有 3 次报告 WLAN 接收唤醒锁。14 对 K70PM 快照覆盖约 167.1 秒，APSS 驻留率 97.59%，调制解调器 97.37%，AOSD、CXSD 和 DDR 无增长。唤醒后仍通过网络验证。接电测试未验证整机深层掉电或电池待机电流。
- 小米 13 参考脚本 `c3956156ce7c` 的接收适配只为该文件补充 GRO 头文件。检查 Vermeer 的接收循环发现同一批中单播包的持锁决定可延续至组播包。改为逐包判定，隔离 ARP 与连接统计状态，保留原厂超时。主机覆盖混合收包，尚未验证此问题在上述 3 次中止中的占比。修正离线统计将启动探测计为异常窗口的问题。

### Kiwi 总线挂起保护和提前解绑（`30d01827bbcd`）

- OS4.0.2.0.XNKCNXM、A 槽、启动计数 221、内核 `6.18.68-android17-6-4k-vermeer-kiwiref`。只读 ADB 确认 Wi-Fi 服务映射了原厂库，链路统计请求到达 HDD。运行时累计挂起 15.9 秒，观察到 16 次运行时唤醒事件。启动约 71.70 秒发出唤醒请求，74.22 秒链路统计超时，75.76 秒 PMO 等待固件响应超时，约 86 秒触发 RDDM 失败，随后 MHI 复位未完成。未观察到正常关联及 Peer 映射，不能凭无告警判断 Peer 修复通过。采样时未进入系统休眠。
- 小米 13 参考脚本 `c3956156ce7c` 的 Kiwi 构建命令未强制打开总线自动挂起。Vermeer 保留空闲挂起，在开启请求生效或仍有打开的接口时阻止新的运行时挂起。按原有 PLD 语义区分固件断言触发失败和普通启动错误，前者沿用单次恢复限制。后续测试使用这一版，尚未包含下述 UNMAP 修正。
- 同一 ROM、槽位及内核版本，启动计数 222。Wi-Fi 完成关联并通过网络验证，原厂库已映射，链路层统计持续更新。APF v4 可读回旧程序处理的 70 个包，后台扫描为零。开启后总线累计挂起时间保持在 16124 毫秒，未复现固件唤醒超时和 Peer 状态转换告警。息屏 60 秒后点亮仍联网。系统休眠成功及失败计数均为零，QcrilOemhookMsgTunnel 持有跨越测试窗口的部分唤醒锁。整机休眠、长期耗电和真实故障恢复尚未验证。
- 辅助接口在主机创建 Peer 前收到 MAP，约 30 毫秒后收到 UNMAP。小米 13 参考脚本按 ID 删除暂存记录后仍走无效 Peer 统计。现按接口和可用地址匹配撤销，仅在没有活跃 Peer 且确实撤销了暂存映射时跳过误计。主机测试覆盖旧格式、重复撤销、跨接口、地址不符、WDS 和已有 Peer，待实机复测。

### Peer、原厂 HAL 和电源管理适配（`5d724dc03f2e`）

- OS4.0.2.0.XNKCNXM、A 槽、启动计数 220、内核 `6.18.68-android17-6-4k-vermeer-kiwiref` 的后续只读采样累计出现 19 次 ACTIVE 直接进入 INACTIVE、2 次 INIT 直接进入 FREED。另见断线和关联拒绝，随后自动重连，未证实其与告警的因果关系。对照小米 13 参考补丁 `c3956156ce7c` 的早到映射缓存，保留回放与撤销逻辑。Vermeer 未编译 FEATURE_AST，补齐普通 peer 的逻辑删除，防止迟到的映射使其重新激活。
- 同次采样中运行时挂起时间为零，系统睡眠阶段 IPCR 通道重置失败 18 次并有一次早期恢复返回 -5。启用 QCACLD 总线自动挂起，配对 HIF 启停。Vermeer 的 WCN7850 已处于 M3 时避免 QRTR 再次访问 PCI 寄存器。设备接通电源，不能据此估算长期待机耗电。
- 使用配套 ROM 的原厂 HAL 表接入链路层统计、后台扫描、APF 和 ND 卸载。开启扩展扫描并修复编译问题。CNSS2 对运行期固件故障只允许一次受限恢复，补齐等待退出和错误处理。新镜像尚未实机验证，未主动触发故障。

### Kiwi v2 首次移植与开关修复（`462f6128c48a`）

- 刷入保留固件策略的版本后，在 OS4.0.2.0.XNKCNXM、A 槽、启动计数 220、内核 `6.18.68-android17-6-4k-vermeer-kiwiref` 实测。首次启动及关闭约 61 秒后重开均为 `boot_skip=1 keep_fw=1`，HAL 第一次写入即被接受，扫描、关联和 Android 网络验证均成功。关闭时确认 PSOC 空闲计时器禁用。重开请求至接口就绪约 3 毫秒，至关联完成约 1.33 秒。采样期未见旧版的固件就绪超时、恢复中拒绝开启或 NAPI 删除告警。补测主机端空闲计时器及 PCIe 变速分支。未覆盖真实固件崩溃恢复、长待机耗电和多轮开关。
- 本轮只读 ADB 抓取对应 OS4.0.2.0.XNKCNXM、A 槽、第二次采样启动计数 219、内核 `6.18.68-android17-6-4k-vermeer-kiwiref`。旧包在启动约 33.36 秒注册 wlan0，33.65 秒触发 PSOC 空闲关机并出现 NAPI 删除告警。44.16 秒 HAL 首次开启获接受，随后打开接口触发固件重启，84.97 秒等待 FW_READY 超时，恢复关闭，144.37 秒空闲重启等待超时。后续控制请求在恢复状态返回 `-EAGAIN`。ueventd 选用 ODM 的 INI，上一轮 vendor 副本未使启动跳过生效。
- 对照小米 13 参考脚本 `c3956156ce7c` 的 PCI_MSM 路径，Vermeer 由 PCI pwrseq 管理供电。移除 INI 副本，在匹配板型及供电模式时禁用 QCACLD 的 PSOC 空闲关机，补齐关闭恢复时空闲重启的错误通知。保存 6.13 以后动态分配的 RX dummy netdev，依次停用、删除 NAPI 和释放设备。HAL 分开记录控制写入失败和接口等待超时。新包尚未实机验证，需复测开关、扫描、联网和待机。
- 用户后续实机记录显示 CNSS2 的 13 项最近结果均为零，七个模块、控制节点和主接口已出现。开启仍连续返回 `-EAGAIN`，此前关于缺少模块的判断只适用于上一份记录。内核直接读取 ODM 和 vendor 的 INI 时分别遇到打开和固件加载权限拒绝。HDD 探测成功，不能据此判定配置解析失败。另有厂商服务读取 persist 文件属性被拒绝，未改动该文件或授权。
- 使用对应 ROM 的 INI 生成只读固件副本，启用 QCACLD 已有的加载阶段空闲关机跳过选项，以排查首次开启前的关机竞争。新增 `on_status` 区分驱动恢复、未加载、上下文缺失和空闲任务竞争。尚未实机确认本轮配置是否生效、开关是否恢复及首次关闭状态的耗电。
- 用户提供的启动记录中，四次开启均在约 5 秒后返回 `-ENOENT`。六个前置模块已加载，未见 `kiwi_v2`。没有本次内核探测日志，无法确认首次失败的调用。QCACLD 在 PLD 注册成功后才创建控制节点。
- Vermeer 设备树选择由 PCI pwrseq 供电，移入的 CNSS2 未解析该模式，PCI 探测后仍尝试 D3hot 和关机。补齐板型及供电模式判断，保留首次 MHI 启动前的 D0，修正 MSI 分配负错误码被吞及 MHI 接收无效 IRQ 的问题。增加 CNSS2 只读阶段结果和模块插入失败日志。核对 OS4.0.2.0.XNKCNXM 的 OTA 摘要，确认对应 modem 镜像包含 Kiwi v2 主固件、国行 N11 板级文件、监管数据库和 PHY 微码。尚未实机验证。
- 对照 [小米 13 系列 6.18 适配脚本](https://github.com/kkkpc/xiaomi13_Linux_android_kernel_618_for_sm8550/blob/c3956156ce7c4193c451dfda531fad72d35bfebb/kernel-6.18/k618_tp_fix.py)，核对 17 个 cfg80211 回调、漫游 peer map 和 ADDBA 暂存。Vermeer 使用 ECAM 适配和 N11 固件选择。当前 Wi-Fi 端点无 `qcom,iommu-group`，未照搬参考板 PCI_MSM 的旧 IOVA 属性回退。
- 非阻塞 `ON` 原先仍可能在同步取消空闲任务时等待运行时恢复和固件关机。现在按 HDD 上下文协调关机与取消，关机先开始时返回 `-EAGAIN`，由 HAL 重试。主机测试模拟两种顺序、关机失败及最后一次重试，尚无实机日志证明该竞争是开关卡住的原因。
- 默认 DDK 覆盖层增加七个 WLAN 模块，Android 使用独立服务异步加载 CNSS2 和 QCACLD。针对进系统后开启 Wi-Fi 卡住的问题，主机测试直接编译 HAL，模拟节点缺失、暂未就绪、写入中断、权限拒绝、短写、接口保留及超时回滚。测试未覆盖真实内核调用延迟和固件启动。
- 核对 Skyward 0.3.0-onyx.1 配置与内核固定摘要后，确认原配置使用 `qca_cld3_kiwi_v2`。只匹配打包名 `kiwi_v2` 会遗漏原加载项。脚本兼容两个名称，在主机上对实际配置连续运行两次，WLAN 模块和写入列表均为空，supplicant 指向包装脚本。尚未实机验证 Android 开关和 Recovery 联网。

## PQ 主屏合成与线性 AB30（`8c7e5827bb89`）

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
