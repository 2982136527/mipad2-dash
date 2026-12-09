# mipad2-dash

小米平板 2（`latte`）的实验性 Linux 本地仪表盘。直接通过 **DRM/KMS → GBM → EGL → OpenGL ES 2.0** 渲染，不依赖 X11、Wayland 或桌面环境。包含 CRT 风格显示、系统监控、传感器与只读诊断页面。

> **不是通用平板系统、驱动安装包或完整桌面。** 主要目标是 x86_64 小米平板 2、Debian 13、1536×2048 竖向面板。能编译不代表设备可用。请先读[兼容性边界](docs/COMPATIBILITY.md)，准备可用的本地恢复手段，再尝试启动。

## 公开版与安全默认值

这是从私人开发工程选取源码后重新建立历史的公开版本；**不带原 Git 历史、设备截图、远程部署设置、音频原始数据或内核驱动**。公开版有意收窄了功能范围：

| 功能 | 默认及支持范围 |
| --- | --- |
| 本地 CPU、内存、进程、网络计数、服务和设备诊断 | 只读；部分路径和传感器依赖 Mi Pad 2 profile |
| 屏幕渲染 | 独占 DRM；固定尺寸，不是桌面窗口程序 |
| 触摸输入 | 默认关闭；需显式指定并通过 FTSC1000 evdev 验证 |
| 天气 | 默认关闭；只接受显式坐标，HTTPS 请求 Open-Meteo；无 IP 定位 |
| 麦克风频谱 | 默认关闭；启用即持续本地采集，不是权限提示框 |
| 背光、音量写入 | 默认关闭；仅供理解风险的目标设备使用者显式启用 |
| 充电电流/上限写入 | 首版不提供，即使开启硬件控制也不会修改 |
| 本地控制 FIFO | 默认关闭；开启后仅允许服务用户访问 |
| 私人 SSH/NAS 监控、WiFi 管理、在线音乐/视频及账号登录 | 首个公开版锁定关闭，不提供环境变量开启入口；遗留代码不等于受支持功能 |

诊断页中的“终端”是状态展示，不是可执行命令的 shell。缺失传感器会降低功能；电池估算针对原开发设备的特殊情况，**不是准确电量计或充电安全保障**。

## 1. 编译（目标设备或 Linux x86_64）

Debian 13 安装依赖；不要在 macOS 上编译后把 Mach-O 文件复制到平板：

```bash
sudo apt-get update
```

```bash
sudo apt-get install --no-install-recommends build-essential pkg-config python3 libdrm-dev libegl-dev libgles-dev libgbm-dev libfreetype-dev libjpeg-dev libpng-dev zlib1g-dev fonts-wqy-zenhei
```

先检查编译依赖，再编译和运行离线测试：

```bash
python3 -I scripts/doctor.py --build
```

```bash
make
```

```bash
make check
```

构建通过 `pkg-config` 找到头文件和库，不写死 `/usr/include`。`CC`、`PKG_CONFIG` 应为单个可执行程序名/路径，不是 shell 表达式。

## 2. 先做只读预检

```bash
sudo python3 -I scripts/doctor.py --runtime
```

预检不会联网、录音、取得 DRM master、停桌面、解绑 fbcon 或写硬件。退出 `0` 只表示所检查的静态条件通过；`1` 表示至少一个必需条件失败。警告不一定阻止本地显示，但必须阅读。

**预检不能证明 EGL 初始化、显示接管、触摸/音频或传感器实际成功。** 程序启动时还会验证 DRM master、显示尺寸及配置。无显示设备的容器应通过 `--build`，而 `--runtime` 失败是正常且正确的。

## 3. 安装文件，不自动启动

先演练，或在非 root 的临时目录检查布局：

```bash
python3 -I scripts/install.py --dry-run
```

```bash
make install DESTDIR="$PWD/.build/stage"
```

确认后在目标 Linux 上安装：

```bash
sudo python3 -I scripts/install.py
```

安装器只放置程序、doctor、文档、systemd 单元和私有配置；**不启动、不 enable、不 reload 服务，不修改驱动、fbcon、音频 mixer、网络或充电设置**。现有配置绝不覆盖。已安装的不同版本需先备份，再显式使用 `--replace`；普通文件写入失败会尝试恢复旧内容，不承诺断电级事务。

默认二进制位于 `/usr/local/bin/`，配置位于 `/etc/mipad2-dash/config.env`（`0600`），配置目录 `0700`。已有配置或目录 owner/权限不安全时，安装器保留内容并拒绝安装；不会悄悄覆盖或修改权限。默认状态目录 `/var/lib/mipad2-dash`、运行目录 `/run/mipad2-dash` 由 systemd 以 `0700` 创建。

## 4. 配置并手动试运行

编辑配置，仅使用样例中的 `KEY=VALUE` 语法；它不是可执行脚本，不支持 shell 展开。环境变量可用于前台运行；systemd 服务读取安装后的配置文件。敏感位置、网络或账号数据不要提交到仓库。

```bash
sudoedit /etc/mipad2-dash/config.env
```

默认触控路径为空。用系统的输入设备信息和 `/dev/input/by-path/` 找到实际 FTSC1000 触摸屏的稳定链接，将其填入 `MIPAD_TOUCH_DEVICE`；**不要照抄别人设备上的 `event5`**。触摸初始化还会检查名称、ABS 能力和范围。

在目标设备上重新检查安装后的配置：

```bash
sudo /usr/local/bin/mipad2-dash-doctor --runtime
```

确认没有桌面/另一个 DRM master 占用目标显卡，且有可用恢复控制台或自己管理的 SSH。先临时启动，不立即设为开机启动：

```bash
sudo systemctl daemon-reload
```

```bash
sudo systemctl start mipad-gpu.service
```

```bash
sudo systemctl status mipad-gpu.service
```

```bash
sudo journalctl -u mipad-gpu.service -b --no-pager
```

成功确认显示、停止恢复行为后，再按需设置开机启动：

```bash
sudo systemctl enable mipad-gpu.service
```

本项目不会自动停止显示管理器或解绑 fbcon。发生 DRM 冲突时应停止并诊断，而不是盲目写 sysfs；见[兼容性文档](docs/COMPATIBILITY.md)。

## 可选功能

所有布尔开关只接受 `0` / `1`，默认 `0`。安装/预检本身不触发这些功能。

- **天气**：安装 `curl` 和 `ca-certificates`；设置 `MIPAD_ENABLE_WEATHER=1` 和有效的 `MIPAD_WEATHER_LATITUDE`、`MIPAD_WEATHER_LONGITUDE`。启动后会将坐标发送给 Open-Meteo，粗略坐标通常已足够。没有自动定位或默认私人城市。
- **麦克风**：安装 `alsa-utils`，先人工验证卡号及 RT5659 mixer 通路，再设置 `MIPAD_ENABLE_MICROPHONE=1`。启用后会持续从设备采集用于本地频谱；不要在不知情的环境启用。公开安装不附带自动 mixer 修改或内核补丁。
- **硬件控制**：`MIPAD_ENABLE_HARDWARE_CONTROL=1` 仅允许设备专用背光、音量和自动亮度写操作。路径和范围不是跨设备安全参数；其他设备上不要启用。**充电写控制已从首版移除**，避免限流设置在停止/重启后残留。
- **控制 FIFO**：`MIPAD_ENABLE_CONTROL_FIFO=1`，节点位于私有运行目录，权限 `0600`。控制接口不适合作为网络 API，也不应开放给普通本地用户。

重启服务才会读取配置变更。更详细的隐私和特权边界见 [SECURITY.md](SECURITY.md)。

## 停止、更新与卸载

先优雅停止；不要用 `SIGKILL` 中断音频采集。设备音频驱动异常时强杀不保证可恢复。

```bash
sudo systemctl disable --now mipad-gpu.service
```

卸载前演练，再运行：

```bash
sudo python3 -I scripts/install.py --uninstall --dry-run
```

```bash
sudo python3 -I scripts/install.py --uninstall
```

```bash
sudo systemctl daemon-reload
```

卸载按安装清单与 SHA-256 校验已安装文件，遇到手改文件、symlink 或无有效清单会拒绝；**不删除配置、状态、数据或用户启用的 systemd 链接**。请先执行 disable。自定义 `--prefix` / `--destdir` 安装时，卸载须传入相同参数。

更新前保留旧二进制、单元及配置备份；停止服务，编译检查后显式执行 `sudo python3 -I scripts/install.py --replace`，再 reload 并手动启动。恢复旧版时安装先前验证的源码/备份并恢复原配置；安装器不承诺断电或设备驱动故障后的自动回滚。

## 开发与许可证

- [兼容性与验证矩阵](docs/COMPATIBILITY.md)
- [首次公开版本验证记录](docs/VALIDATION.md)
- [贡献约定](CONTRIBUTING.md)
- [安全与隐私](SECURITY.md)
- [第三方与驱动边界](THIRD_PARTY.md)

用户态源码采用 [MIT License](LICENSE)。原开发目录中的 GPL 内核驱动不包含在此公开版本，也不是安装依赖；系统驱动、字体、Mesa 和其他依赖保留各自许可证。

## 桌面套件（Wayland / Wayfire，`desktop/`）

`desktop/` 是同一台小米平板 2（设备代号 `latte`，故内部命名保留 `latte-shell`/`latte-decor`）上的实验性 Wayland 桌面：Wayfire 0.9 + 自研 `latte-decor` 服务端装饰（玻璃标题栏/左侧红黄绿/顶部圆角），Qt 6.6+ 与 LayerShellQt 实现的玻璃 Shell（顶栏/小组件/Dock/文件管理器/键盘），配合 `foot`、`thunar`、`squeekboard`。它与上面的 DRM 直渲仪表盘是两个独立前端，可单独安装。

> 设备代号 `latte` 只是机型来源说明，不含个人信息。

### 依赖（Debian 13，x86_64）

```bash
sudo apt-get install --no-install-recommends \
  sway swaybg wayfire squeekboard foot thunar mousepad xdg-user-dirs grim wayland-utils libnotify-bin \
  qt6-base-dev qt6-declarative-dev qt6-wayland qt6-svg-plugins layer-shell-qt \
  liblayershellqtinterface-dev qml6-module-qtquick qml6-module-qtquick-controls \
  qml6-module-qtquick-layouts qml6-module-qtquick-window qml6-module-qtquick-effects \
  qml6-module-qtqml-workerscript libglib2.0-dev cmake ninja-build pkg-config wayfire-dev \
  adwaita-icon-theme fonts-dejavu-core fonts-wqy-zenhei
```

### 预检（只读）

```bash
python3 scripts/preflight        # 0=通过 1=硬性不满足 2=仅警告
```

### 构建与安装

```bash
cmake -S desktop -B desktop/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build desktop/build -j2
sudo desktop/scripts/install-preview      # 安装到 /opt/mipad-desktop，不启用任何服务
```

### 运行（带超时回滚）

桌面预览必须在真实 Wayland/DRM 环境、以带超时回滚的监管方式启动，避免停留在无监管会话：

```bash
sudo desktop/scripts/trial-desktop <用户名> 3600   # 1 小时后自动回滚
```

`latte-rounding` 圆角插件会在真机上卡死，**未包含在本发行版中，请勿从旧版本复制进来启用**。

掉线自愈（Wi-Fi 看门狗、NetworkManager 掉线重启网络等）为设备专属运维，不在本仓库内提供；本项目只交付桌面与仪表盘本身，不修改系统网络配置。
