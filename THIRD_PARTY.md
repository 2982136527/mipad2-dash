# 第三方依赖与驱动边界

## 此仓库的范围

本公开版本只包含用户态仪表盘源码、离线测试、安装/预检工具和文档。根目录 MIT License 只覆盖本仓库由项目贡献者提供、且未另行标注许可证的代码；不重新许可系统依赖。

私人开发目录中曾有基于 Linux 内核的 RT5659 机器驱动源码，标注 `GPL-2.0-only` 并保留第三方版权。**该驱动未复制到此公开仓库，不由此 MIT 许可证覆盖，也不是本项目的构建或安装依赖。** 后续如引入驱动补丁，应单独标明上游版本/来源、保留原版权并遵循内核 GPL 要求，而不是覆盖成 MIT。

## 动态链接及运行依赖

本项目通过系统包链接/调用以下组件，不将其源码、二进制或许可证合并成 MIT：

- Linux DRM/KMS 与 evdev 内核接口；系统自行提供设备驱动。
- Mesa EGL、OpenGL ES 与 GBM、libdrm。
- FreeType、系统字体（默认 WenQuanYi Zen Hei）。
- libjpeg、libpng、zlib、C 标准库与 POSIX threads。
- 可选 curl、ALSA 工具；systemd 管理服务；Python 3 运行维护工具。

请查阅所安装发行版包的版权和许可证文件，尤其在重新分发二进制、容器镜像或字体时。此仓库不附带字体、内核、固件、音乐、视频或第三方站点内容。

天气可选功能使用 Open-Meteo；启用者须自行了解其服务条款、隐私和请求限制。此项目不承诺第三方 API 永久可用。

## 桌面套件（`desktop/`）的第三方边界

`desktop/` 用户态代码（Qt Shell、`latte-decor` Wayfire 插件、脚本、主题）随本仓库按 MIT 发布，但其运行依赖第三方组件，不随仓库分发：

- **Wayfire 0.9**（MIT）及其开发头文件；`latte-decor` 作为外部插件编译，链接 Wayfire 头文件。
- **Qt 6.6+**、**LayerShellQt**（LGPL/GPL，按发行版包许可）。
- **sway / swaybg / foot / thunar / squeekboard / grim / wtype / btop**：各自许可证随系统包。
- **Vosk 中文模型** `vosk-model-small-cn-0.22`（Apache-2.0）：`desktop/scripts/install-preview` 在显式安装时从 `alphacephei.com` 下载，**不随仓库分发**，亦非构建依赖。语音采集为隐私敏感功能，仅在用户主动触发时本地处理。
- 字体 WenQuanYi Zen Hei、DejaVu 等按系统包许可。

### 音频驱动补丁（不发布）

原开发环境曾使用基于 Linux 内核的 **RT5659 机器驱动**（`cht_bsw_rt5659*.c`，`SPDX-License-Identifier: GPL-2.0-only`，版权归 Intel 及原作者）。该驱动**不包含在本公开仓库**，也不属于构建/安装依赖。若将来单独发布补丁，必须置于独立目录、保留上游 SPDX 与作者版权、整体遵循 GPL-2.0，不得并入本仓库的 MIT 用户态代码。
