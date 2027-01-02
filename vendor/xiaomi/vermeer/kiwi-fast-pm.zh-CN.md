# Kiwi 系统 WoW 与 RC0 快速挂起

仅用于 Vermeer 调试版 Kiwi CNSS 和 s2idle。两个 root 参数均位于 `/sys/module/cnss2/parameters/`，权限 0600。选择在系统挂起时锁存。修改开关不会替换已经保存的恢复路径。

|vermeer_wow_m3|vermeer_wow_fast|RC0 系统挂起|
|---|---|---|
|N|N|跳过系统 M3（关闭快速预设）|
|Y|N|原有普通 M3 实验|
|N|Y|主机侧 M3_FAST 与 LPASS 交接|
|Y|Y|拒绝实验，返回 -EBUSY|

快速路径要求板级 auto_handoff 开启且 once 为零，不改变运行时 PM、共享供电或蓝牙配置。没有强制设置全局 drv_connected。快速恢复跳过普通 M3 的延时和寄存器探测实验。在发出 WoW 请求前，若 L1SS 未启用、禁止省电、缺少唤醒 IRQ 或无可用 LPASS 通道，则沿用普通 WoW 并保留本地时钟。有未完成事务、访问受阻、唤醒待处理或本轮握手失败时按原路径中止，禁止中途切换模式。

默认调试版保留 PIPE。在已验证的 RC0 上，两个独立 AUX 句柄必须指向同一硬件，AUX 至少有两个使能引用，RCHNG 和 PIPE 各至少有一个。确认 LPASS ENABLE 后撤回 PHY RCHNG、PHY AUX、RC AUX，唤醒时按相反顺序恢复。检查 `KiwiFast` 和 `K70PCIeClk`，AP 撤票后其他主机仍可能维持分支。调试版默认关闭 `mc_auto` 降票实验，`K70FastMC` 的 handoff=1、idle=0 表示已交接且未请求释放 MC0 下限。

## 收包线程与总线挂起

Kiwi 调试版开启快速挂起（板级 DRV）或模式 1，且使用 DP RX 线程时，cfg80211 先暂停 TX 和补包线程，RX 投递线程继续运行。PMO 总线挂起请求成功后，在 HIF 挂起前通过原有事件通知各线程处理队列并等待停止确认。运行时 PM 保持原时序。

有活动 RC0 票据时，系统挂起在请求 WoW 前和 PMO 成功后各检查一次。出现 `reject_rc_pre` 时还未请求 WoW，出现 `reject_rc_ack` 时先恢复 PMO。检查通道、票据、ACK 和挂起期间的唤醒事件。任一检查发现唤醒后，本张票据失效，后续 ACK 无法恢复它。CNSS 和 PCIe 的后续检查仍然生效。

复测时保留完整挂起和恢复日志。若出现 `KiwiReject stage=reject_rx_park`，检查线程管理器状态及停止确认超时。若出现 `reject_rx`，检查最终队列检查前是否又有包到达。两种情况都会中止本次挂起。对比同 ROM 下的尝试数、拒绝数、恢复后收包和 Wi-Fi 连接情况，测试时长需覆盖 300 秒后的边界。

## 快速挂起预设

`VERMEER_KIWI_FAST_PM` 在调试版默认 1，普通版固定为 0。调试版设为 0 可回退。它独立于固件诊断开关 `VERMEER_KIWI_MODE1`。使用独立目录，内核、CNSS、qcacld 和覆盖层必须来自同一轮构建。例如在仓库根目录执行以下命令，ROM 指向官方全量 OTA。

```bash
args=(ROM_ZIP="$ROM" OUT_DIR=out/fast-v35 KBUILD_BUILD_VERSION=v35 VERMEER_KIWI_MODE1=1 VERMEER_KIWI_FAST_PM=1)
./build.sh --debug --sukisu "${args[@]}"
./build.sh --debug --sukisu verify-boot verify-modules "${args[@]}"
```

预设将 `vermeer_l1ss` 和 `vermeer_wow_fast` 设为 Y，`keep_clocks=N`、`keep_mask=0x8`，只保留 PIPE。普通 `vermeer_wow_m3` 和 `enable_first` 必须保持 N。逐路试验前先在清醒状态关闭 keep_clocks。参数仍可通过原有授权接口调整。预设不启用 ftrace 或延时、探测、强制投票实验。

开机后核对内核版本、两端 KiwiL1 状态和实际参数。L1SS 请求失败时沿用原回滚逻辑。拔线休眠时按同一轮的 KiwiFast prepare、clocks、finish 和挂起成功增量确认是否走完 M3_FAST。对比 USB 时钟或功耗时应保持相同的 Wi-Fi 开关，单看参数初值不能确认进入深睡。

## 按 KiwiFast 的轮次读日志

1. CNSS 的 prepare 检查唤醒源、投票和 LPASS 通道，分配非零轮次并保存通道代次。未分配时日志编号为 0。
2. PMO 在 HTC 与接口均允许链路休眠的系统 WoW 上请求 bit 4。WoW flags 应同时含 bit 4 和 bit 5，其他位保留。只在原有等待成功、无 NACK、非强制完成且信用足够时确认。结合 wow_request、wow_reject 和 HTC 跟踪检查缺失的确认。轮次只用于主机内部，不能替代固件回读。
3. suspend 记录 [MHI 快速挂起](../../../drivers/bus/mhi/host/vermeer.c) 结果。仅接受匹配的 M0 或 M2 快照，不写硬件 M3。CNSS 阻断休眠态寄存器访问，QRTR 保留通道。late 阶段保存 PCI 状态并记录 arm，独立于普通 mc_idle_m3 标志。子设备 noirq 再查空闲。
4. RC0 父设备在 noirq 验证通道代次、L1SS、CLKREQ、时钟及唤醒条件。LPASS 日志记录 cmd、seq 和返回值。未验证的通道先完成 ENABLE/DISABLE，再执行 ENABLE、撤本地时钟、SLEEP。四条命令分别为 ENABLE 0xc0000000、DISABLE 0xc0000001、SLEEP 0xc0000005、WAKE 0xc0000006。父设备跳过交接会中止快速挂起。
5. 恢复按 WAKE、时钟、CLKREQ、DISABLE、链路、MHI 控制窗口顺序进行。resume 记录快速恢复结果，异常 EE 禁止重放门铃。检测到 RDDM 后通过已有状态回调上报。finish 结束轮次，返回值只反映 CNSS 本次回调，不能单独证明系统已休眠。用系统 PM 跟踪核对实际时长。

## 故障边界

已经提交的 ENABLE 失败时需要确认撤销。SLEEP 失败由父设备当场回收。WAKE 或 DISABLE 缺失确认、时钟或 PARF 恢复失败都会保持访问阻断，不能靠重试普通 M3 解锁。普通 M3 不作为快速路径后备。发生失败请保留首个错误和回滚日志。

在仓库根执行 `python3 -m unittest vendor/xiaomi/vermeer/scripts/test_fast_pm.py vendor/xiaomi/vermeer/scripts/test_kiwi.py`。模拟覆盖状态转换、代次、WoW 标志、开关冲突、撤销与丢失 ACK。硬件中断、LPASS 内部行为、真实 M2 恢复、SMMU 时序和固件 0x6d 积压仍需实机验证。

## v5 的 RC0 noirq 诊断

保留两个开关的默认值。只在快速路径首次 ENABLE 之前为 L1SS 预留 1000 微秒的观察预算，每次采样间隔请求 50–100 微秒，调度可能使实际用时超过预算。握手复核与 ENABLE 后复核均只采样一次。不会在此处主动清 CLKREQ、写 ASPM、探测端点或提前撤时钟。LPASS SLEEP 的 5 毫秒参数保持不变。

按同轮 arm 后到 resume 前的日志判读。

|日志|含义|
|---|---|
|skip opp / missing aux / irq_off / policy|主机资源、IRQ 上下文或策略不满足，未执行交接|
|check valid=0 或 ack=0|检查通道、代次 gen、fault、owner、once、auto 和是否有唤醒。直接返回 -EAGAIN|
|gate=pre / probe / enabled|首次发送前、探测撤销后、正式 ENABLE 成功后。ctrl 为 PARF +0x20，first 与 stts 为 +0x24 首末值，clkreq 为 +0x2b0，us 为本段耗时|
|reason=no-l1ss / l1-inhibit / override|分别检查 stts bit 8、ctrl bit 5、clkreq bit 1。不会为通过检查而强制修改寄存器|
|reason=invalid / wake|寄存器读回全 1 或有待处理唤醒。samples=0 表示未采样，不能把占位值当成读取失败|
|LPASS cmd|sent 表示传输层接受，retry 为忙重试次数，ret 表示发送和确认结果。sent=1 不保证收到 ACK|
|noirq handoff=0 skipped=1|板级未实际移交，父设备转为 -EAGAIN。handoff=-11 skipped=0 表示下层直接报错|
|clocks dropped / restored|本地代码已撤销或恢复四路投票，不能证明共享时钟物理关闭。恢复还要确认 WAKE、CLKREQ、DISABLE 和链路|

若没有 noirq 汇总，先查主机进入交接前的链路、互连和 PM 域错误。诊断本身会改变时序，连续出现 no-l1ss 时应检查实际 ASPM 和固件投票，不应据此直接增加等待时间。

## v6 的 ENABLE 优先握手实验

调试版在 `/sys/module/pcie_qcom_vermeer/parameters/enable_first` 提供 0600 布尔参数，默认 N。仅在 CNSS 选择快速挂起时按轮次锁存。普通 M3 保持 N，快速挂起 Y 且 enable_first 为 Y 才执行实验。该参数持续生效，系统自动重试也可能再次握手。测试结束时先关闭快速挂起，再关闭 enable_first。

- PCI 和 L1SS 行按轮次和 BDF 区分根端口及端点。按 KiwiL1 的阶段查看 pre-wow 和 system-resume 快照，late 阶段只执行必要的 PCI 状态保存及交接检查。err 非零时丢弃该设备快照。pos 为零表示没有缓存的 L1SS 能力位置。ltr 为能力位置和两项延迟的原始合并值，位置为零时不解释数值。比较双方 LNKCTL 的 ASPM 位、CLKPM、DEVCTL2 的 LTR 使能和两端 L1SS_CTL1 低四位。设置值不能证明链路已进入对应子状态。
- MHI 行在尝试转换后输出锁内取得的原 PM、设备状态及 pending、wake 计数。clock-count 行按 RC AUX、PHY AUX、RCHNG、PIPE 记录时钟框架总使能计数，包含共享用户，不能据此推断 CLKREQ# 电平。
- probe=1 时保留通道、WoW、唤醒、寄存器有效性、L1 禁止位及 CLKREQ 覆盖检查。仅允许在 pre 采样还没有 L1SS 时继续。无论链路是否已进入 L1SS，都只做一次 ENABLE 和对应的 DISABLE，不发 SLEEP，不撤四路时钟，也不把这轮记为已验证交接。
- ENABLE 被传输层接受后，即使超时或收到错误也尝试 DISABLE。两条命令之间不读 PARF、PCI 配置或 BAR。DISABLE 成功后才可采样 returned，不能凭它判断 LPASS 持有期间的瞬时状态。submitted=0 表示未提交，此时 disable=0 不表示收到 ACK。撤销未确认时 blocked=1，保留访问阻断，停止测试。传输或应答故障会禁止进一步交接。
- 正常握手也主动返回 -EAGAIN，让父设备检查链路并执行挂起中止恢复。用 probe-only、两条命令的 sent 和 ret、CNSS resume 与 finish 联合判断。不要把这轮 noirq -11 当成真实休眠结果。

排查 `reject_rc_ack` 时先按 KiwiFast 编号查找 WoW 行。这条路径已通过 PMO 的固件应答检查。`ack` 表示 RC0 本地是否接受本次交接，`valid` 表示票据、通道和唤醒检查通过，`wake_seen=1` 表示本轮已观察到待处理唤醒。结合相邻的 Pending Wakeup Sources 确认当时的唤醒源。若出现 `reject_pmo`，另查固件拒绝原因和等待超时日志。若仅在 arm 阶段返回 -11，检查 HIF 唤醒中断和 KiwiInitial 记录。

## v7 的独立 ASPM L1SS 实验

调试版 CNSS 参数 `/sys/module/cnss2/parameters/vermeer_l1ss` 为 0600，默认调试版为 Y。它独立于普通 M3、快速挂起和 ENABLE 优先握手。首次验证建议将这三项都保持 N。开启后会影响日常运行时链路节能，熄屏前也可能进入 L1 子状态。关闭时同步撤销本实验增加的两项请求。读回参数只表示软件请求，实际链路状态需结合寄存器和 PARF 判断。

- 仅接受 Vermeer 的 RC0 Kiwi 端点。运行时写入查找 0000:01:00.0，持有设备引用、设备锁和运行时电源引用，串行检查 CNSS 总线及恢复状态。设备忙、正在挂起、链路不可访问时拒绝请求。模组加载参数在枚举后处理，先保留关 DMA 的原始 PERST 恢复镜像，再尝试变更当前链路。设备复位前撤销实验，避免恢复混合配置。
- 要求两端 D0、LTR 路径和 LTR 使能、ASPM L1、原有 L1SS 低四位均为零，PCI 策略为 default，已启用状态与默认掩码一致，两项 ASPM 子状态均可用且未被禁用。仅请求 ASPM L1.1 和 L1.2。保持 CLKPM、PCI-PM、LTR 门限、全局策略和其他设备不变。
- 查找 `KiwiL1`。enumerated 位于 CNSS 探测时保存默认配置前，fw-ready 位于固件就绪后调用 WLAN 驱动探测时。before、after 对应策略变更前后，runtime-resume 为首次成功运行时恢复，变更后重新采一次。pre-wow 和 system-resume 对应实验或快速挂起的系统休眠前后。每个阶段结合紧随其后的 KiwiFast PCI、L1SS 行阅读。无快速挂起轮次时编号为 0。调试版启动阶段的少量快照在开关关闭时也会记录。
- policy 行的 support、capable、default、enabled、disable 是 PCI 内核状态掩码，和寄存器位号不同。成功时应看到 request=1 ret=0、active=1 fault=0，两端 L1SS_CTL1 低四位为 0xc，关闭后均为 0。不能据此认定硬件已经进入 L1SS。
- 写后读回不符会撤销新增请求。系统 WoW 前发现子状态被覆盖或 LTR 失效时尝试关闭实验并中止本轮。若回退无法确认、fault=1 或出现 -EUCLEAN，停止休眠测试，保留日志，先检查 RC0 控制权和链路状态。不能以开关显示 N 代替回退确认。

## v8 休眠诊断

调试版新增两个默认关闭的 tracepoint。沿用独立 tracefs 实例、mono 时钟和 record-tgid。启用事件本身不会开启 L1SS、M3 或 Fast Suspend。不要在无授权时改动设备。采集结束后保留完整 trace 头和各 CPU stats，检查丢失事件。

- 在已有 alarmtimer、RTC 和 IRQ 跟踪上增加 `vermeer:vermeer_timerfd` 和 `power:wakeup_source_activate`。后者可过滤 `name == "[timerfd]"`。不要只过滤闹钟时钟，普通 timerfd 也可能通过 epoll 获得唤醒锁。cookie 在本次启动内标识一个 timerfd，creator、setter 是创建和最后设置它的 TGID，fd 属于设置进程，传递或复用后可能失效。absolute、relative 的 value 和 interval 单位是 ns，fire、notified、consume 的 value 是 ticks。回调线程可能是 idle。只把同 CPU 的 fire 与 notified 之间新激活的同名唤醒源归给该 cookie。已激活的锁不会重新触发 activate。consume 表示读取计数，不能证明用户态拷贝成功。用 `scripts/decode_kiwi_rtc.py` 单独核对 RTC IRQ、到期时间和设置线程。
- 在原有 `wlan:vermeer_wmi` 和 `vermeer_wow_wmi` 跟踪上增加 `vermeer:vermeer_lpass`。LPASS 记录命令返回时的 ticket、cmd、result。按出现顺序看最早的 `reject_*`。reject_rx 是 RX 帧数，reject_writers 是写入者原值，reject_hal_work 是待执行写入数，reject_tasks 的 id、result、base 是 tasklet、组 tasklet、work 数量，reject_drain 的 result 是诊断 CE 排空结果。reject_hif、reject_txrx、reject_pmo 等上层标记记录 errno。只在对应特性编入时才有 DAL 和 IPCI 投票分支。跟踪只观察原有返回和回滚。
- 在仓库根运行 `python3 vendor/xiaomi/vermeer/scripts/decode_kiwi_pm.py TRACE > report.json`。每个系统 wow_request 到下一次任意 wow_request 之间为一个观察窗口。handoff_ok 为 null 表示没有观察到 LPASS 命令。last_diag_before 和 first_diag_after 是交接前后主机收到的诊断包的固件基准字段，不能当作 LPASS 命令的固件执行时间。dtim_ticks 依 MAC 配对，awake 保存 0x5718 计数和原始固件时标，计数事件本身不含 MAC。注意 threshold_seen、discontinuous、0x5717、0x6efc 和 0x4015。固件时标仅在相同固件时钟域内比较。
- unknown 为未识别的诊断包，fw_tail 的 seq、id、result 分别是已扫描记录数、停止偏移和剩余字节数，可能为其他记录格式。解码器记录 gaps，窗口外事件保留在 outside。没有观察到 0x5718 不能证明 0x6d 队列为空、定时器暂停或内部计数为零。跟踪有覆盖或丢失时不要据此判断计数连续性。

## v9 链路失联与独立恢复

快速挂起仍需显式开启。在 WAKE 成功并恢复四路本地投票、撤销 override 后，调试版在 DISABLE 前以 150–200 µs 间隔复读本地 PARF，连续两次 0x20 即结束，最多 25 次。采样上限不含调度开销。0x20 只是既有成功样本的观察值，不代表 CLKREQ 引脚电平或链路有效。读回全一或 override 再次生效会保持阻断。核对 KiwiRestore 的 first、last、stts、votes 和 post-disable 的 LNKSTA、LTSSM。收到 DISABLE 确认后才检查 DBI，DLLLA 有效且 LT 清零才允许子设备继续访问。出现 RC0 link slow 时核对是否进入 LTSSM 重启分支。

LINK_DOWN 与固件错误共用一次性恢复额度。只有已注册、已启动且不在系统 PM、卸载或重启中的 Kiwi 才能进入。在配置空间失联时先关闭 MHI 访问，保留旧 DMA 映射。缓存为 D3cold 时只允许已被同一 RC0 阻断、时钟和控制权已收回的链路进入本地检查。新失联需连续五次检测到链路不活动且 LTSSM 在 Detect，才可使用 PERST。重训练后核对硬件 D0、BME、保存镜像和 BAR，再重新验证 DMA 停止。不能验证时保留隔离和映射，禁止手动清除保护或强行切换 L1SS。

确认停止后才会下电旧 MHI、核对两端 L1SS 和执行 WLAN 独立复位。KiwiLink 记录 DMA 和配置回退结果。调试版的 `KiwiSupply rail=… enabled=…` 来自 regulator 启停完成事件，按 WCN7850 PMU 供电名称筛选并限速。共享轨事件无法识别投票方，缺少记录不能证明没有操作。蓝牙持有共享单元时，单独循环 WLAN 投票不应触发共享单元关闭。日志不能测量实际电压或参考时钟波形。故障后本轮启动可能禁止新的 DRV 交接。

采集 timerfd 时同时开启 `vermeer:vermeer_timerfd_ws` 和原有 timerfd 跟踪。clock_change 表示时钟变化取消通知，consume_cancel 表示用户读取返回取消。离线报告 wake_locks 通过唤醒源 id 和激活次数 generation 配对 begin 与 end。回调之外的激活保留时间，不猜测进程。单调时钟不计入深睡时间。首轮额外 ENABLE/DISABLE 探测在同一 ticket 内只接受一次，handoff_ok 只表示控制消息成功，仍须核对 RC0 和 CNSS 的恢复日志。

## v11 逐路时钟与深睡诊断

调试版在 `/sys/module/pcie_qcom_vermeer/parameters/` 下增加 `keep_mask`。写入 0 到 15，接受十六进制，读回十进制。位 0 到 3 依次保留 RC AUX、PHY AUX、RCHNG、PIPE。默认调试版为 8，关闭快速预设时为 0。旧开关 `keep_clocks=Y` 且掩码为 0 时等效于 0xf。两项同时非零，或保留投票与 `enable_first` 同开，prepare 返回 -EINVAL。系统 Fast WoW 在 prepare 锁存选择，以 `KiwiFast clocks` 的 mask 确认本轮值。逆序撤票，恢复和失败回滚只补回撤掉的引用。

对照时保持旧开关 N、普通 M3 和 enable_first 关闭。先验证 0xf，再分别与 0xe、0xd、0xb、0x7 比较，每次只撤一路。确认单项稳定后再组合，每次只改一位。出现失联、链路超时或交接失败立即停止，保留首错。不要同时改变 ICC 下限、USB 引用、L1SS 或网络条件。保留引用不能证明物理时钟运转，也不能保证组合稳定。

在同次启动的拔线窗口前后各读取一次 `/sys/kernel/debug/qcom_stats/vermeer_sleep`。该 0400 文件只在 Vermeer 调试版内建 QCOM_STATS 时提供。第一行给出 19.2 MHz 计数器、窗口内偏移和 ACK 固定偏移。raw_soc、raw_ddr 保留固件原值。按原厂的按位或寻址方式，用 `(0x0c3f0000 | raw) - 0x0c3f0000` 求窗口内偏移，随后检查对齐和 0x400 字节边界。两表地址相同时只列一次。type 的 0x64736f61、0x64737863、低 24 位 0x726464 分别为 aosd、cxsd、ddr。entered、exited、accumulated 保留原始 tick，未补算尚未退出的区间。跨复位、读取时发生切换或计数倒退的样本应丢弃。DDR 表通过 magic、对齐、模式数和长度检查后，输出低功耗模式 ddr_lpm 和频率项 ddr_mhz、cp 的 count 和 ticks，保留零计数项，不发 QMP 同步请求，固件数据可能滞后。地址异常或名称未知时不采用该表，不改 ACK 取值。

### 判断休眠请求来自哪里

1. `K70CN0` 在 prepare_late 保存最近一次 ICC 聚合结果，恢复时输出。seen=0 表示还没有样本。floor=1 表示保护策略开启。demand=1 表示加下限前已有休眠请求。用同一源码树运行 `python3 vendor/xiaomi/vermeer/scripts/decode_cn0.py < dmesg.txt`，按日志行号查看 SM8550 节点名。floor-only 只描述本地聚合，节点名无法直接定位进程。
2. 按 seq 匹配 `K70TCS` 和 `K70RPMH(in_susp#序号)`。只报告挂起期间最后一次取得缓存锁的 flush。dirty=0 表示复用缓存，dirty=1 表示尝试更新，ret 非零表示失败。mc_drop、mc_rewritten、mc_fault 分别记录 MC0 临时撤票意图、改写和故障标志。缺行时不能认定提交成功。
3. 对照前后两份 vermeer_sleep、K70PM 和 K70XO。缓存中有 CN0 投票不能证明它阻塞了 AOSS，也无法排除其他处理器投票。

用 `K70RPMH(in_susp)` 看休眠投票，`K70XO` 看进入 s2idle 的直接引用，另用 K70PM 配对计算驻留。相等的 XO 缓存值不表示写入了切换命令。全零记录不能单独证明未深睡。比较功耗还需同条件等时长的拔线电量计差值，排除接线充电段。

模式 1 沿用默认关闭的 `vermeer_wow_wmi` 和 `wlan:vermeer_wmi`。系统挂起的 BPF_ALLOW 附带有效以太网头时，`decode_kiwi_pm.py` 输出 bpf_unicast 或 bpf_group、EtherType、IPv4 协议或 IPv6 首个 Next Header、捕获字节数。-1 表示未解析。按时间和 wake_reason 对齐 IRQ 274，区分运行期事件。没有报文头时不能推断来源。该事件不记录地址、端口或载荷，也不改变过滤规则。

### ICC 同步和深睡诊断

先核对 `/sys/bus/platform/devices/metis/driver` 指向 `vermeer-metis`，再读取 `/sys/bus/platform/devices/interconnect-1/consumer:platform:metis/status`。正常绑定时应为 active。若仍是 available，检查 Metis DDR 路径的探测错误和延迟探测列表。不要手动解绑、强制同步或放开 ICC 下限。

Vermeer 当前设备树预期 14 个 provider。启动稳定后确认 14 条路径各回调一次、synced=1、无残留 init 行。拔线后再查 K70ICC 的 init_bw 是否为 0。即使初始化值已清除，真实消费者和板级安全下限仍可能维持投票。

在同次启动、拔线前和接回后分别保存只读的 `/sys/kernel/debug/interconnect/vermeer_sync`、`interconnect_summary` 和 `/sys/kernel/debug/qcom_stats/vermeer_sleep`。同时保存含完整挂起窗口的内核日志。按以下顺序核对。

1. 比较 expected、tracked、callbacks 和 synced。tracked 最多 32 个路径，每个最多 127 字节。tracked 与 expected 不同表示清单不完整。按 index 对照设备树与注册列表。缺少 provider 行表示读取时未注册，calls=0 表示尚未观察到该路径回调，重复回调会增加总数。index=-1 表示未匹配。init 为框架保留的初始带宽。启动过程中重读一次确认结果。
2. 用前述 decode_cn0.py 同时解码 `K70ICC` 和 `K70CN0`。initial 表示最后一次聚合来自节点注册，init_bw 表示当时仍有初始化下限，clients 只统计已启用且具有非零休眠带宽的请求，含默认 tag。mixed 表示二者并存。init-only 表示仍有初值且未见休眠消费者，不能单凭此项认定硬件投票。unobserved 是未采样。votes 是进入与恢复时的 CN0 聚合次数，持续相同可能在复用旧结果。各位图独立读取，跨更新出现不一致时重测。亮屏后的通用带宽值不能替代休眠桶。
3. 按 seq 联查 `K70MC0` 和 `K70TCS`。addr 表示找到 MC0 地址，auto、idle_m3、window、programmed 是 flush 结束时的状态。tagged 是缓存中标记为合成下限的休眠消息数。M3_FAST 交接成功不能推出 idle_m3=1。只有 mc_drop、mc_rewritten 和 ret 一起才能判断是否成功改写。
4. `K70AOSS(pre_suspend)` 与 `K70AOSS(post_suspend)` 和对应 K70PM 共用采样。按 index 和 type 配对 count、entered、exited 和 ticks。ticks 是固件原始累计值，不补算当前驻留。全零时再查 DDR LPM 和 APSS 的变化，不能据此认定单个阻塞源。

### 快速交接与 MC0

快速路径沿用 CNSS 的 MHI 空闲和唤醒检查。RC0 完成 L1SS 检查并收到 LPASS SLEEP 成功响应后才记录交接。按 seq 联查 `K70FastMC`、`K70MC0`、`K70TCS` 和 `K70RPMH`。handoff=1 表示交接完成。idle=1 表示本轮 machine_suspend 在 mc_auto 开启、无故障且本地缓存只有唯一带合成标记的 MC0 休眠下限时允许快速路径上报 idle_m3。此条件无法证明其他处理器或物理 DDR 已空闲。

仅在启用 mc_auto 实验时，最后一颗 CPU 提交时再次核对交接和缓存。只有进入 s2idle 才临时改写命令副本。缓存仍显示原始 MC0 下限，需结合 mc_rewritten、ret 和 post 的 mc0_idle_writes 计数判断。当次退出后标记缓存待恢复，下一次正常 flush 使用原投票。提交失败会锁止自动撤票。CN0、SH0、SN0 保护继续开启。

### DDR 统计刷新对照

同次启动的拔线窗口前后，在清醒状态和已授权的 debugfs 环境中各运行一次 [capture_ddr_sync.sh](scripts/capture_ddr_sync.sh)。可通过标准输入传给设备端 sh。脚本依次读取 vermeer_sleep、ddr_stats、vermeer_sleep。中间一次读取通过 ACK 驱动请求 AOP 执行 DDR freqsync，可能改变统计更新时间。不要在 noirq 或挂起窗口中轮询。

先确认 ddr_stats rc=0，再比较两次刷新后的同频率、同 CP、同 LPM 模式计数和时长。若频率项增长而低功耗项持续为零，只能确认频率表有更新。若只有刷新后才增长，单独读取原始表可能低估驻留。AOSD、CXSD 另按 K70AOSS 配对，DDR freqsync 不保证刷新这两项。失败时保留返回值和两侧原始快照。

### SH0、SN0 和电源域

调试版在 prepare_late 保存最近一次聚合与投票，恢复时输出。SH0 对应 qns_llcc，SN0 对应 qns_gemnoc_sf。两步更新各自有计数，读取跨更新时应重复核对。

- `K70Fabric` 的 updates 或 votes 为 0 表示缺少相应样本。initial 和 init_bw 分别表示注册时聚合与初始带宽。clients 只统计已启用、有非零带宽、tag 为 0 或包含 SLEEP 的路径请求。x、y 是加下限前的 BCM 票值。floor=1 表示该次加了保护下限。
- `K70Client` 按聚合顺序列出前四条请求的设备名、tag、平均与峰值带宽（kB/s）。同一设备可有多条路径。名称最多保留 47 字节，clients 大于 4 时列表不完整。
- 按 seq 配对 `K70ARC`、`K70TCS`、`K70MC0`。CX、MX、EBI 的 addr、seen 分别表示解析到地址和单项缓存命中。两者有效时再看 sleep、wake。valid=0 包括两值相同或存在未初始化值。这里无法观察其他处理器的票或推定物理电源状态。

### 统计全零与熄屏延迟

在同次启动中分别保存两份 capture_ddr_sync.sh 输出。运行 `python3 vendor/xiaomi/vermeer/scripts/compare_ddr_sync.py before.sync after.sync`。对照刷新后的频率、LPM、AOSD、CXSD、DDR 增量。ddr_unknown 对类型 2 另列 name、raw4、raw8，按索引显示刷新后的原始字变化，不推定单位或累加。elapsed_minus_freq_s 还会受刷新时间差、未解码表项和固件记账方式影响，不能算作深睡。

运行 `python3 vendor/xiaomi/vermeer/scripts/screen_delay.py < dmesg.txt`。K70Time 使用开机经过时间（毫秒，含休眠）。usb_online 来自电池驱动已有采样，可能晚于物理拔线。screen=0 包括面板进入低功耗显示。attempt 表示内核收到 s2idle 请求，成功与否另查 suspend_stats。zeros 为上次屏幕变化或挂起尝试后、熄屏期间内核唤醒源归零的次数。first_ws、last_ws 是对应释放事件的名称。归零只代表瞬时状态，不代表一直没有新锁。未捕获归零也可能是熄屏时已经无锁。若归零后很久才尝试，继续对照 Android 电源服务和应用唤醒锁时间线。

## v10 时钟对照与恢复诊断

仅调试版提供 `/sys/module/pcie_qcom_vermeer/parameters/keep_clocks`，常规构建默认 N。只在系统 Fast WoW 时生效，在 prepare 锁存。与 enable_first 同开会返回 -EINVAL。对照组保持 N，实验组设 Y，普通 M3 关闭，两组保持相同 L1SS、蓝牙和跟踪条件。Y 保留 RC AUX、PHY AUX、RCHNG、PIPE 的本地时钟引用，仍执行 ENABLE、SLEEP、WAKE、DISABLE。恢复或 SLEEP 失败回滚不会重复增加引用。保留投票可能改变功耗或阻止深睡。根据 KiwiFast clocks retained/dropped 和实际休眠时间判定是否可比。

KiwiPHY 在 enabled、wake、reclaim 记录时钟框架计数，包含设备提供的 ref、cfg_ahb 和 PIPE。检查 WCN 的可选 XO 和 GPIO 时，对照设备树及 tracefs 的 `clk:clk_enable`、`clk:clk_disable` 和 `gpio:gpio_value`。缺少可选资源不代表外部 XO 已关。两类日志都不能测量物理时钟。KiwiRestore 仍需与 LPASS 回执、LNKSTA 和 LTSSM 对照。

KiwiLink gate 指示 CNSS 拒绝阶段，stage 指示 RC0 退出位置。PRE_DETECT_QUIET 仅在同一控制器已阻断配置、LTSSM 启用、DLLLA 与 LT 均为零且连续五次保持该状态时允许进入 PERST。采样间隔 20 ms，混入其他状态即退出。本地隔离后仍需重新验证端点 D0、BME、未完成事务和 BAR。任何失败都不得凭 usage_count 清映射或手动放行 DMA。

KiwiRefs 对齐 prepare、finish、hif-stop、hif-forbid、hif-close、drained、isolate 和 mhi-off。CNSS 包装函数的 id 0 为 CNSS、1 为 MHI；pending 是待完成发送数。isolate 包含本次 get_if_active 临时引用。HIF 退出时 get_noresume 和 forbid 可能增加计数。各计数非原子快照，不能直接相减作为泄漏量。若 PERST 前退出，MHI 队列可能仍持有引用。

在独立跟踪实例中同时启用 `vermeer:vermeer_posix_alarm`、alarmtimer、RTC 和对应 IRQ，保留 record-tgid。decode_kiwi_pm.py 在 posix_alarms 中列出 create 和 arm。用 TGID、timer ID、时钟和到期时间关联同一线程的 alarmtimer_start，再核对 suspend、fired 和 RTC IRQ。notify=0 或只有 arm 记录不足以认定唤醒来源。进程可重用 ID，跟踪开始前已创建的闹钟可能只有 arm。蓝牙进程的 POSIX 闹钟和 system_server 的 timerfd 应分别分析。

### 对齐电话锁和 WLAN 唤醒

Vermeer Kiwi 在 `action_on_page_fault=0` 时不额外订阅 WoW 事件 48。配置为重启 WLAN 或通知应用时仍按高位掩码第 16 位订阅。固件主动上报的事件继续处理。

固件报告的 `PF (58)` 对应 `WOW_REASON_PAGE_FAULT`，与报文过滤命中不同。`BPF_ALLOW (39)` 表示过滤程序放行，需结合 K70Wake 判断报文类型。`BEACON_RECV (26)` 表示收到信标。WMA 在收到事件时保存挂起类型，恢复后打印最近一次记录。多次事件可能合并，不能用打印次数推算 AOSD 频率。区分系统挂起和运行期挂起时同时核对 K70PM 边界及 HIF 唤醒中断。

在 Kiwi 调试版的 FAST_PM 或模式 1 中，固件随系统挂起的 BPF_ALLOW 提供有效以太网头时，内核限速记录 K70Wake。svc 只列 TCP/UDP 源端口 53、80、443、1900、5353、8080、14000，其他或无法解析为 0。icmp6 为直连 IPv6 Next Header 58 后的首字节，缺失为 -1。分片 IPv4 不取端口，IPv6 不追踪扩展头。缺报或限速时保留未知。

对同一次启动、不跨整天的测试，在接回后尽快保存内核时间窗、dumpsys connmetrics 的 WakeupEvent 行、pm list packages -U 及同窗 logcat -b all -v time 的电话请求、应答和 PowerManagerService 锁记录。只在受限目录处理，禁止提交原始文件。保留内核的 PM 进出、K70FastMC、K70Wake 和 WLAN triggered wakeup 行。主机运行

```sh
python3 vendor/xiaomi/vermeer/scripts/wake_sources.py window network packages telephony --offset-minutes 480 --window-ms 500
```

用本地时间相对 Kiwi UTC 的分钟差。只匹配带 K70FastMC 的系统挂起窗口。single 是一个候选，multiple 表示同窗多条，overlap 表示同一事件可匹配多轮，none 表示无候选。UID -1 未归属，系统 UID 和共享 UID 不能唯一指向应用。connmetrics 可能延迟或丢失，时间近似不能证明触发顺序。应答按 serial 配对，锁按实例分别计算首次和最后一次申请至释放的间隔。日志截断会低估持锁时长。

### 核对最终写入和 RA 限速

调试版按 K70TCS 的 seq 对齐 K70Vote。每个 BCM 分睡眠和唤醒两组，分别输出最后写入的命令字、该组写入次数 n 和 TCS 编号及槽号 at。n 为零表示没有写入，不能把它当成零票。dirty=0 时复用上次编程，ret 非零时可能只有部分命令。记录来自 APPS 控制器写入点，不能直接代表 AOP 执行结果或其他主设备的票。与 K70Fabric、K70CN0、K70ARC 和 AOSS 计数一起检查。

Kiwi 调试模式 1 的 vermeer_ra_priority 默认开启。STA 开启 RA 过滤时允许固件限速与 APF 并存，沿用配置的间隔。K70RA 记录请求返回值。参数变化在下次配置 WoW 模式时生效。验证路由通告、IPv6 续租、漫游和消息推送，不能仅靠命令返回成功判定节电。

在同次启动的基线和接回时，分别将已授权的 /proc/net/tcp 与 tcp6 内容通过管道送到以下命令。只保存已连接 TCP 的地址族、远端服务号和 UID。

```sh
PYTHONPATH=vendor/xiaomi/vermeer/scripts python3 -c 'import sys,wake_sources; [print(*x) for x in sorted(set(wake_sources.tcp_inventory(sys.stdin)))]'
```

给 wake_sources.py 附加 --sockets before.sockets after.sockets。没有时间匹配时，socket-only 列出同地址族和远端服务的候选，尤其 443 可能对应多个应用。该提示不改变 none 分类。

### 对照 TCS 编程、子系统驻留与 TCP 唤醒

按 seq 对齐 K70Order 和 K70TCS。CN、SH、SN、MC 分别给出最后一次 sleep/wake 写入的序号，按 APPS 写入顺序从 1 计数，0 表示未见。writes 和 sleep 是总命令数和休眠命令数。other_nonzero 统计四路以外数据字非零的休眠写入次数，其中可能只有控制位。rewrite 仅指 MC0 合成票改写。dirty=0 复用整组记录。

在仓库根执行 `python3 vendor/xiaomi/vermeer/scripts/sleep_overlap.py < window`。保留 PM 进出、K70PM 和 K70TCS 完整行。工具对每个成功 flush 的完整窗口，以 19.2 MHz 计时器计算时长，扣除 APSS、modem、ADSP 和 CDSP 各自未驻留时间之和及每路 2 毫秒估算余量。结果依赖 SMEM 更新及时且时钟一致，不能当作 AOSS 驻留或精确同步测量。缺项、回退、异常增量会跳过，核对覆盖轮数。

K70Wake 的 flags 为 TCP 标志字节十进制值，payload 为 IP 长度推算的 TCP 数据字节数，无法解析为 -1。wake_sources.py 区分 data、ack-only 和 control。无数据 ACK 也可能更新窗口或确认发送，不能直接判为冗余。保持 APF、RA 限速及消息投递路径，运行期挂起不采集额外包头。

### 核对四路以外的 APPS 命令和 QQ 闹钟

保留单次启动、单个测试窗口内的 K70TCS、K70Order、K70Extra 和 K70ExtraOverflow 行。运行 `python3 vendor/xiaomi/vermeer/scripts/rpmh_extra.py < window`。按 seq 和 order 与主表合并，at 为 TCS/槽位。extra_total 计入四路以外的零值 sleep 命令。没有该字段的旧日志用 other_nonzero 核对。CMD-DB 精确查找失败时 name 为地址十六进制，保留 addr 排查。matches 为 0 或大于 1 时不配对。缓存复用标记 reuse。每组最多保存 12 条其他 sleep 和 12 条其他 wake。超限、写入失败、计数不符时标记 incomplete，不能据此判断阻塞。

BCM 的 commit 表示提交边界。仅有 bit 30 的 0x40000000 没有有效带宽，valid 为 1 时再检查 X/Y。ARC、VRM 和未知类型只看原始字。序号仅覆盖 APPS 的 sleep/wake 缓冲编程，不包含其他主设备和 AOP 的执行时序。

从本轮 `dumpsys batterystats --history` 选取包含日期、时间、同 UID 的 MSF 闹钟、临时白名单、锁事件以及重置边界的时间窗，运行 `python3 vendor/xiaomi/vermeer/scripts/msf_locks.py < battery`。工具按 UID 和标签配对，列出持锁时间、获取锁前一秒内最近的 MSF 唤醒闹钟间隔和白名单结束后的持锁时长。只在私有目录保留原始历史。与测试前后 dumpsys alarm、dumpsys power 的 MSF 记录和 K70Wake 对照。历史记录可能合并或丢失锁事件，不能据此判定应用内部使用的超时参数。

### DDR 投票快照

在 Vermeer 调试版上用已有授权单次读取 `cat /sys/kernel/debug/qcom_stats/drvs_ddr_votes`，在同次启动的拔线窗口前后分别保存标准输出为 before.votes 和 after.votes。只在清醒时采样。0400 文件每次完整读取通过 QMP 请求 AOP 更新投票快照，不设置频率，不修改投票。缺少 QMP 时不创建文件，表头异常、请求失败或布局变化时丢弃样本。保留原有 vermeer_sleep 和 freqsync 的独立采集流程。

运行 `python3 vendor/xiaomi/vermeer/scripts/ddr_votes.py before.votes after.votes`。先核对启动标识。工具检查计数器递增、表偏移和 20 个槽位，按原字比较。槽位表起点是 DDR 偏移加 8 加模式数乘 16。19 项时为 0x1f0，末槽在 0x23c。raw 保留全部位，high14 和 low14 分别为位 27 至 14 和位 13 至 0。两个特殊值只标 sentinel。尚未验证槽位归属和单位。清醒快照不能证明挂起期间谁阻止了 DDR 低功耗。

### 对照电源服务与电话日志

若电池历史漏记 MSF 锁，可用 `python3 vendor/xiaomi/vermeer/scripts/msf_locks.py --power after.msf < battery.window`。after.msf 取自同次启动的 dumpsys power，包含 QQ 的 ACQ 和 REL 行。选择时间递增、无重置的同一年电池历史窗口，覆盖完整锁周期。此模式仅用电源历史配对窗口内的锁，用电池历史关联闹钟和临时白名单。分别查看 kernel、Alarm 和 MsgPush。

wake_sources.py 的 QCRIL 输出中，held_s 从首次可见申请起算，last_s 从最后可见申请起算。pending_at_release 是释放时输入日志中尚未配对应答的请求数。since_response_ms 表示最后一次申请后可见的最近配对应答到释放的间隔。请求按日志窗口统计，无法直接对应锁对象或服务内部计数。结合电源历史检查截断，不能仅凭接近 60 秒就确认超时分支。

### 挂起与恢复的 DDR 投票

仅 Vermeer 调试版且内建 QCOM_STATS、映射和 QMP 可用时启用。在同次启动、完整拔线窗口中保留 PM 入口和出口、K70DRV、K70FastMC、K70PM、Abort、KiwiFast、KiwiReject、K70Wake 和 WLAN triggered wakeup。采集时勿过滤掉 PM 边界。在仓库根运行以下命令，原始输入仅保存在私有目录。

```sh
s=vendor/xiaomi/vermeer/scripts
python3 "$s/suspend_votes.py" < window
python3 "$s/qcril_locks.py" after.telephony after.power
python3 "$s/msf_locks.py" --power after.msf --kernel window < battery.window
```

K70DRV 的 late 与 early 通过独立 seq 配对。late 行的 passive=1 表示本轮挂起前没有发起 QMP 查询。只在 early 阶段且累计睡眠时间增加时读取投票。无增量时显示 `skipped=no_sleep`，脚本输出 `early=skipped_no_sleep`。words 包含 20 个连续的八位十六进制原字，从 DRV 0 到 19。脚本固定显示 2、5、8 和其他非零项。括号中为 high14 和 low14，特殊值单列。counter 和 ticks 以 19.2 MHz 计，分别表示读取结束时刻和查询用时。旧日志中双快照的 interval_ticks 包含挂起与恢复开销。handoff 只表示本轮有 MC0 交接和 idle 标记。结合 APSS、AOSS、DDR 计数和唤醒原因判断实际驻留。失败回滚、缺行、偏移变化和查询错误不能用于推断睡眠投票。设备在进入 late 前拒绝挂起时可完全没有快照。不要把槽位编号直接映射到某个 RSC 的局部 drv-id。

KiwiFast 的 host_err 是转成 -EAGAIN 前的错误码。gate 区分 disable_pc 和 validate，KiwiReject 记录限速后的拒绝阶段和原始返回值。对照同一轮的 prepare、suspend、finish 及 Abort，避免把未到达总线的失败计入 M3。

after.telephony 使用同次启动的带日期 logcat -v time，保留 invokeOemRilRequestRaw 与 oemHookRawResponse 的序号、槽位、长度和错误码。after.power 使用 dumpsys power 中 QcrilOemhookMsgTunnel 的 ACQ 和 REL 行。选择同年、无时钟跳变的单次启动窗口。脚本输出至少一秒的可配对锁、重叠申请与未配对应答的请求。pending_at_release 按日志全局计算，指向候选请求，无法证明基带丢包或服务内部计数。序号会复用，不要固定筛选 1109。

MSF 的 --kernel 使用同一短时间窗，默认 UTC+8，可用 --offset-minutes 调整。仅将锁前 500 毫秒内同一轮能唯一匹配数据头的 TCP 单播系统唤醒列为候选。归属还需与连接事件和套接字快照交叉验证。

### MC0 峰值来源与换算

在调试版保留连续单次启动的内核窗口，沿用上节命令。增加 K70MCSource、K70MCScale、K70RSC、K70Vote 和 K70TCS。通过 PM 入口和出口划分轮次。K70DRV 的 seq 与 TCS 的 seq 各自递增。不要直接按序号相等关联。wake_match 和 sleep_match 的单个字符表示 early，旧日志的两个字符依次表示 late 和 early，Y 表示屏蔽 COMMIT 和保留位后 VALID、X、Y 均匹配。回滚中也可采到快照，需另看 APSS 驻留。

K70RSC 提供控制器设备名、局部 DRV 编号和 MC0 地址。与设备树的 apps_rsc 和 hlos 连接一起核对。K70MCSource 给出最近一次 EBI 聚合时包含 WAKE 的最大峰值请求，tag=0 包括所有常规桶，tag=3 包括 AMC 和 WAKE。ties 为并列最大请求数，初始带宽、并列、无票或更新未提交时不能唯一归属。K70MCScale 在保底处理前记录 AMC、WAKE、睡眠的 X/Y 和换算参数。按下式复核峰值，每次除法向下取整，正数小于除数时保留 1。

```text
aggregate_peak = bcm_div(peak * width, bus)
wake_y = bcm_div(aggregate_peak * scale, unit)
```

总线通道数参与平均带宽 X 的换算。峰值 Y 仅除以单通道总线宽度。consistent=1 表示关联的编号、两端样本、有效唤醒命令、峰值来源和换算结果一致。仍需查看设备名和对应 OPP 表。若出现 24091000.pmu 和峰值 2086000，可与 LLCC BWMON 最低档对照。该诊断无法直接测量睡眠期间的总线频率。

### 电话与 QQ 关联回放

同一次启动尽早保存电话日志，避免环形缓冲区覆盖。除原有请求与应答元数据，保留 QcrilOemhookMsgTunnel 的 oemHookRawRequest remote error serial、WAKE_LOCK_TIMEOUT 和 at TIMEOUT, reset! 标记。不要保存 OEM 报文正文。qcril_locks.py 还检查同槽一秒内连续 20、62、38、36、20 字节请求，跟踪末笔直到日志结束。no_response_in_log 只说明本段未配对。超时标记依赖系统 APK 的调试日志开关，未输出时不能判定没有发生超时。

```sh
python3 vendor/xiaomi/vermeer/scripts/msf_locks.py --power after.msf --kernel window \
    --network after.network --packages after.packages < battery.window
```

after.network 取同窗口的 connmetrics WakeupEvent，after.packages 取同次启动的 pm list packages -U。对照 TCP 唤醒前后 500 毫秒的协议、端口、地址族和 UID。qq_single 表示一个匹配事件，qq_multiple 表示多个事件均指向 QQ 独占的 UID。共享 UID、重叠窗口或其他应用标为 ambiguous_or_other。none 表示缺少匹配，不能根据端口推断应用。连接事件关联也不能单独证明应用因该包持锁。

## s2idle 电源域与收包关联

保留完整的 PM 入口和出口，用 suspend_votes.py 回放。K70Boundary 在 QMP 查询前读取 AOSS 的计数和累计 ticks。K70Domain 按 enabled、corner、active_corner、子域计数列出 CX、CX_AO 和启用中的其他域。full=1 表示缓冲区已满。late 和 early 包括回滚路径，不能据此证明驻留。按同一轮的 K70ARC、K70Fabric、K70CN0、K70Vote 和 K70Extra 区分软件请求、下限与实际命令。

KiwiFast 的 noirq=m3_idle 表示 M3 复查未通过，noirq=host 表示主机回调返回错误。KiwiRX 的 thread 是接收队列索引，queued 来自拒绝判断使用的同一次读数。限速可能导致缺行。

调试版在恢复早期开放一秒的 TCP 8080 和 443 观察窗口，每轮最多八条 K70TCP，其中 443 最多四条。记录套接字 UID、标志、负载长度、服务端口、DRV 轮次和启动后毫秒数，不记录通信正文和地址。msf_locks.py 使用 --kernel 和 --packages 按同一轮的端口、标志、长度匹配，不输出 UID。共享 UID、合并收包、日志缺失和相同长度的其他连接都会影响归属判断。QCRIL 报告的 pending20 为槽位和序号，age_ms 从请求算到释放。request_delta_from_60s_ms 是末次请求至释放的间隔减去 60000 毫秒，不能替代超时回调证据。

K70Links 分别读取 CX、CX_AO、MMCX 及对应 AO 域的直接子域和设备。refs 来自 sd_count，on 为瞬时状态，rpm 和 use 分别为设备的 runtime_status 枚举值与 usage_count。逐域尝试加锁，unavailable 表示跳过，full=1 表示可能截断。子域状态与父域计数没有原子一致性保证。

K70ARCSource 按 K70TCS 序号列出最后一次缓存写入设备与累计更新次数。active=1 表示活动请求覆盖了 wake 值。pair 的 absent、partial、equal、transition 分别表示未命中、未初始化完整、两值相等和两值不同。slots 是已记录的睡眠和唤醒命令数。复用、失败和溢出分别核对 dirty、ret 和 overflow。设备名最多显示 23 字节。驱动缓存和 APPS 命令都不能证明物理电压。

suspend_votes.py 对 20 个槽比较有效 MC0 命令的 VALID、X 和 Y 字段，保留所有变化及稳定非零的非哨兵字。候选可能重名，不能只凭数值给远端 DRV 命名。subsystem 取同次 PM 入口和出口，时间范围比 late/early 略长。

qcril_locks.py 的 object 行需要 PowerManagerService 带 lock 编号的申请和释放日志。nearby_slots 是末次申请前 10 毫秒出现的请求槽位，outstanding20 汇总释放时仍缺回复的 20 字节请求。delta60_ms 从同一对象末次申请计算。若电池历史跨启动且无法截取本轮，用同一次启动的 power 记录回放持锁，放弃闹钟和临时白名单关联。

```sh
python3 "$s/msf_locks.py" --power after.msf --kernel window --packages after.packages </dev/null
```

### 显示电源域和唤醒时序

调试版在 s2idle 的同步路径输出 K70SyncPD。check 给出关断判断前的子域引用、已挂起设备数、总设备数与常开标志，reject 包含回调错误，off 表示软件状态已更新，resume 表示恢复检查入口。K70MDSS 记录显示设备 noirq 回调返回值及唤醒路径。缺行时检查本轮是否提前中止或绕过该回调。

K70GDSC 复用 mdss_gdsc 原有 CFG_GDSCR 读取。确认关断需 target=off、ret=0、up=0、down=1。读取失败、两位同时置位或没有轮询时不能断言硬件已关断。down_then_up 仅表明看到关断后又看到上电，不能确定关断持续时间。suspend_votes.py 在同轮报告 drv2_boundary 与 DDR 计数、驻留增量和中止标记，两个边界之间没有轮询 DRV。

保留 KiwiRX0 至 KiwiRX5 和 KiwiRXNext，按线程号与 pending_ns 配对。enq_ns 和 deq_ns 是对应线程最近一次入队批次与成功出队的观察时间。next_dequeue_us 是采样到后续出队的间隔，不等于单个包的排队时间。并发、清队列、重复采样或限速都可能影响配对。

K70Wake 和 K70TCP 用同一启动时钟。msf_locks.py 对带时间的记录只接受同轮、同端口、标志和负载长度匹配且相差 0 至 1000 毫秒的收包。preceding_qq_tcp 记录持锁前 15 秒内最近一次 QQ 候选，candidates_15s 为候选数。时间相邻不能证明触发关系。

qcril_locks.py 读取同次启动的电话元数据和锁记录。保留 onHookSend 的 msg_id、phoneId、请求长度、序号、响应和超时标记，勿保存报文正文。request20 追踪所有 20 字节请求，序号可随启动改变。nearby_msg_id 要求同卡槽前 10 毫秒仅一条候选。prior_deadline_delta_ms 等于当前事件距同对象上次申请的间隔减去 60000 毫秒。负值仅表示在假定截止点之前，timeout_marker 表示存在服务日志，不能单凭时间推算内部定时器动作。

### RPMh 命令槽与唤醒归属

调试版在 APPS 控制器刷新成功时及恢复后读取四组 BCM 的睡眠和唤醒槽，K70Slot 用 K70TCS 序号配对。wake=0 表示睡眠命令。两次地址、数据、使能与软件记录一致时，suspend_votes.py 才检查 CMD_STATUS 的 bit 8 和 bit 16。issue_edge 和 completion_edge 表示对应位从 0 变为 1。复用的旧位、被改写的槽、恢复时已清零的状态均不能证明本轮命令是否执行，也不能代表整个驻留期间的 DRV 2 票值。

K70Boundary 记录同一 AOSS 计数快照的进入、退出和当前计时器值。对照 K70XO 和 K70ARCSource 观察软件请求。Vermeer 的 qcom,rpmh-stats 布局没有附加 client_votes，不能从相邻内存推断 AOSS 限制来源。

K70Timer 在 s2idle 期间限速记录 timerfd 触发时的创建进程、设置进程、设置者 UID 和 cookie。K70Alarm 报告本轮最早的闹钟与距触发的微秒数。source=timerfd 时按 cookie 对照，其他来源保留未知。setter 是进程号，重设和日志丢失可能影响匹配。系统服务代应用设置定时器时需进一步对照框架闹钟历史。K70Touch 标记 IRQ、输入同步、锁存手势和按键，不记录坐标。事件编号按本次启动核实。K70LinkFail 仅解码 PCIe 交接已有读数，-1 表示读数不可用。

同一次启动且电话日志有连续重叠时使用下列命令。near_60s_tail 表示五连末笔仍未应答时，存在距末次申请约 60 秒的锁释放。锁与请求的关系仍需服务日志确认。msf_locks.py 单列 unconfirmed_mode 收包，排除在 QQ 持锁前的系统唤醒候选之外。

```sh
python3 "$s/qcril_locks.py" --before base.telephony after.telephony after.power
python3 "$s/suspend_votes.py" <window
```

### 睡眠退出与 DDR 数据核对

K70TCSClock 在同次 machine_suspend 内核对 entry、flush、exit 与恢复后 post，计数频率为 19.2 MHz。paired=0 表示缺少匹配刷新或退出边界。K70SlotExit 在退出时读回，按 seq、BCM、wake 与 K70Slot 对照。new_at_exit 和 new_after_exit 屏蔽其他位后分别给出两个区间的新增发出位和完成位。退出前清零、状态复用或硬件未实现该状态位时都可能始终读零，不能据此判定执行失败。回滚路径也可能有样本。

K70DDRTable 在 late 与 early 被动核对 MSG RAM 的目录、表头与范围。stable 只校验目录与表长，不能证明所有字段原子更新。lpm 与 freq 为对应类型的计数及原始 ticks 总和，类型 2 不计入。零增量不能排除固件只在显式同步后更新。

KiwiInitial 的 set 和 clear 是标志更新后的限速记录。noirq 的 begin、check 和 ns 分别在主机回调入口、HIF 返回后与目标检查后采集。按启动时钟比较最近标记与检查窗口，缺失标记或不同 CPU 的并发会限制归因。RX 采样可能漏掉入队和采样之间已取走的项。

熄屏前后各取一次同次启动的 ps -A -o PID,UID,NAME，保留熄屏前 dumpsys alarm 的唤醒闹钟行。输入内核日志限定为本轮，确认 event4 对应 Goodix 后再解释输入事件。

```sh
python3 "$s/vermeer_wakes.py" window base.ps after.ps --alarms base.alarmmeta
python3 "$s/suspend_votes.py" <window
```

vermeer_wakes.py 比较两次进程名与 UID。deadline_candidate 只在 system_server 目标时刻与预采集的唤醒闹钟相差不超过 5 毫秒时列候选。后续新建、取消或批处理均会影响匹配。clock=1 的单调时钟不计睡眠，observed_gap_ms 是启动时钟上的可见间隔。K70Timer 的 arm、armed_ms、delay_ms、interval_ms 给出最近成功设置序号、设置时刻、首次剩余时间和周期。QQ 的 qq_to_release_ms 从最近的匹配收包候选对应的唤醒算至释放，不等同于持锁时间。QCRIL 的 first_delta_ms 和 last_delta_ms 分别以同一锁对象在 20 字节请求待应答期间的首次与末次可见申请为基准。两种推算均不等同于服务内部回调证据。
