# Turnip 的 Android 构建与安全边界

[ACK android17-6.18-lts @ 9a2b741e3933](https://android.googlesource.com/kernel/common/+/9a2b741e393318774a1b39b2dbc293e0415e9219) · [AGENTS.md](../../../../../AGENTS.md)

切换内核快照后核对 DRM UAPI、GPU 驱动和用户态库来源，单独记录 Vulkan 与显示验证结果。

[内存类型补丁](0001-protected-memory-types.patch) 适用于 [Mesa 26.3.1](https://archive.mesa3d.org/mesa-26.3.1.tar.xz)，沿用上游 MIT 许可。使用 MSM DRM。驱动仅在明确传入 `VERMEER_TURNIP_DIR` 时进入 OS4.0.2.0 的拆分 DDK 镜像，32 位驱动保持不变。

## 离线构建 Android arm64 HAL

准备 Mesa、[libdrm 2.4.134](https://dri.freedesktop.org/libdrm/libdrm-2.4.134.tar.xz)、[Android NDK r28c](https://github.com/android/ndk/wiki/Unsupported-Downloads)、Meson、Ninja、pkg-config、Flex、Bison、glslangValidator、Mako、PyYAML 和 OpenCL 头文件。NDK 使用 Linux x86_64 包，SHA-256 为 `dfb20d396df28ca02a8c708314b814a4d961dc9074f9a161932746f815aa552f`。在仓库根目录执行，输出目录必须尚不存在。

```bash
export MESA_ARCHIVE=/path/to/mesa-26.3.1.tar.xz
export LIBDRM_ARCHIVE=/path/to/libdrm-2.4.134.tar.xz
export ANDROID_NDK_ROOT=/path/to/android-ndk-r28c
export GPU_HEADERS=/usr/include
turnip=$PWD/vendor/xiaomi/vermeer/hal/turnip
work=$PWD/out/turnip-arm64
"$turnip/build-android.sh" "$work"
(cd "$work" && sha256sum -c SHA256SUMS)
```

脚本校验源码包、应用补丁，使用 API 35、静态 libdrm 和静态 C++ 运行时。Android stub 只用于链接。Meson 安装时移除构建目录的 RUNPATH。镜像构建与 `verify-boot` 使用相同的 `VERMEER_TURNIP_DIR="$work"` 和其他原有参数。构建脚本检查 ELF 架构、HMI、依赖库和清单，覆盖已有的 `lib64/hw/vulkan.freedreno.so`，保留原文件标签。验证时回读 HAL 和 `turnip-NOTICE`。校验清单只能检查内容一致性，必须使用可信构建目录。

## 进程内实测

按[探针说明](../../scripts/README.zh-CN.md#gpu-探测和回归)核对设备、授权、临时目录、文件摘要与清理步骤。上传 `hal_probe`、`hal_render`、`hal_fp64`、`vulkan.freedreno.so`，在同一临时目录内执行以下命令并分别检查退出码。

```sh
timeout 45 ./hal_fp64
./hal_render --control
./hal_render
./hal_probe --require-vulkan
```

三个测试程序直接打开本目录 HAL 的 HMI 和 vk0。普通绘制必须回读 4096 个像素。受保护 AHB 查询返回 `VK_ERROR_INVALID_EXTERNAL_HANDLE` 表示导入前被拒绝，完整渲染测试仍应失败。系统加载器、应用命名空间及 SurfaceFlinger 须分别测试。

[双精度补丁](0002-a740-soft-fp64.patch)只在芯片 ID 的低 32 位为 `0x43050a01` 时公布 `shaderFloat64`。使用 Mesa 的双精度软件库和 IR3 编译器在 GPU 上计算，双精度算术会产生较多指令。库的 Berkeley SoftFloat 许可随 `turnip-NOTICE` 分发。此路径没有经过完整 Vulkan CTS 验证。

`hal_fp64` 在 4,096 个工作项上各检查 32 个结果，包括消去误差、非规格化结果、舍入、向量、精度转换、指数拆分和重组。检查 `errors=0`、`cancellation=0x1p-48` 和进程退出码。除法、倒数、平方根和平方根倒数允许最多 2 ULP 的误差，其余要求数值相等。输出中的 `op` 从零开始，对应着色器的 `data[i+2+op]`。数据集只含有限的预期值，遇到非有限结果会失败。主机负责生成输入和验证回读。

如需同时测试候选 clvk 和候选 HAL，先用 `build_gpu_probe.py` 生成普通的 `gpu_probe`，在主机执行以下命令。变量 `OUT_DIR` 指向已包含 clvk 的构建输出，`PROBE` 指向普通探针。

```bash
python3 "$turnip/build-clvk-test.py" "$ANDROID_NDK_ROOT" "$work" \
    "$OUT_DIR/hal/clvk/libclvk.so" "$PROBE"
```

将 `$work/clvk-test/libvulkan.so`、`$work/vulkan.freedreno.so`、普通探针和 `$OUT_DIR/hal/clvk` 下三份共享库放入独立临时目录。仅在该目录执行 `LD_LIBRARY_PATH=. ./gpu_probe --local-opencl --require-opencl`，核对输出包含 `clvk test using local` 和两项计算回读。测试转发库按 vk.xml 和输入 ELF 的导入符号生成，只支持按顺序创建与销毁单个实例，直接调用 HAL 的真实入口。不得安装该库、改写全局库路径或将其用于系统进程。

## SID 2 和调试自检

`gpu-secure` 单独绑定 Adreno SMMU 的 SID 2。普通 GPU 和 LPAC 沿用 SID 0、1，GMU 沿用 SID 5。SID 2 要求严格 DMA 域、独立非零上下文银行、AArch64 一级转换和 CP_PIXEL。仅使用原厂 32 位安全窗口 `0xf0000000–0xffffffff`。通常保留八页页表，提交调试模式预留二十四页，HLOS 可读写页表，CP_PIXEL 只读页表。分配失败时禁止回退到普通页表。像素页由安全堆单独授权。

调试版在设备绑定时用一页默认 CP_PIXEL 缓冲检查映射地址、物理页一致性和解除映射。核对 `/sys/bus/platform/devices/gpu-secure/iommu_group` 指向的组仅含此设备，类型为 `DMA`，并检查同次启动日志中的 `SID 2 CP_PIXEL map/unmap passed`。默认自检不读取像素，也不执行 GPU 命令。动态加载用户态 HAL 无法替换已启动内核的设备树和 SMMU 实现。

仅在有恢复方案并已获启动授权的调试机上，才可向调试内核传入 `gpu_secure.test=1`。该开关默认关闭，没有运行时写入口。SID 2 映射自检通过后保留一页独立的 CP_PIXEL 缓冲区。在符合条件的 A740 初始化期间，驱动配置并回读一页可信地址范围，确认 ZAP 初始化和退出成功，在抢占启动前发出一次进入安全模式、写固定值、等待完成和退出安全模式的命令。不能指定地址或提供用户命令。出现超时、故障或残余映射时保留页面，不重复提交。

日志 `SID 2 secure command test armed` 只说明已准备缓冲区。`SID 2 command drained and unmapped` 说明队列已排空且映射已解除。还应检查同次启动有无 SMMU 或 CP 故障。自检不回读安全页，不能凭日志认定像素写入、隔离或受保护渲染成功。

### 用户态请求一次安全填充

`gpu_secure.submit=1` 和 `gpu_secure.test=1` 互斥，均默认关闭。前者仅用于启用了 debugfs 的 Vermeer 4 KiB 调试内核。在有启动授权、可恢复备份和现成调试权限的设备上按[探针说明](../../scripts/README.zh-CN.md#vulkan-离屏渲染)构建带 `--uapi` 的 `gpu_render`，执行 `timeout 15 ./gpu_render --sid2-fill`。旧内核或无权打开文件时返回失败。保持原有的 SELinux 和文件权限。

- 驱动从 CP_PIXEL 堆分配私有页面，另为四条环形队列各准备 4,192 KiB 的特权保存区。每条记录使用四块 1 MiB 和一块 96 KiB 的固定物理内存。合并映射后要求 GPU 地址连续，逐页检查 SID 2 的物理地址。提交模式会在设备绑定时保留约 16.4 MiB 的记录，即使没有发出请求也会占用内存。
- 具有 `CAP_SYS_ADMIN` 的测试进程通过 `/sys/kernel/debug/vermeer_gpu_fill` 传入一个 32 位填充值。驱动在五秒内等候一次合适的空闲硬件初始化，不主动唤醒或复位 GPU。尚未开始时可以取消并重试。开始执行后本次启动不再接受请求。用户不能选择命令流、地址、长度、目标文件或已有缓冲区。
- 固定命令在抢占启动前写满 4 KiB，返回普通模式，排空队列并解除目标映射。仅成功时将新的安全 dma-buf fd 返回调用方。探针检查导出器后关闭 fd，不读取像素。`sid2Fill=completed` 只代表该流程完成。它不能证明实际写入值、任务中途抢占恢复或显示正确。
- 同一上电周期的抢占使用独立的特权安全保存和恢复地址。恢复地址写入失败时停止触发切换并请求恢复。正常挂起后释放记录，超时、故障或无法确认解除映射时保留相关页。还需在目标固件上验证安全任务中途抢占、恢复和跨上下文隔离。该入口不提供应用队列、通用 IB 或 Vulkan 提交 ABI。

### Android 受保护颜色附件

选择 `VERMEER_TURNIP_DIR` 时，OS4.0.2.0 分配器只将完整 usage 等于 `0x4200`、`0x4300`、`0x4a00`、`0x4b00` 的受保护 GPU 颜色附件送到 CP_PIXEL。附带相机、视频、CPU 或其他私有标志的组合不会命中该规则。人脸会话 `0x4000` 使用 CP_CAMERA，其他相机预览仍按 HW_COMPOSER 选择预览 ACL。构建与回读均校验分配器版本。临时上传 HAL 无法替换设备上运行的分配器。

用 `gpu_render` 分开检查 `0x4300` 和带 HW_COMPOSER 的 `0x4b00`。导出器名称无法确认实际 VMID。还需验证安全显示域、受保护 AHB 导入、相机预览以及同次启动的 `dumpsys SurfaceFlinger`。检查 `Vulkan protected device initialized` 与 `RenderEngine supports protected context`，再实际绘制受保护图层。仅创建缓冲区或直接通过硬件平面扫描输出不能证明 RenderEngine 可进行受保护合成。

## Linux 主机对照构建

在仓库根目录设置 `MESA_ARCHIVE` 指向上游源码包。准备 Meson、Ninja、C/C++ 编译器、Flex、Bison、glslangValidator、Python Mako、PyYAML、libdrm 和常用 Mesa 构建依赖。以下命令使用独立输出目录。

```bash
set -eu
printf '%s  %s\n' 4e4e438eac7b840a9383988cbb7c08dad8041da544b9319fc26d319fa7348961 "${MESA_ARCHIVE:?}" | sha256sum -c -
mkdir -p out
work=$(mktemp -d "$PWD/out/turnip.XXXXXXXX")
src="$work/src"
mkdir "$src"
tar -xf "$MESA_ARCHIVE" -C "$src" --strip-components=1
for patch in "$PWD"/vendor/xiaomi/vermeer/hal/turnip/000[12]-*.patch; do
    patch -d "$src" -p1 --fuzz=0 --dry-run < "$patch"
    patch -d "$src" -p1 --fuzz=0 < "$patch"
done
meson setup "$work/build" "$src" --wrap-mode=nodownload -Dbuildtype=release \
    -Dplatforms=[] -Dgallium-drivers=[] -Dvulkan-drivers=freedreno -Dfreedreno-kmds=msm \
    -Dglx=disabled -Dllvm=disabled -Degl=disabled -Dopengl=false -Dgles1=disabled \
    -Dgles2=disabled -Dglvnd=disabled -Dvideo-codecs=[] -Dlibunwind=disabled \
    -Dvalgrind=disabled -Dbuild-tests=false
ninja -C "$work/build" src/freedreno/vulkan/libvulkan_freedreno.so
```

Linux 主机构建只覆盖 DRM 后端。Android 专用分支还需要检查 `tu_GetAndroidHardwareBufferPropertiesANDROID` 和 `tu_AllocateMemory`。使用 Android stub 的主机编译无法验证设备 ABI、加载器或硬件。

## 保护边界

- `tu_device.h`、`tu_image.cc` 和 `tu_buffer.cc` 按资源的保护属性筛选内存类型。普通资源排除受保护类型，受保护资源排除普通类型和 CPU 可见类型，保持 transient 限制。没有合适类型时掩码为空。
- `tu_formats.cc` 在缺少保护特性或适配类型时拒绝受保护图像格式。`protectedMemory`、队列和扩展表保持不变。
- `tu_device.cc` 对受保护 AHardwareBuffer 的属性查询和导入返回 `VK_ERROR_INVALID_EXTERNAL_HANDLE`。在实现隔离的导入路径前，不能让它落到通用 dma-buf 导入。裸 fd 查询本身无法证明所有者和访问域，内核仍须独立检查。
- K70 在 `msm_gem.c` 和 `msm_gem_vma.c` 中限制已识别的安全堆对象。当前只有安全显示 VM 可走受保护映射，相机预览仍使用原显示路径。映射限制无法代替 GPU 安全域。

## 启用前仍需验证

按[受保护内存要求](https://docs.vulkan.org/guide/latest/protected.html)，还需验证 SID 2 页表和 XPU 隔离，在 MSM DRM 中验证可信地址范围、安全上下文保存、固件切换和切换时的数据隔离，并实现通用受保护提交，覆盖抢占、挂起和故障恢复。GPU、显示和相机各自需要正确的内存所有者。禁止把安全 SID 合入普通 GPU 的 IOMMU 组。只有分配、映射、提交和隔离均可用时才能向 Turnip 公布支持。此后还须验证受保护 AHardwareBuffer 的导入、Android 合成和物理显示。使用[离屏测试](../../scripts/README.zh-CN.md#vulkan-离屏渲染)和同次启动的 SurfaceFlinger 状态分别核实。
