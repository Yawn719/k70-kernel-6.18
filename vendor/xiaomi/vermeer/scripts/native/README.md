# Vermeer 补丁工具

本目录只放需要直接修改镜像或预编译二进制的实现。

- `camera_patch.c` 按 ARM64 指令或配置文本模式定位相机兼容补丁。
- `patch_boot.c` 在 Recovery 中重组 Android v4 的 `boot`、`init_boot` 和 `vendor_boot`。

Python 入口仍保留在上一级目录，便于构建系统和测试使用统一的脚本路径。补丁实现的输入输出约束由调用方的 SHA-256 校验和镜像验证覆盖。

git status -sb
