# Vermeer 构建和离线诊断脚本

[ACK android17-6.18-lts @ 9a2b741e3933](https://android.googlesource.com/kernel/common/+/9a2b741e393318774a1b39b2dbc293e0415e9219) · [AGENTS.md](../../../../AGENTS.md)

在仓库根运行 `make -f build.mk check-vermeer`。check_tree.py 离线核对固定树、祖先关系和公共路径。另用 check-board-off.sh 对应的 Make 目标检查关闭板级配置后的引用。

[设备入口](../../../../build.mk) · [模块与镜像](../README.zh-CN.md) · [原生工具](native/README.md) · [休眠诊断](../kiwi-fast-pm.zh-CN.md)

从仓库根目录运行。构建规则通过本目录的稳定路径调用脚本。单元测试与入口同目录，`make -f build.mk check-vermeer` 运行测试和板级检查。

| 任务 | 入口 |
| --- | --- |
| 合并配置、核对生效值与 ACK 基线 | [config.py](config.py)、[check_tree.py](check_tree.py) |
| 构建覆盖层、比对模块 | [overlay.py](overlay.py)、[verify_modules.py](verify_modules.py) |
| 准备 Recovery 包 | [anykernel.py](anykernel.py)、[原生修补器](native/patch_boot.c) |
| 关闭板级配置抽样编译 | [check_board_off.sh](check_board_off.sh) |
| Vulkan 和 OpenCL | [GPU 探测和回归](#gpu-探测和回归)、[交叉编译](build_gpu_probe.py) |
| F2FS 压缩离线演练 | [f2fs_compression.py](f2fs_compression.py)、[保护测试](test_f2fs_compression.py) |

## GPU 探测和回归

[独立探针](native/gpu_probe.c) 使用 Android 64 位 Vulkan 加载器和 `/vendor/lib64/libOpenCL.so`。它不进入覆盖层。主机准备 ACK Clang、GCC 和 Khronos 头文件（Ubuntu 的 `libvulkan-dev`、`opencl-c-headers`）。非系统安装时把 `GPU_HEADERS` 指向包含 `vulkan/`、`vk_video/` 和 `CL/` 的目录。

```bash
scripts=vendor/xiaomi/vermeer/scripts
export PATH="$HOME/toolchains/clang-r596125/bin:$PATH"
export GPU_HEADERS="${GPU_HEADERS:-/usr/include}"
python3 "$scripts/build_gpu_probe.py" --headers "$GPU_HEADERS" out/gpu-probe/gpu_probe
python3 -m unittest discover -v -s "$scripts" -p test_gpu_probe.py
sha256sum out/gpu-probe/gpu_probe
```

`check-vermeer` 自动发现[主机回归测试](test_gpu_probe.py)。未设置 `GPU_HEADERS` 且系统缺少头文件时跳过本组测试。显式指定了错误目录时会报错。测试使用模拟 Vulkan、模拟 OpenCL 和主机编译的相机适配库，不连接设备。

**实机复测需要目标设备和临时上传授权。** 先核对 ROM、槽位和内核，使用新的临时目录。以下命令在主机 Bash 中执行，`ANDROID_SERIAL` 指向本次获授权的调试机。

```bash
adb -s "${ANDROID_SERIAL:?}" shell 'uname -r; getprop ro.boot.slot_suffix; getprop ro.vendor.build.version.incremental; getprop ro.hardware.vulkan'
adb -s "$ANDROID_SERIAL" shell 'sha256sum /vendor/lib64/libOpenCL.so /vendor/lib64/hw/vulkan.freedreno.so'
adb -s "$ANDROID_SERIAL" shell dumpsys SurfaceFlinger | grep -E 'RE Vulkan|Vulkan protected device initialized'
(
    set -eu
    dir=$(adb -s "$ANDROID_SERIAL" shell mktemp -d /data/local/tmp/vermeer-gpu.XXXXXXXX)
    [[ $dir =~ ^/data/local/tmp/vermeer-gpu\.[[:alnum:]]{8}$ ]]
    trap 'adb -s "$ANDROID_SERIAL" shell "rm -f $dir/gpu_probe && rmdir $dir"' EXIT
    adb -s "$ANDROID_SERIAL" push out/gpu-probe/gpu_probe "$dir/gpu_probe"
    adb -s "$ANDROID_SERIAL" shell "chmod 700 $dir/gpu_probe && sha256sum $dir/gpu_probe && $dir/gpu_probe"
)
```

- OpenCL 按平台遍历 GPU。未装 clvk 且无 KGSL 的普通调用预期 `rc=-1001 nplat=0`。应用声明依赖 `libSNPE.so:libOpenCL.so` 不能证明已调用 GPU。出现 GPU 后，探针编译两段 OpenCL C 程序，逐项核对 16 个无符号整数和 65,536 个 FP32 乘加结果。两行 `openclKernel=passed` 表示计算回读通过，仍需单独验证应用命名空间和实际模型。库加载失败、编译失败和空跑回读不符会分别报错。
- Vulkan 逐设备输出 `shaderFloat64` 、光线查询、光线追踪管线和网格着色器特性、视频解码队列族数及设备扩展的枚举结果。完整枚举后，扩展名称后的 `=0` 表示该设备没有公布对应扩展。枚举不完整时不输出扩展结论。扩展存在本身不能证明特定工作负载可用。
- [受保护内存](https://docs.vulkan.org/guide/latest/protected.html) 从 Vulkan 1.1 起通过核心特性 `protectedMemory` 查询。不要按 `VK_EXT_protected_memory` 名称判定。只有该特性、同一队列族的图形和保护能力、受保护内存类型齐全时才创建受保护队列。`protectedDevice=created` 表示当前进程已创建设备并取到队列，未分配受保护图像或验证端到端显示。与同次启动的 SurfaceFlinger 初始化状态分别记录。
- 默认模式下探针退出码 0 表示查询完成且已尝试的操作通过。零平台、无 GPU 和 `protectedDevice=skipped` 也可返回 0。回归时按字段对比相同 ROM、库摘要及调用环境。退出码 1 表示查询、加载、创建或计算校验失败。

**验证候选后端。** 在获得临时上传授权后，如需测试[候选 clvk](../README.zh-CN.md#可选的-clvk-后端)，使用上面相同的独立临时目录。在上传探针后同时上传 `OUT_DIR/hal/clvk/` 下的三份共享库，逐一核对主机与设备 SHA-256。在该目录执行 `./gpu_probe --local-opencl --require-opencl`，退出前连同探针一起移除这三份文件。只从可信的私有目录加载候选库。`--local-opencl` 仅加载当前目录的 `./libOpenCL.so`。省略它可对比已安装的系统库。`--require-opencl` 在没有任何 GPU 完成两项回读时也返回 1。

**检查 Vulkan 前置条件。** 用 `./gpu_probe --local-opencl --require-opencl --require-vulkan` 同时检查两条路径。严格模式要求同一块集成 GPU 具备探针列出的七项扩展、FP64、光线查询、光线追踪管线、网格着色器、视频解码队列族，且能创建受保护设备并取得受保护图形队列。缺项或跳过创建会返回 1，OpenCL 仍单独执行。即使打印 `vulkanPrerequisites=present`，仍须实测受保护分配、绘制与显示，核对 SurfaceFlinger 以及各扩展的真实工作负载。不能凭探针退出码自动刷机。

验证自编译 Turnip 的双精度运算时，在[同一 HAL 测试目录](../hal/turnip/README.zh-CN.md#进程内实测)单独执行 `timeout 45 ./hal_fp64`。该程序直接加载本目录驱动，提交[计算着色器](native/gpu_fp64.comp)并逐项比较结果。`gpu_probe` 枚举的 `shaderFloat64` 只表明驱动声明了该特性。

### Vulkan 离屏渲染

[渲染探针](native/gpu_render.c) 与 `gpu_probe` 分开编译。主机用 `GPU_HEADERS` 指定 Vulkan 头文件。可选的 `--uapi` 指向同一轮 arm64 内核导出的头文件，启用独立的安全堆分配和 SID 2 填充测试。

```bash
scripts=vendor/xiaomi/vermeer/scripts
python3 "$scripts/build_gpu_probe.py" --headers "${GPU_HEADERS:-/usr/include}" \
    --render --uapi "${OUT_DIR:?}/usr/include" out/gpu-probe/gpu_render
python3 -m unittest discover -v -s "$scripts" -p test_gpu_protection.py
sha256sum out/gpu-probe/gpu_render
```

按上面的实机步骤在新临时目录上传、验证哈希并清理 `gpu_render`。逐项执行并分别记录退出码。外层用 `timeout 30` 限制单次等待。

- `./gpu_render --control` 在首个 Vulkan 设备上清空 RGBA8 附件并绘制中央色块，提交后将普通图像复制到可见缓冲区，逐像素比较 64×64 的结果。
- `./gpu_render --heap` 仅在 Vermeer 调试机上使用。以默认权限从 `qcom,secure-pixel` 申请和释放 16 KiB，不映射内容。核对导出器及同次内核记录。无权打开时记录失败，保持原权限。
- `./gpu_render --sid2-fill` 需要[单次填充调试模式](../hal/turnip/README.zh-CN.md#用户态请求一次安全填充)及已有的调试权限。它只检查新生成的受保护 dma-buf 的导出器，不读像素。返回失败时不可按 Vulkan 提交成功处理。
- `./gpu_render` 分别分配普通、受保护 GPU 和受保护合成用途的 Android 硬件缓冲区，检查第一份 fd 的导出器。用 Vulkan 查询 AHB 属性并计算兼容内存类型交集。查询报错、交集为空或返回了不兼容的类型都判为失败。独立运行普通渲染对照，再尝试创建受保护设备、图形队列、图像、内存、命令池和渲染通道，以 `VkProtectedSubmitInfo` 提交并等待完成。缺少前提或任一步失败返回 1，禁止回退成普通提交。受保护图像不做 CPU 映射或回读。

导出器名称无法确定 VMID。Android 分配测试与 Vulkan 内部分配测试彼此独立。`protectedRender=submitted` 只表示离屏提交完成，不验证受保护 AHB 导入、像素正确性或上屏。核对 [MSM DRM 与 Turnip 的保护边界](../hal/turnip/README.zh-CN.md)，再分别测试 SurfaceFlinger、相机预览和 GPU 合成。

## F2FS 压缩离线演练

仅供 Linux 主机在隔离目录中验证副本。脚本不会连接手机、挂载文件系统、设置密钥、格式化或回写分区，也不会随内核启动。**生成的文件不能直接刷入 userdata**。手机的 `dm-default-key` 映射与底层分区内容不同，映射层镜像也可能含敏感明文。只用受保护的本地存储，预留至少一份完整镜像的空间。不要上传镜像、密钥或检查日志。

输入必须是未挂载、干净卸载后取得且保持静止的 F2FS 普通文件，可使用合成测试卷。拒绝块设备、符号链接、Android sparse 容器以及无法识别为 F2FS 的密文。仅接受与 OS4.0.2.0.XNKCNXM 对应的单设备 4 KiB 布局和 `0x1499` 特性组合。该组合包括加密、扩展属性、项目配额、配额 inode、verity 和 casefold。其他布局或带超级块校验的卷不适用。

从独立保存的可信备份记录中取得原文件 SHA-256，设为环境变量 `BACKUP_SHA256`。使用受信任的 f2fs-tools 1.16.0，可通过 `--fsck` 指定检查程序。以下命令在仓库根目录运行，示例中的两个文件路径均位于主机。

```bash
tool=vendor/xiaomi/vermeer/scripts/f2fs_compression.py
python3 "$tool" inspect original.img
python3 "$tool" prepare original.img candidate.img --sha256 "${BACKUP_SHA256:?}"
python3 "$tool" verify original.img candidate.img --sha256 "${BACKUP_SHA256:?}"
```

- `inspect` 只检查两份超级块、卷大小、检查点首尾和 CRC。仅接受版本相邻的两个检查点和干净的最新检查点。版本相同、非正常卸载、记录错误或出现未知标志时保守退出。该检查不证明备份可恢复。
- `prepare` 只读打开原件，在输出目录的私有临时目录中复制，核对原始哈希。只在临时副本上运行两次 `fsck.f2fs --dry-run --no-kernel-check`，分别检查改动前后状态。仅在所有检查通过、两处特性从 `0x1499` 变成 `0x3499` 且其余字节完全一致时发布只读文件。目标已存在时失败。异常断电后不要使用残留的 `.f2fs-*` 临时文件。
- `verify` 独立重新比较原件及未挂载的候选副本，并输出候选 SHA-256。实际读写测试要另复制工作副本，正常挂载也可能更新检查点。校验失败就停止，保留原件。不要用自动修复、格式化或只清除压缩位来回退已写入压缩文件的卷。

**实机限制**。演练只核验磁盘字节和文件系统一致性。还需在可恢复的同版测试环境验证 `wrappedkey_v0`、`inlinecrypt`、元数据加密映射、用户解锁前后 DE/CE 文件读写、原厂检查和重启后完整性。真实设备没有经过恢复演练的独立备份时，保持原卷不动。A/B 两槽共用数据。压缩只应用于启用压缩策略后符合条件的文件，先在隔离测试目录验证新文件和重新挂载后的内容。挂载期压缩计数可能在重启后归零，可用 `F2FS_IOC_GET_COMPRESS_BLOCKS` 核对单个文件。不要批量重写旧文件或释放预留块。

## 离线分析一次休眠采集

```bash
scripts=vendor/xiaomi/vermeer/scripts
python3 "$scripts/suspend_residency.py" < kernel.log
python3 "$scripts/decode_kiwi_votes.py" < kernel.log
python3 "$scripts/decode_kiwi_pm.py" trace
python3 "$scripts/decode_kiwi_rtc.py" trace
```

两份输入须来自同一次启动。前两条读取内核日志，后两条读取使用 mono 时钟的 ftrace 文本。先检查丢失事件和不完整窗口，再对齐 IRQ、固件原因和闹钟。计数为零或缺少报文分类时保留未知结论。原始采集留在仓库外，分享前移除设备标识、账号和凭据。

### 重复刷新与固件表变化

用同一轮启动的内核日志运行 `python3 vermeer_edges.py < window`，同时保留 `suspend_votes.py` 的三阶段槽位对照。保留 K70、Kiwi 和 PM 挂起边界行。每次报告最多保留八次刷新，lost 为覆盖数，gap 是相邻可见序号之差减一。done 为零表示没有对应的退出计数器读数。to_exit_ticks 只约束刷新与机器睡眠返回的时间范围，无法单独证明硬件执行。

records_mask 每位对应从 0x48 起的一个 32 位字，rows_mask 每位对应 0xc0 起的一行。两者比较 late 与 early，vote_mask 比较 early 阶段同一次 QMP 调用前后，变化为零也可能是投票值未变。PCIe 以 ticket 关联本地门控采样。RX 按线程和 pending_ns 配对，只在等待覆盖最近一次入队时拆分到运行、出队的间隔。它包含队列和调度开销，不能替代调度器跟踪。

`vermeer_wakes.py` 按 cookie、设置者及到期时间关联挂起闹钟和 timerfd，输出触摸锁存到按键上报间隔。`qcril_locks.py --before base.telephony after.telephony after.power` 需要有重叠的同次启动快照。超时标记只表示同时仍有未见应答的请求。`msf_locks.py` 的 qq_socket_port_match 仅描述 500 毫秒内单一 QQ 候选与 WLAN 唤醒端口相符。

### v33 的主机采集与证据范围

- 每次读取 qcom_stats/ddr 后立即从内核日志保留最后一条 K70FreqSync。把基线同步、挂起窗口和结束同步按顺序交给 `python3 vermeer_rsc.py` 的标准输入，按 start 去重。只比较同次启动的成功同步。行变化掩码对应同步前后，累计差值比较两次同步后读数。全零无法区分统计未发布与没有驻留。RSC 原始状态和命令状态依次对应最后一次刷新、机器睡眠退出和恢复报告。结合 `vermeer_edges.py` 的 source、cpu 和 lost 检查 CPU PM 与 genpd 回调。
- 在启动后尽早将同一次启动的 OEM Hook 服务 `logcat -b all -d -v time` 输出经管道传给 `python3 qcril_identity.py`，只保存输出的编号和时间。不要保存原始消息体。使用 `qcril_locks.py --metadata ids --before base.telephony after.telephony after.power` 分析有重叠的快照。同序号前后 100 毫秒内的显式消息字段、OEM 请求编号和 QOEMHOOK 头部编号分别报告。同一字段冲突标为 ambiguous，缺失标为 unknown。rearm_candidate 表示按最后一次持锁申请计算的候选期限变化，服务内部是否真的重置仍需直接日志证明。
- KiwiRXCheck 保存检查积压时的最后等待和运行时间。KiwiRXBatch 使用同一线程上批结束至出队时的累计调度计数差，rq_ns 依赖调度统计启用，exec_ns 依赖调度器记账时点。批次内可能有多个包，无法直接当作单包调度延迟。用同一 ticket 的 LPASS 返回时间与下一门控时间比较。QQ 的 qq_uid_to_release_ms 要求端口匹配、单一网络 UID 证据及可见持锁时长，表示 WLAN 事件到释放的时间。

## 驱动差异与主机验证

用 `git diff --no-renames --numstat --diff-filter=M ec47b3fc4341 -- drivers` 列出现有驱动差异，另查新增和未跟踪文件。对本轮修改前的提交重复统计，保留已恢复路径。板级关闭检查覆盖公共对象编译和未解析的板级引用，不能确认设备时序。

`test_fast_pm.py` 检查时钟 ID 与 RCG2 类型、GT9916 坐标和 FastRPC 解除映射失败。`test_services.py` 覆盖 DWC3 时钟交接和触控模式恢复。`test_gt9916_wake.py` 检查手势锁存。拆分代码时同步更新主机测试提取的实现，并对比完整构建后的 CRC。

仅做静态检查时，在仓库根运行 `python3 -B vendor/xiaomi/vermeer/scripts/check_tree.py arch/arm64/configs/vermeer/*.config` 和 `bash -n vendor/xiaomi/vermeer/scripts/check_board_off.sh`。前者检查片段、ACK 树和共享路径，后者只检查 shell 语法。完整的 `check-board-off` 会重算配置、检查七个专用选项并编译 CAMSS、RMNET 和 socinfo 等对象。

在本目录执行 `python3 -B -m unittest test_check_tree test_n11_doze.N11DozeTest.test_sensor_wake_transport` 可离线检查基线规则和 ADSP、CDSP、modem 的 DT 唤醒属性。后者依赖 fdtget 和板级 DTB，不验证运行时 IRQ。允许编译时再运行 `test_fast_pm.py` 中的 PDC 镜像和路由测试，提取源为板级 `pdc.h`。关闭板级的对象检查包括 qcom-pdc、rpmhpd 和 qcom_stats。

在本目录运行 `python3 -B -m unittest test_check_tree test_color_prebuilts test_build_menu.BuildMenuTest.test_firmware_and_kasan_cmdline` 可检查共享路径、显示预置文件、面板命令和两种 KASAN 参数下的配置合并。合并测试将 Kbuild 替换为 true，只校验请求参数，包括唯一的 `msm.dpu_use_virtual_planes=1`。实际 Kconfig、DSPP 寄存器与硬件时序需另验。允许编译时，`test_services.py` 从板级 `clk-boot.h` 提取时钟分支判断，`check-board-off` 覆盖 SM8550 TCSR 和 DPU 公共对象。

## 事务与回调故障测试

在仓库根运行以下主机测试，使用生产函数和模拟的寄存器、IRQ、DMA 缓冲区及 DSP 回包。

```bash
(
    cd vendor/xiaomi/vermeer/scripts
    python3 -m unittest test_fast_pm.FastPM.{test_rpmh_control_readback_budget,test_rpmh_reservation_and_late_irq,test_fastrpc_freezer_policy,test_cdsp_transport_reference,test_usb_session_suspend_abort,test_sde_secure_planes}
)
```

这组测试检查槽位等待与迟到中断、冻结标志、发送失败与回包竞争、唤醒 IRQ 错误处理、混合安全域和地址溢出。真实时序、唤醒源和硬件访问需在对应设备上另行验证。

## 可选 IPA 编译检查

在仓库根从完成 config 的调试目录复制配置到独立目录。以下命令只编译内核树内的备用网络路径。保留默认 DDK 配置和镜像。

```sh
export PATH="$HOME/toolchains/clang-r596125/bin:$PATH"
out=out/lts-ipa
mkdir -p "$out"
cp out/lts/.config "$out/ipa.base"
printf 'CONFIG_RMNET=y\nCONFIG_QCOM_IPA=y\n' > "$out/ipa.fragment"
scripts/kconfig/merge_config.sh -m -O "$out" "$out/ipa.base" "$out/ipa.fragment"
make ARCH=arm64 LLVM=1 O="$out" olddefconfig
grep -x CONFIG_RMNET=y "$out/.config" && grep -x CONFIG_QCOM_IPA=y "$out/.config"
make ARCH=arm64 LLVM=1 O="$out" drivers/net/ipa/ drivers/net/ethernet/qualcomm/rmnet/ drivers/platform/xiaomi/vermeer/ipa.o
```

`test_fast_pm.py` 在主机模拟 ADD_MUX 重入请求、USB 拔线与供电读取错误、FastRPC 会话不足、SMMU 窗口越界和安全显示回滚及解绑。完整镜像仍需单独执行 verify-boot 和 verify-modules。板级关闭检查覆盖网络、SMMU 和 USB 公共对象。
