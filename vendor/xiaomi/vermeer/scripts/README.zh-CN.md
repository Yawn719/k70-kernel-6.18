# Vermeer 脚本目录

脚本按用途分组，构建入口仍使用本目录下的稳定路径。

- `native/`：需要编译的 C 工具。包括 Recovery 镜像修补器和相机二进制补丁器。
- `tests/`：当前测试仍与入口脚本同目录，便于 `unittest discover` 自动发现。
- `*.py`：构建、ROM 提取、覆盖层生成、配置合并和镜像验证入口。
- `*.sh`：构建检查、Recovery 调试和设备侧采集入口。
- `*.sql`：离线性能数据查询。

补丁实现放在 `native/`，Python 文件只负责输入选择、摘要校验和构建调度。修改脚本路径时同步检查 `vendor/xiaomi/vermeer/build/*.mk`、`build.mk` 和测试中的编译路径。
