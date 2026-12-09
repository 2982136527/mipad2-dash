# 兼容性预检（`scripts/preflight`）

`scripts/preflight` 是一个**只读**脚本：不安装包、不改服务、不写 sysfs、不获取 DRM master、不启动 Wayland 会话、不访问网络、不录音。它只检查本机是否能满足本项目的最低条件。

## 退出码

| 码 | 含义 | 处理 |
| --- | --- | --- |
| `0` | 所有硬性条件通过 | 可继续构建/安装 |
| `1` | 至少一个硬性条件失败（`FAIL`） | 修复前不要安装或启动 |
| `2` | 仅警告（`WARN`），无硬失败 | 可继续，但需逐条在真机上确认 |

## 检查项

- **发行版/架构**：Linux x86_64；Debian 13 为参考目标，其他发行版记 `WARN`。
- **Compositor**：`wayfire --version` 可用，`pkg-config wayfire` 存在（缺则无法编译 `latte-decor` 插件）。
- **Qt**：`Qt6Core >= 6.6`；`LayerShellQtInterface` 可被 `pkg-config` 找到。
- **运行时工具**：`grim` / `wtype` / `foot` / `squeekboard` / `thunar` / `swaybg`（缺失为可选 `WARN`）。
- **DRM/i915**：`/dev/dri/card0` 存在；`card0-DSI-1` 为 `connected` 且广告 `1536x2048` 模式。脚本**不修改** i915 参数。
- **输入**：`/dev/input/by-path/*FTSC1000*` 存在（缺失时触摸不可用，记 `WARN`）。
- **字体**：WenQuanYi Zen Hei 可读。

## 设计边界

- 预检通过**不等于**适配备份：GBM/EGL/GLES2 初始化、真实触摸方向、音频、电池仍须在真机上验证。
- 容器/无头环境应以 `FAIL` 诚实退出，不要伪报硬件可用。
- 输出不含主机名、SSID、IP、账号或任何配置值。

## 与安装脚本的关系

对应用户态安装依赖见 `desktop/scripts/install-dependencies`（Debian 包清单），构建/安装见 `desktop/scripts/install-preview`。`preflight` 应作为安装前第一步运行。
