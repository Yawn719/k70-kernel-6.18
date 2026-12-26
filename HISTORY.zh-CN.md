# Vermeer 内核变更历史

[当前构建与安装指南](README.zh-CN.md) · [AI 查阅与维护规则](AGENTS.md) · [板级说明](vendor/xiaomi/vermeer/README.zh-CN.md)

这里按 Git 历史从新到旧索引修改过根目录中文指南的提交。日期取自提交作者。排查时先搜索错误原文或组件名，再用提交号查看当时的文档和实现。旧命令、默认值和实机结果只适用于相应版本。

## 恢复保留 ABL 的 GENI 串口静音参数（未提交）

- **现象与实机证据**：国行 OS4.0.2.0.XNKCNXM、B 槽。`6.18.68-android17-6-4k-vermeer-v2` 运行期间无 ANR；刷入包含 `4511ecdf3199` 的 `aodfix1` 与 `aodfix2` 后均出现屏幕无法点亮、电源键/触控无响应和 ANR 级联（`PowerManagerService`、`SensorService`、`gxzw_touch`、`PointerEventDispatcher0` 及相机看门狗中止）。两版 ANR 均见 `sensors-service.multihal` 卡在 `close_lookup_sock_fd -> synchronize_rcu_expedited` 的 `D` 状态（`aodfix2` 中 `systemui` 另有线程卡在 `expand_files`/`synchronize_rcu_expedited`），`rcu_exp_gp_kthread_worker` 占用 43%–53% CPU；15:23:41 发生重启，`bootreason=reboot`、pstore 为空、`/data/unencrypted/kmsg_panic_1.txt` 与 `/metadata/kmsg_panic_1.txt` 均为 0 字节，未捕获 panic。重启后显示、AOD、屏下指纹与电源键恢复正常。
- **根因**：`4511ecdf3199` 在 `drivers/platform/xiaomi/vermeer/boot.c` 中过滤了 ABL 传入的 `qcom_geni_serial.con_enabled=0`，撤销了 `ca0517bc163f` 的运行期串口静音保护，使 `ttyMSM0`（传统同步控制台，`con_enabled=Y`，`console_loglevel=4`）在运行期持锁禁本地中断同步发送 `<0>`/`<3>`/`<11>` printk。实机 `aodfix2` 在运行 651.72 秒时，达标输出 3,059 行（574,427 B，按 115,200 波特率估算约 49.86 秒 UART 发送），`init: Control message` 间隔 17.4–23.0 ms、`IQspmhal` AVC 突发间隔 20.9–21.8 ms，直接阻断 CPU 响应 IPI，触发 `csd_lock` 空转并拖慢 `synchronize_rcu_expedited()`。`aodfix2` 同时开启 `kasan=on kasan.mode=sync`，可能放大额外开销；`smcinvoke` 的 `qtee_shmbridge_deregister` 在 `compat.c` 中为返回 0 的桩实现，已排除该处 `-EBUSY` 死循环。
- **修复**：从 `drivers/platform/xiaomi/vermeer/boot.c` 移除 `qcom_geni_serial.con_enabled=` 过滤逻辑，保留 `kasan=*`、DMA 和性能 governor 过滤、`alt_pstore` 以及 `board.config` 中的 `console=ttyMSM0,115200n8 earlycon`（`a9c000.serial` 继续绑定以完成 `sync_state()`，earlycon 仅覆盖早期启动，Oops 与 panic 仍绕过 `console_enabled` 同步输出）。更新 `vendor/xiaomi/vermeer/scripts/test_alt_pstore.sh` 断言 `boot.c` 不再过滤 `con_enabled=` 且 `qcom_geni_serial.c` 保留 Oops/panic 输出旁路，并同步更新 `README.zh-CN.md` 和 `README.md`。
- **验证（主机侧，未刷机）**：`make -f build.mk check-vermeer` 与 `git diff --check` 通过（162 项 Python 单测通过、1 项跳过，8 个 shell 契约测试、175 项配置覆盖及 ACK 基线 `5286e61c8c8e87c6ba1116c7b70bfe55185b71e4` 与 20 个共享路径）。使用同版 OS4.0.2.0 ROM 输入在独立目录 `out/confix1-debug-sukisu` 构建默认调试版 SukiSU 包（`6.18.70-android17-6-4k-vermeer-confix1`，日志无 warning/error；构建包含工作树中既有的未提交 `aod.c`/`config.mk` 修改）。`verify-boot verify-modules` 通过（15 个 EROFS 模块、1935 项符号 CRC，沿用 `--skip-ksu-symbol-check`）；`.config` 含 `CONFIG_SERIAL_QCOM_GENI_CONSOLE=y`、`CONFIG_XIAOMI_VERMEER_ALT_PSTORE=y`、`CONFIG_KASAN_HW_TAGS=y` 及 `kasan=on kasan.mode=sync`；`vmlinux` 不再含 `ABL GENI console mute arguments`，保留 `ABL KASAN boot arguments`、`qcom_geni_serial.con_enabled`、`vermeer_alt_pstore_mount` 和 `vermeer_alt_pstore_panic`。产物 `AnyKernel3-vermeer-debug-sukisu.zip`（47,611,291 B，SHA-256 `4008852d29e47d8c2c8169b7b86b75e993a7e772da2912e22b61a8ec5dde70d1`），`boot.img` `f021643f715ab2c0e33ae8ba5156219af851630145a8ecf39cbb0631f7f2709d`，`vendor_boot.img` `129f7cd517126508965479145c2246e13d237e19035c59eeced18746697286d2`，`init_boot-sukisu.img` `7c8e6a73654ed38224d5a06c4b49954f3f30666570874f037f9a7af50832284f`。
- **未覆盖风险**：尚未刷入或实机验证；刷入后需确认 `/sys/module/qcom_geni_serial/parameters/con_enabled` 为 `N`、运行期无 `Vermeer: ignored ... GENI console mute` 日志，且待机与开关屏不再出现上述 RCU/ANR 卡死。运行期 `K70PRE` 等调试日志及 `init` 对缺失服务的报错仍会进入内核日志环与 `logd`，本轮未改。

## N11 全天显示五分钟后暂停（6.18.68 验证版本 `cdedf5c3861b`）

- 国行 OS4.0.2.0.XNKCNXM、内核 `6.18.68-android17-6-4k-vermeer-v2`，全天显示开启且未遮挡。只读检查时 MiuiDozeService 请求 OFF，面板已下电，低功耗命令错误为零。最近一次标准距离订阅正好持续 300 秒，距离报远，NonUi 为 0，最近十次 Aod Wakeup 均为 3。系统闹钟统计中存在 BrightnessOffAlarmTimeout。
- 实机与本地同版 MIUIAod.apk 哈希一致。MiuiDozeScreenBrightnessController 收到 3 会安排 300000 毫秒后检查并暂停显示，5 选择低亮并取消该定时。覆盖层只转换专用传感器的 3 档。此次没有修改系统设置或应用。
- `cf370b0c5386` 的客户端收到近距立即写入遮挡，`9e8b919f0eb7` 的面板序列会实际关闭显示。增加近距去抖和可见亮度写失败后的限次重试。用户确认 `aodfix1` 在无遮挡时超过五分钟仍显示。遮挡与移开后恢复另行排查。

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

## HDR10+ 录像元数据跨进程共享、Composer3 HDR 能力与 4K 绿屏修复

- 国行 OS4.0.2.0.XNKCNXM，B 槽，`6.18.68-android17-6-4k-vermeer-livephoto2`。用户反馈 HDR10+ 录像的预览框和成片均无 HDR 效果。
- 实机只读排查确认：失败录像的 `media.metrics` 请求了 `video-encoder-profile=8192`（`HEVCProfileMain10HDR10Plus`），但编码器报告 `parsed-color-standard=1`（BT.709）、`parsed-color-transfer=3`（SDR）、`hdr-format=0`、`hdr10-plus-info=0`；解析成片 MP4 可见 SPS VUI 与 `colr nclx` 均为 `(1, 1, 1)` 且全程无 SEI，而原厂参考录像为 `(9, 16, 9)` 并含 `payloadType=137` 与 `payloadType=4`（ST 2094-40）前缀 SEI。
- 根因定位：`mapper@4.0-impl-qti-display.so` 将 `QTI_COLOR_METADATA`（`10001`）与 `SMPTE2094_40`（`21`）仅保存在进程本地哈希表中，只向共享 `meta_fd` 写入状态位与转换后的 `DATASPACE`，导致 `media.hwcodec` 读取 `10001` 时回退为合成 BT.709（`dynamicMetaDataValid=0`）；`mapper.vermeer.so` 读取 `SMPTE2094_40`（`21`）无条件返回 `std::nullopt`；`composer3-service` 的 `getHdrCapabilities` 返回空列表，导致 SurfaceFlinger 报告 `hdr10plus=false hdr10=false hlg=false`；且当前运行的 `livephoto2` 未带入可选的 `libsurfaceflinger.so`（`pq_target.S`），主屏合成仍为 8 位 `RGBA_8888`。
- 本次改动新增 `vendor/xiaomi/vermeer/scripts/hdr_recording.py` 与 `test_hdr_recording.py` 并接入 `overlay.py`、`verify_boot.py`、`images.mk`、`extract_rom.py` 和 `drivers/platform/xiaomi/vermeer/mount.c`：
  1. 在 `meta_fd` 未用区（`0x160..0xc57` 存放 `'CMD1'` + `ColorMetaData`，`0xc58..0xfff` 存放 `'4094'` + 长度 + `SMPTE2094_40`，均带 `dmb ishst`/`dmb ishld` 屏障与零分配读取避开 `_ZdlPv`）跨进程共享 `10001` 和 `21`；
  2. 在 `composer3-service` 复用重复 `UNSUPPORTED` 存根空间，保留原亮度值并上报 `{HDR10=2, HLG=3, HDR10_PLUS=4}`（保持 `prebuilts/composer3-service` 原哈希不变）；
  3. 更新 `vendor/xiaomi/vermeer/scripts/native/pq_target.S`（代码段 `76 → 92` 字节，`libsurfaceflinger.so` 输出 SHA-256 `446824eb…`），在 PQ/HLG 路径保持 10 位 `RGBA_1010102` 的同时清零 `hdrDataspace`，由 RenderEngine 色调映射到 `DISPLAY_P3`；
  4. **4K HDR10+ 绿屏条纹修复**：`dumpsys media.camera`、`com.qti.chiusecaseselector.so` 与 `com.qti.node.memcpy.so` 确认，4K 进入 `Video4kEIS3PreviewEIS2OfflineWithHdr10plus` 管线（`1080p` 走 `VideoEIS3PreviewEIS2RealTime` 且 `st2094_t35=0`），其 `link[19]`（`IPE1:p9 -> com.qti.node.memcpy:p6`，文件偏移 `0x965e8`）仍为 `UBWCTP10 (12)`，而 `camera.qcom.so` `0x1683090` 的 `UBWCTP10 -> P010` 改写仅用 `strcmp` 匹配 `Video4kEIS3PreviewEIS2Offline` 漏掉了 `WithHdr10plus`，导致 `memcpy` 把 `4/3 B/px` 的 `TP10` 直接拷进编码器 `0x36` 线性 `P010`（`2 B/px`）缓冲区（90° 旋转封面图右 2/3 条纹、左 1/3 全零绿屏）。构建时仅将 `0x965e8` 改为 `P010 (22)`（输入 SHA-256 `ea29dac0…` → 输出 `bbcd6ef7…`），并经 `mount.c` 校验原版哈希、长度（`1654040`）与 SELinux 标签后绑定至 `/odm/lib64/com.qti.chiusecaseselector.so`。
- **实机临时验证**（同版 `livephoto2`，可逆 bind-mount，未刷写整包）：用户确认 1080p 与 4K HDR10+ 录像成片均恢复正常（预览框按用户要求不再调整）。核验成片：`VID_20261224_194558_HDR10PLUS.mp4` 为 `3840x2160`、`colr nclx (9, 16, 9)`、`4e0104=139`、`t35=136`，封面图清晰无绿屏条纹；`VID_20261224_194608_HDR10PLUS.mp4` 为 `1920x1080`、`colr nclx (9, 16, 9)`、`4e0104=0`、`t35=0`，封面图清晰无回归。已恢复 `msm_vidc_debug=0x10181001` 与 `vendor.gralloc.enable_logs=0`，卸载临时 CamX 日志配置并重启 `vendor.camera-provider`；仍保留已验证的 6 个 HDR10+ 临时挂载直到重启或刷包。
- **主机检查与发布构建**：`make -f build.mk check-vermeer`（160 项测试通过、1 项因缺少 QEMU 跳过；7 组 C 主机测试与 162 项配置覆盖检查通过）和 `git diff --check` 通过。使用同版 OS4.0.2.0 ROM 输入构建 SukiSU 发布包（`6.18.68-android17-6-4k-vermeer-v2`，Build ID `b660d8ce7b13dda8474738db4dc1d081f6e3c6b1`，ZIP SHA-256 `01d22ad62e81de734f3e6221818036457fec8a7a3839318c56c1a480b224a424`，`vendor-overlay.erofs` `7132` 个 4 KiB 块）；`verify-boot` 与 `verify-modules` 校验 15 个 EROFS 模块、1935 项符号 CRC 及镜像布局通过，核验覆盖层内 `com.qti.chiusecaseselector.so`（`bbcd6ef7…`）与 `libsurfaceflinger.so`（`446824eb…`）哈希一致。新包尚未刷入实机，刷入后开机自动绑定与完整录像/拍照回归待复测。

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
