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

## 显示补丁

[build/images.mk](build/images.mk) 将 [scripts/display](scripts/display/) 下的两个脚本列为 EROFS 的必需依赖。[overlay.py](scripts/overlay.py) 在临时目录内先应用缩放补丁，再应用刷新率补丁。缩放脚本校验原始 `composer3-service` 的 SHA-256，因此顺序不能调换。配置 ID 0、1、2 分别对应 120、90、60 Hz。

## 构建顺序和 ABI

从内核仓库根目录运行以下命令。默认 DDK 构建使用当次内核的符号表，单独运行 `modules_prepare` 无法生成所需 CRC。

```sh
make -f build.mk -j"$(nproc)" OUT_DIR="$PWD/out/vermeer"
```

- `build/modules.mk` 用 Kbuild 的 `M=` 指向源码，`MO=` 指向 `$OUT_DIR/vendor-modules/<模块目录>`。相机的 `cam_generated_h` 也在输出目录生成。
- `build/images.mk` 依赖 `vendor-modules` 目标，调用 `scripts/overlay.py`，按 `reference/release-modules.tsv` 选取模块并替换基础 EROFS 中的对应文件，保留标签和属主。构建环境需支持 EROFS 解包时恢复文件属主和扩展属性。
- `$OUT_DIR/gki-ddk-assets/vendor-overlay.erofs` 由第二次 Image 链接嵌入。设置 `GKI_DDK_COMPAT=0` 会跳过外部模块重建并使用基础 EROFS。

先编译 Synx、MMRM 和 CameraLog，然后编译 Camera、EVA 和 Video。前三个依赖模块各自的 Module.symvers 由本次构建生成。Camera、EVA 和 Video 通过 KBUILD_EXTRA_SYMBOLS 读取本次 MMRM 和 Synx 的符号表。Camera 指定 CAMERA_KERNEL_ROOT，并使用 CONFIG_ARCH_KALAMA=y、BOARD_PLATFORM=kalama 和项目的 compat 头文件。EVA 指定 EVA_ROOT 和 SYNX_ROOT。Video 指定 VIDEO_ROOT 和 BOARD_PLATFORM=kalama。原构建的相机模块使用 UBSAN_SANITIZE=n；Camera、EVA 还使用 -fstrict-flex-arrays=0，并关闭 array-bounds 和 local-bounds sanitizer。相机和媒体各目录保留了原始 Kbuild 与平台配置。

reference/release-modules.tsv 列出实测加载顺序、vermagic、模块依赖和发布模块的 SHA-256。重新构建时使用当次生成的 Module.symvers 和 modules.order。发布配置启用了 CONFIG_MODVERSIONS 和 CONFIG_MODULE_SIG，未强制模块签名。

`build/images.mk` 在 `GKI_DDK_COMPAT=1` 时由根目录 `build.mk` 引入，用当次内核的 `vmlinux.symvers` 重建 15 个发布模块并重新打包 EROFS。相机模块需要先生成 `cam_generated_h`，并用 `-DCAM_VERMEER_ONLY` 和 `compat/uapi` 包含路径构建；相机、EVA、Video 沿用原构建的 `-fstrict-flex-arrays=0` 等 ABI 参数。较新的内核把 `-Wmissing-prototypes`、`-Wstrict-prototypes` 和 `-Wformat` 视为错误，脚本为外部模块统一加 `-Wno-error`，不改变生成的代码。

Android 运行时仍需相匹配的 EROFS 内容、设备树、固件和厂商 ROM。外部模块源码的编译与 Android 运行时资产的打包是两个步骤。
