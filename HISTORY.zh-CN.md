# Vermeer 内核变更历史

[当前构建与安装指南](README.zh-CN.md) · [AI 查阅与维护规则](AGENTS.md) · [板级说明](vendor/xiaomi/vermeer/README.zh-CN.md)

这里按 Git 历史从新到旧索引修改过根目录中文指南的提交。日期取自提交作者。排查时先搜索错误原文或组件名，再用提交号查看当时的文档和实现。旧命令、默认值和实机结果只适用于相应版本。

```bash
# 查找文档变动、对照源码、追踪后续修改
git log --oneline -- README.zh-CN.md
git show 76a84d001e2a -- README.zh-CN.md
git show 76a84d001e2a -- vendor/xiaomi/vermeer/recovery/
git log -G 'system_ext|boot-hal' -p -- vendor/xiaomi/vermeer/recovery/
```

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

## 尚未提交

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
