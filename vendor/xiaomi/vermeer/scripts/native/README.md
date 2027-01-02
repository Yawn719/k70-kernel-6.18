# Vermeer 原生镜像工具

[ACK android17-6.18-lts @ 9a2b741e3933](https://android.googlesource.com/kernel/common/+/9a2b741e393318774a1b39b2dbc293e0415e9219) · [AGENTS.md](../../../../../AGENTS.md)

切换快照后使用独立输出目录重建工具，核对目标架构和镜像格式。主机测试与设备结果分别记录。

从仓库根目录调用 [build.mk](../../../../../build.mk)。[镜像规则](../../build/images.mk) 选择主机或目标工具链，Python 入口负责输入选择、摘要核对和打包。

| 源文件 | 使用场景 | 校验要点 |
| --- | --- | --- |
| [camera_patch.c](camera_patch.c) | 主机侧相机二进制和配置修补 | 核对原始指令、匹配次数及输出摘要。版本不匹配时保留原件 |
| [patch_boot.c](patch_boot.c) | Recovery 侧重组 Android v4 三份启动镜像，读取模块 vermagic | 使用同一槽备份，检查镜像头、分区容量、KMI 和输出摘要 |
| [pq_target.S](pq_target.S) | OS4.0.2.0.XNKCNXM 显示色彩路径 | 核对调用点、栈和寄存器约定，其他 ROM 单独验证 |

修改工具后运行 `make -f build.mk check-vermeer`。涉及打包时用原 ROM 和相同构建参数重新生成并验证镜像。工具路径变更还需同步更新[脚本入口](../README.zh-CN.md)和测试。
