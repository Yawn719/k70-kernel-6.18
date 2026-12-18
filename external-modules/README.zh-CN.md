# #270 r4 外部内核模块

这八个目录保存了 #270 r4 所用的 15 个外部内核模块对应的源码和 Kbuild。运行时镜像沿用了 #267 的 EROFS。其 IPA 和相机模块均与 #267 的暂存副本逐个比对。源码快照去除了编译产物，参考符号表单独放在 reference/。

| 源码目录 | #270 r4 使用的模块 |
| --- | --- |
| ipa-nov28/ | ipa_fmwk、ipa_clientsm、ipanetm、rmnet_ctl、rndisipam |
| ipa-dec04/ | gsim、ipam、rmnet_core |
| cameralog/ | cameralog |
| mmrm/ | msm-mmrm |
| camera/ | camera |
| synx/ | qcom_ipc_lite、synx-driver |
| eva/ | msm-eva |
| video/ | msm_video |

两份 IPA 快照都能生成整套 IPA 模块。打包时按表选取所需文件，以保留实测组合。November 快照中的五个模块与发布版字节一致。December 快照的 ipam 去除调试段后字节一致，gsim 和 rmnet_core 去除调试段及 ELF build ID 后字节一致。其上游输入是 LineageOS/android_kernel_xiaomi_sm8550-modules 的 92a9fde479d3262da080cfd28bab0775b0da500a，以及 MiCode/Xiaomi_Kernel_OpenSource 的 53ef33eacdc4f7ac737451e4cfc91963d59e3956。相机组取自 #267 的实际构建源码，各模块执行 llvm-strip-22 --strip-debug 后均与发布版字节一致。

## 构建顺序和 ABI

从本包根目录运行。先构建 kernel/ 的同一配置，使输出目录包含匹配的 Module.symvers，并使用 Clang/LLD 22.1.2。仅运行 modules_prepare 不会生成启用 MODVERSIONS 时所需的符号 CRC。示例以 out/ 为内核输出目录。

```sh
src=$(realpath kernel)
out=$(realpath out)
ext=$(realpath external-modules)

make -C "$src" O="$out" ARCH=arm64 LLVM=-22 M="$ext/ipa-nov28" modules
make -C "$src" O="$out" ARCH=arm64 LLVM=-22 M="$ext/ipa-dec04" modules

make -C "$src" O="$out" ARCH=arm64 LLVM=-22 M="$ext/synx" \
    CONFIG_MSM_GLOBAL_SYNX=m UBSAN_SANITIZE=n modules
make -C "$src" O="$out" ARCH=arm64 LLVM=-22 M="$ext/mmrm" \
    MMRM_ROOT="$ext/mmrm" UBSAN_SANITIZE=n \
    EXTRA_CFLAGS="-I$ext/mmrm/compat -I$ext/camera/compat" modules
```

先编译 Synx、MMRM 和 CameraLog，然后编译 Camera、EVA 和 Video。前三个依赖模块各自的 Module.symvers 由本次构建生成。Camera、EVA 和 Video 通过 KBUILD_EXTRA_SYMBOLS 读取本次 MMRM 和 Synx 的符号表。Camera 指定 CAMERA_KERNEL_ROOT，并使用 CONFIG_ARCH_KALAMA=y、BOARD_PLATFORM=kalama 和项目的 compat 头文件。EVA 指定 EVA_ROOT 和 SYNX_ROOT。Video 指定 VIDEO_ROOT 和 BOARD_PLATFORM=kalama。原构建的相机模块使用 UBSAN_SANITIZE=n；Camera、EVA 还使用 -fstrict-flex-arrays=0，并关闭 array-bounds 和 local-bounds sanitizer。相机和媒体各目录保留了原始 Kbuild 与平台配置。

reference/release-modules.tsv 列出实测加载顺序、vermagic、模块依赖和发布模块的 SHA-256。reference/ 内的 Module.symvers 与 modules.order 用于对照，重新构建时应使用当次构建生成的版本。发布配置启用了 CONFIG_MODVERSIONS 和 CONFIG_MODULE_SIG，未强制模块签名。

`build-gki-ddk-overlay.sh` 在 `GKI_DDK_COMPAT=1` 时由 `build.sh` 调用，用当次内核的 `vmlinux.symvers` 重建 15 个发布模块并重新打包 EROFS。相机模块需要先生成 `cam_generated_h`，并用 `-DCAM_VERMEER_ONLY` 和 `compat/uapi` 包含路径构建；相机、EVA、Video 沿用原构建的 `-fstrict-flex-arrays=0` 等 ABI 参数。较新的内核把 `-Wmissing-prototypes`、`-Wstrict-prototypes` 和 `-Wformat` 视为错误，脚本为外部模块统一加 `-Wno-error`，不改变生成的代码。

Android 运行时仍需相匹配的 EROFS 内容、设备树、固件和厂商 ROM。外部模块源码的编译与 Android 运行时资产的打包是两个步骤。
