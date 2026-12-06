# macOS 系统音频与虚拟设备

Moonwake 可通过 macOS 14.2 起的 Process Tap 捕获系统音频。需要向其他音频软件提供虚拟输出设备时，可单独构建 `MoonwakeVirtual.driver`：设备名称为 **Moonwake 2ch**，提供双声道输入与输出，bundle ID 为 `com.samkuler.moonwake.virtual-audio`。音频软件写入该设备的输出后，Moonwake 从同一设备的输入读取音频，再经过效果链送往实体播放设备。

## 麦克风权限

Moonwake 通过同一个应用播放音频和监听硬件输入。部分 USB 声卡同时提供输入和输出，macOS 可能在首次初始化设备时询问麦克风权限。普通播放使用输出声道。选中麦克风或声卡输入并开始监听后，Moonwake 才将输入信号送入效果链。

如需恢复硬件监听，请在“系统设置 → 隐私与安全性 → 麦克风”中允许 Moonwake，然后重新开始监听。**System audio** 使用独立的系统音频录制权限。

## 系统播放信息

选择 **System audio** 后，Listening 显示系统当前媒体会话发布的曲名、艺人、专辑、封面与播放时间。媒体控制条按源播放器发布的能力提供上一曲、播放／暂停、下一曲和进度定位，命令交由源播放器执行。音频处理的启动、停止、音量和效果链继续由 Moonwake 管理。麦克风与其他硬件输入显示各自的输入信息。

macOS 的系统播放信息来自 [MediaRemote Adapter](https://github.com/ungive/mediaremote-adapter)。它依赖私有 MediaRemote API，macOS 更新可能影响可用性。源播放器未发布信息、会话结束或读取失败时，界面显示 **Live input**；音频监听仍可单独使用。曲名、封面和进度以源播放器发布的内容为准。

系统播放信息目前仅在 macOS 的实时输入中提供；Windows 与 Linux 显示 **Live input**。

## 构建开发包

准备完整 Xcode 及其命令行工具，在仓库根目录运行：

```sh
./scripts/build-virtual-audio-macos.sh
# 可指定独立输出目录
./scripts/build-virtual-audio-macos.sh /tmp/moonwake-virtual-audio
```

默认产物位于 `build-virtual-audio-macos/`：

- `MoonwakeVirtual.driver`：Apple Silicon / Intel 通用 HAL 驱动，最低部署目标为 macOS 12.0，采用 ad-hoc 签名。
- `MoonwakeVirtual-0.6.0-developer.pkg`：开发用安装包，安装目标为 `/Library/Audio/Plug-Ins/HAL/MoonwakeVirtual.driver`。
- 固定版本的上游源码压缩包、GPL 许可证、`rebuild/` 内的构建脚本与本文，以及 `SHA256SUMS`。
- `xcodebuild.log`：驱动构建日志。

虚拟驱动单独构建，运行上述脚本时会下载上游源码。脚本通过 SHA256 校验上游压缩包，以 Xcode 参数定制设备名称、bundle ID 和双声道配置，并在构建产物中替换图标及工厂 UUID；上游 C 源码保持原样。重现构建配置需同时保留 Xcode 与 SDK 版本；编译器版本和签名时间会影响产物字节。

产物检查：

```sh
codesign --verify --deep --strict --verbose=2 build-virtual-audio-macos/MoonwakeVirtual.driver
lipo -info build-virtual-audio-macos/MoonwakeVirtual.driver/Contents/MacOS/MoonwakeVirtual
pkgutil --payload-files build-virtual-audio-macos/MoonwakeVirtual-0.6.0-developer.pkg
(cd build-virtual-audio-macos && shasum -a 256 --check SHA256SUMS)
```

## 安装与路由

该安装包用于本地开发。驱动采用 ad-hoc 签名，pkg 处于未签名状态；公开分发需完成 Developer ID 签名、公证及目标 macOS 上的加载验证。安装包仅包含驱动文件，没有安装后脚本；安装完成后重启 macOS，使 CoreAudio 加载设备。

安装 HAL 驱动会写入系统 `/Library`，需要管理员权限。构建脚本只生成安装包，安装后请手动重启并选择设备。

完成安装并重启后：

1. 在 Moonwake 选择实体扬声器、耳机或音频接口作为播放输出。
2. 将 Moonwake 的实时音频输入设为 **Moonwake 2ch**。
3. 将发送应用的输出或 macOS 声音输出设为 **Moonwake 2ch**，启动 Moonwake 实时输入。

实体输出设备负责最终监听。Moonwake 退出、停止实时输入或失去设备连接时，虚拟驱动仍可作为系统输出存在，此时发送音频的监听会中断；将系统声音输出切回实体设备即可恢复。将 Moonwake 的最终输出指向同一个虚拟设备会形成反馈回路。双声道虚拟输入可送入 Moonwake 的多声道效果总线；新增扬声器声道按应用的路由规则处理。

移除时，删除 `/Library/Audio/Plug-Ins/HAL/MoonwakeVirtual.driver` 并重启 macOS。

## 上游与许可证

系统播放信息使用的 MediaRemote Adapter 固定于提交 `0e82bf1c44ec39554fbfc402ec88a48c6ae2a0fd`，采用 BSD-3-Clause 许可证，源码随仓库提供。

驱动基于 [Existential Audio BlackHole v0.6.0](https://github.com/ExistentialAudio/BlackHole/tree/79cd37dda712e215a28301529955210213df6bd7)，固定提交：

```text
79cd37dda712e215a28301529955210213df6bd7
SHA256 d05ef0484ae2229ad838d258453a4aec4589293bd44bba6333882941412e4c9e
```

[官方定制说明](https://github.com/ExistentialAudio/BlackHole/blob/79cd37dda712e215a28301529955210213df6bd7/README.md#customizing-blackhole)提供名称、bundle ID、图标及声道数的编译参数。[该版本许可证](https://github.com/ExistentialAudio/BlackHole/blob/79cd37dda712e215a28301529955210213df6bd7/LICENSE)为 GPL-3.0，第 13 节允许与 AGPL-3.0 作品组合，同时保留 GPL 部分的许可证义务。Moonwake 应用维持 AGPL-3.0，虚拟驱动保留 GPL-3.0、上游版权与许可证。分发二进制时，应同时提供对应源码、构建脚本和修改说明；构建输出包含这些材料。Moonwake 命名与图标用于区分定制版本。
