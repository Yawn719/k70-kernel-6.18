# Vermeer 外部内核模块

八个源码目录提供 15 个外部模块。下表记录 #270 r4 的来源，当前版本还包含后续移植改动。运行时镜像沿用了 #267 的 EROFS。其 IPA 和相机模块均与 #267 的暂存副本逐个比对。源码快照去除了编译产物，参考符号表单独放在 reference/。

| 源码目录 | #270 r4 使用的模块 |
| --- | --- |
| modules/network/ipa-nov28/ | ipa_fmwk、ipa_clientsm、ipanetm、rmnet_ctl、rndisipam |
| modules/network/ipa-dec04/ | gsim、ipam、rmnet_core |
| modules/media/cameralog/ | cameralog |
| modules/media/mmrm/ | msm-mmrm |
| modules/media/camera/ | camera |
| modules/media/synx/ | qcom_ipc_lite、synx-driver |
| modules/media/eva/ | msm-eva |
| modules/media/video/ | msm_video |

两份 IPA 快照都能生成整套 IPA 模块。打包时按表选取所需文件，以保留实测组合。November 快照中的五个模块与发布版字节一致。December 快照的 ipam 去除调试段后字节一致，gsim 和 rmnet_core 去除调试段及 ELF build ID 后字节一致。其上游输入是 LineageOS/android_kernel_xiaomi_sm8550-modules 的 92a9fde479d3262da080cfd28bab0775b0da500a，以及 MiCode/Xiaomi_Kernel_OpenSource 的 53ef33eacdc4f7ac737451e4cfc91963d59e3956。相机组取自 #267 的实际构建源码，各模块执行 llvm-strip-22 --strip-debug 后均与发布版字节一致。

## Composer3 和 ROM 输入

### F2FS 用户数据策略

提供 `VENDOR_IMAGE` 时，DDK 打包检查 ROM 与覆盖层的 `/data` 加密算法、密钥目录和 inlinecrypt 是否匹配，并从 ROM 恢复 `check`、`quota` 和 `checkpoint=fs`。没有 vendor 镜像时沿用基础覆盖层。板级设备树单独指定首阶段 `/metadata` 为 `rw,noatime,nosuid,nodev,discard`，供 vold 写入加密元数据。没有改动首阶段 ramdisk。启动后检查 `/proc/mounts` 中 `/metadata` 和 `/data` 是否均为 `rw`。

仅在允许丢失全部用户数据的清刷环境下，才可在 make 命令行显式指定 `ALLOW_USERDATA_FORMAT=1`，将 ROM 的 `formattable` 加入后续挂载配置。该选项随镜像持续生效，不是一次性开关；挂载失败时 Android 可能格式化 `/data`。默认构建不向覆盖层添加该标志，不代表其他启动阶段无法格式化。

### SurfaceFlinger 启动时的纹理预热

OS4.0.3.0 上，SurfaceFlinger 在 `drawSrcImageLayers` 预热 384×384、格式为 `0x7fa30c06` 的纹理时可能反复退出。DDK 覆盖层在系统 `init` 阶段检查 `ro.hardware.egl=angle`、`ro.hardware.vulkan=freedreno` 和 `ro.hwui.use_vulkan=true`。三个条件同时满足且 `debug.renderengine.backend` 为空时，默认使用 `skiavkthreaded`，保留 Shader Cache 预热。该判断依据启动属性，不探测驱动运行状态。

开机后可用 `adb shell getprop debug.renderengine.backend` 检查配置，并在 `adb logcat -d -s SurfaceFlinger` 中确认 `Threaded RenderEngine with SkiaVk Backend`。若仍出现纹理创建失败，保留崩溃前的 EGL、ANGLE 和分配器日志，用于定位原图形路径的导入问题。

### 服务与输入镜像

[预编译服务](prebuilts/composer3-service) 来自 1e5d987f1 对应的实测 Route-B 覆盖层，保留旧版缩放与 120、90、60 Hz 的二进制修改。仓库没有该 HAL 的 C++ 源码。构建校验 SHA-256 后整文件安装，保留目标 inode 的属主、权限和 SELinux 标签，不再查找指令、改写 ELF 或修改 ROM 的原始文件。

可通过 `COMPOSER3_SERVICE=/path/to/composer3-service` 传入自行构建的 ARM64 Android PIE。需要实现覆盖层清单声明的 AIDL Composer3 v3 IComposer/default，并适配本机 DRM、分配器和刷新率映射。构建只检查 ELF 类型、架构和接口描述符，无法据此判断运行时兼容性。

DDK 模式提供 `VENDOR_IMAGE` 时，构建用 dump.erofs 检查目标 ROM 的服务路径、声明和 VINTF 文件，从该 ROM 的 init.qcom.rc 生成启动配置，保留其余厂商规则。省略时使用基础 EROFS 的配置。OS4.0.0.24 和 OS4.0.3.0 两份移植包的 vendor 分别为 OS3.0.303.0 和 OS3.0.307.0，两者都使用同一路径的原厂 HIDL 2.4 显示服务。其他 ROM 仍需检查 SELinux 标签、HAL 依赖和实际显示效果。

### Wi-Fi HAL

[hal/wifi/vermeer_wifi_hal.cpp](hal/wifi/vermeer_wifi_hal.cpp) 实现面向主线 `ath12k`（WCN7850）的 Android `nl80211` Wi-Fi 厂商 HAL 与 `DriverTool` ABI。相对基础 EROFS 内的旧库，补充了 `wifi_get_supported_radio_combinations_matrix`（上报 2×2 的 2.4G/5G/6G DBS 与 5G+5G HBS 射频组合）、`WIFI_FEATURE_ADDITIONAL_STA` / `WIFI_FEATURE_AP_STA` 特性位、并发矩阵以及射频模式变更回调，用于配合内核双 STA 并发支持双 WLAN 加速。

构建由 `scripts/build_wifi_hal.py` 使用仓库工具链生成 `$(OUT_DIR)/hal/libwifi-hal.so`（不依赖外部 NDK），校验 `SONAME`、`@LIBC` 符号版本和全部导出符号后，由 `scripts/overlay.py` 原地替换覆盖层的 `lib64/libwifi-hal.so`，保留原 inode 属主、权限与 SELinux 标签。也可通过 `WIFI_HAL_LIB=/path/to/libwifi-hal.so` 覆盖。

## 构建顺序和 ABI

从内核仓库根目录运行以下命令。默认 DDK 构建使用当次内核的符号表，单独运行 `modules_prepare` 无法生成所需 CRC。

```sh
make -f build.mk -j"$(nproc)" OUT_DIR="$PWD/out/vermeer"
```

- `build/modules.mk` 用 Kbuild 的 `M=` 指向源码，`MO=` 指向 `$OUT_DIR/vendor-modules/<模块目录>`。相机的 `cam_generated_h` 也在输出目录生成。
- `build/images.mk` 依赖 `vendor-modules` 目标，调用 `scripts/overlay.py`，按 `build/modules.mk` 的 `release_modules` 选取模块并替换基础 EROFS 中的对应文件，保留标签和属主。构建环境需支持 EROFS 解包时恢复文件属主和扩展属性。
- `$OUT_DIR/gki-ddk-assets/vendor-overlay.erofs` 在独立模式由第二次 Image 链接嵌入，拆分模式放入 vendor_boot。设置 `GKI_DDK_COMPAT=0` 会跳过外部模块重建并使用基础 EROFS。

先编译 Synx、MMRM 和 CameraLog，然后编译 Camera、EVA 和 Video。前三个依赖模块各自的 Module.symvers 由本次构建生成。Camera、EVA 和 Video 通过 KBUILD_EXTRA_SYMBOLS 读取本次 MMRM 和 Synx 的符号表。Camera 指定 CAMERA_KERNEL_ROOT，并使用 CONFIG_ARCH_KALAMA=y、BOARD_PLATFORM=kalama 和项目的 compat 头文件。EVA 指定 EVA_ROOT 和 SYNX_ROOT。Video 指定 VIDEO_ROOT 和 BOARD_PLATFORM=kalama。原构建的相机模块使用 UBSAN_SANITIZE=n；Camera、EVA 还使用 -fstrict-flex-arrays=0，并关闭 array-bounds 和 local-bounds sanitizer。相机和媒体各目录保留了原始 Kbuild 与平台配置。

重新构建时使用当次生成的 Module.symvers 和 modules.order。发布配置启用了 CONFIG_MODVERSIONS 和 CONFIG_MODULE_SIG，未强制模块签名。

`build/images.mk` 在 `GKI_DDK_COMPAT=1` 时由根目录 `build.mk` 引入，用当次内核的 `vmlinux.symvers` 重建 15 个发布模块并重新打包 EROFS。相机模块需要先生成 `cam_generated_h`，并用 `-DCAM_VERMEER_ONLY` 和 `compat/uapi` 包含路径构建；相机、EVA、Video 沿用原构建的 `-fstrict-flex-arrays=0` 等 ABI 参数。较新的内核把 `-Wmissing-prototypes`、`-Wstrict-prototypes` 和 `-Wformat` 视为错误，脚本为外部模块统一加 `-Wno-error`，不改变生成的代码。

Android 运行时仍需相匹配的 EROFS 内容、设备树、固件和厂商 ROM。外部模块源码的编译与 Android 运行时资产的打包是两个步骤。
