<p align="center">
  <img src="Resources/AppIcon.svg" width="96" height="96" alt="Moonwake 应用图标">
</p>

<h1 align="center">Moonwake</h1>

<p align="center">
  <strong>音乐播放器 · 多声道音频处理 · VST3 / AU 效果器宿主</strong><br>
  by Sam Kuler
</p>

<p align="center">
  <a href="#安装与使用">安装与使用</a> ·
  <a href="#功能">功能</a> ·
  <a href="#从源码构建">从源码构建</a> ·
  <a href="#文档与扩展">文档与扩展</a> ·
  <a href="https://github.com/SamKuler/Moonwake/issues">反馈问题</a>
</p>

Moonwake 是一款音乐播放器，可以播放本地文件和 WebDAV 上的音乐，通过扩展接入在线音乐来源，也可以加载 VST3 / Audio Unit 效果器来处理声音。

**Listening A** 显示封面、歌词和播放控件；**Studio B** 提供效果链、音频仪表和声道路由。切换时音乐继续播放，进度和队列保持不变。

项目仍在开发中。macOS 可构建 Apple Silicon 和 Intel 版本；Windows 版仍需实机验证。

## 功能

### 曲库与来源

- 按歌单、专辑、艺人和文件夹浏览，支持收藏、播放历史和搜索历史。
- 拖入文件或文件夹即可导入，也可设置自动扫描目录和排除规则。
- 支持智能歌单，支持导入 M3U、M3U8、CSV、TXT、Apple Music 和 Spotify 歌单导出文件，并可导出本地 M3U8 歌单。
- 浏览 WebDAV 上的音乐，并保存曲目、专辑和歌单供离线播放。在线音乐扩展可提供搜索、榜单、新发行、艺人和专辑页面，具体功能取决于所装扩展。

本地曲库记录音乐文件的位置。移出歌单或停止扫描文件夹后，原文件仍保留在磁盘上。

### 播放与歌词

- 支持无缝播放、交叉淡化和智能过渡。智能过渡根据节拍、调性等特征选择衔接方式，详见[歌曲过渡](docs/daily-listening.md#歌曲过渡)。
- 读取 LRC、Enhanced LRC 和内嵌歌词，也可从 LRCLIB 或扩展获取歌词。支持逐字高亮、译文、读音显示和歌词时间调整。
- 提供桌面歌词、菜单栏歌词、全屏和迷你播放器，可通过全局快捷键与系统媒体控件操作播放。
- 恢复上次播放位置，也可为歌曲关联本地视频，随音乐同步播放。视频默认静音。

### 音频处理

- 加载 VST3 / AU 效果器，打开插件自带的编辑器并使用预设。插件扫描在独立进程中运行。
- 提供 17 种输出布局，最多 16 声道，包括 Stereo、5.1、5.1.2 和 7.1.2；实际可用声道取决于音频设备和插件。
- Studio B 的 **Input** 显示解码后的源声道，**Output** 为每个输出声道提供独立推子、电平表、静音与独听。右侧 Master 显示混音结果。点击轨名下的频响曲线可调整前级、极性和五段参数均衡。
- 在轨名旁的 **…** 菜单中添加插入效果、设置发送或更改路由。**Racks → Show all controls** 可展开常用参数和添加按钮。支持 Group、Aux、推子前后发送和插件延迟补偿。Master 同时显示指针表和各路电平。扬声器延时与房间均衡在 Settings → Room Calibration 中调整。
- 支持响度归一化，提供 LUFS / True Peak 仪表。每个 Visualizer 面板和独立窗口都能在 **Signal source** 中选择处理前的输入或 Master 输出，可并排对比。macOS 14.2 及以上可直接监听系统音频。
- 在 Studio B 顶部选择 [Spatial](docs/daily-listening.md#空间音频与声道映射)，选择原始立体声、虚拟音箱或可移动声源。**Edit speakers** 可调整音箱方向、虚拟声道分配和设备输出端口。
- macOS 支持用 LinkBuds S 和兼容的 AirPods 控制听者朝向。选中耳机作为 Stereo 输出，在 Spatial 选择 **Virtual pair** 或开启 **Headphones**。戴好两只耳机并面向前方，点击 **Track head**。需要重新设定正前方时点击 **Recenter**。

对象音频需在构建时[单独启用](docs/object-audio-support.md)。选择 **Use system playback** 时，声音由系统播放器直接输出，跳过 Moonwake 的效果链、路由和校准。

### 界面与皮肤

- 可切换明暗外观、调整主题色与封面背景，并选择封面、黑胶或磁带视图。
- 支持第三方皮肤，可通过 Skin API 定制布局和控件样式。

## 安装与使用

目前尚未发布安装包，需要[从源码构建](#从源码构建)。版本发布情况可查看 [GitHub Releases](https://github.com/SamKuler/Moonwake/releases)。

在 macOS 上，将 `Moonwake.app` 拖入“应用程序”即可。部分双向声卡在初始化时可能触发麦克风授权提示。硬件输入监听由 Moonwake 直接处理。

1. 将音频文件或文件夹拖入窗口。自动扫描目录在 **Settings → Music Sources → Folders** 中添加。
2. 在 Library 双击曲目播放，通过队列按钮查看待播歌曲。
3. 在 **Settings → Audio** 选择输出设备；在 **Settings → Plug-ins** 扫描效果器。
4. 歌词设置位于 **Settings → Appearance → Lyrics**，菜单栏设置位于 **Settings → Appearance → Menu Bar**。

详细操作见[日常聆听](docs/daily-listening.md)和[音乐来源](docs/music-sources.md)。

## 从源码构建

macOS 构建需要 **Xcode Command Line Tools、CMake 3.22+ 和 C++20 编译器**。JUCE **9.0.6** 由固定版本的 Git submodule 提供。

```sh
git clone --recurse-submodules https://github.com/SamKuler/Moonwake.git
cd Moonwake
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j 8
open build/Moonwake_artefacts/Debug/Moonwake.app
```

已有仓库可运行 `git submodule update --init --recursive` 下载依赖。

<details>
<summary><strong>在 macOS 开发构建间保留隐私授权</strong></summary>

默认的 ad hoc 签名随程序内容变化，重新编译后 macOS 可能再次请求麦克风等权限。日常开发可为同一构建目录固定一个签名身份。先列出本机可用的身份，再将示例中的占位符替换为 Apple Development 或 Developer ID Application 证书的完整名称或 40 位 SHA-1 指纹。

```sh
security find-identity -v -p codesigning
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug \
    -DMOONWAKE_SIGNING_IDENTITY="<证书完整名称或 SHA-1 指纹>"
cmake --build build --target Moonwake -j 8
ctest --test-dir build -R '^MoonwakeBundleSignature' --output-on-failure
```

Moonwake、两个内嵌辅助程序和启用的 MediaRemoteAdapter 使用同一签名身份，签名时关闭在线时间戳。指定身份无法签名时构建会失败。首次使用或切换证书类型后，macOS 可能再次请求授权，详见 [Apple 对代码身份的说明](https://developer.apple.com/documentation/technotes/tn3127-inside-code-signing-requirements/)。

CMake 会在该构建目录保存选择。用 `-DMOONWAKE_SIGNING_IDENTITY=` 清空身份后，`MOONWAKE_ADHOC_SIGN_LOCAL_BUILDS` 控制是否执行 ad hoc 签名，默认开启。

</details>

<details>
<summary><strong>构建 Release 与 DMG</strong></summary>

以下示例将最低系统版本设为 macOS 14.0。启用对象音频时，先按[部署目标说明](docs/object-audio-packaging.md#macos-部署目标)构建配套的 OpenObjectAudio 与 FFmpeg，再按该文档的 DMG 命令打包。

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0
cmake --build build-release --target Moonwake -j 8
./scripts/package-macos.sh build-release
```

DMG 安装镜像与 SHA256 校验文件位于 `build-release/packages/`。将镜像中的两个应用一起拖入“应用程序”文件夹。公开分发前还需完成 Developer ID 发行签名和公证。

</details>

<details>
<summary><strong>运行测试</strong></summary>

```sh
ctest --test-dir build --output-on-failure
```

UI 测试会打开窗口并切换焦点，请在专用、已解锁的桌面会话或 CI 桌面运行。皮肤验证命令见 [Skin API 文档](docs/skin-api/README.md#验证-sdk)，开发约定见 [AGENTS.md](AGENTS.md)。

</details>

<details>
<summary><strong>Windows 构建</strong></summary>

Windows 支持 VST3，Audio Unit 仅适用于 macOS。音频后端包括 WASAPI，当前未启用 ASIO。设备播放、实时输入及第三方插件兼容性仍需实机验证。

在安装 Visual Studio 2022 的“使用 C++ 的桌面开发”组件和 Windows 10/11 SDK（含 C++/WinRT 头文件）后，可使用 PowerShell 构建 x64 版本：

```powershell
git submodule update --init --recursive
cmake -S . -B build-windows -G "Visual Studio 17 2022" -A x64
cmake --build build-windows --config Debug --parallel 8
ctest --test-dir build-windows -C Debug --output-on-failure
& .\build-windows\Moonwake_artefacts\Debug\Moonwake.exe
```

构建会把插件扫描程序 `MoonwakePluginScanner.exe` 和第三方许可证复制到 `Moonwake.exe` 所在目录，移动或分发应用时请一并保留。

重新构建前请退出对应版本的 Moonwake，以免可执行文件被锁定。

实时输入需要自行安装虚拟音频线，以其 WASAPI 录音端点作为输入，并选择独立的实体音频设备作为输出。输入与输出共用设备或无法确认两者独立时，应用会要求重新选择，因此同一声卡的全双工监听也受限制。Moonwake 目前未提供 Windows 虚拟音频驱动。

应用会在当前用户的开始菜单 Programs 目录创建 `Moonwake/Moonwake.lnk` 快捷方式，供系统媒体面板识别应用。删除便携版时可一并删除该快捷方式。

</details>

## 文档与扩展

| 内容 | 文档 |
|---|---|
| 桌面歌词、快捷键、搜索、歌曲过渡与关联视频 | [日常聆听](docs/daily-listening.md) |
| WebDAV、在线目录、来源配对与音频缓存 | [音乐来源](docs/music-sources.md) |
| 编写音乐来源扩展 | [Music Source API](docs/music-source-api.md) |
| 定制布局、控件样式与皮肤包 | [Skin API 开发者指南](docs/skin-api/SKIN_DEVELOPER_GUIDE.md) |
| 校验第三方皮肤 | [完整示例](docs/skin-api/examples/CompleteThirdParty/) · [Schema](docs/skin-api/schema/) · [错误码](docs/skin-api/ERROR_CODES.md) |
| 系统监听与虚拟音频设备 | [macOS 系统音频](docs/system-audio-macos.md) |
| 对象音频支持、构建选项与许可证 | [支持范围](docs/object-audio-support.md) · [构建与打包](docs/object-audio-packaging.md) |

## 数据存储

播放状态、歌单、设置和缓存保存在：

- **macOS**：`~/Library/Application Support/Moonwake/`
- **Windows**：`%APPDATA%\Moonwake\`

可以调整在线音频缓存设置、关闭在线歌词查找。搜索历史支持单条删除、全部清空和暂停记录。

## 反馈与贡献

通过 [Issues](https://github.com/SamKuler/Moonwake/issues) 报告问题，请附上系统版本、设备或插件信息、复现步骤和日志。公开日志前请移除凭据和私人路径。

提交贡献前请阅读 [CONTRIBUTING.md](CONTRIBUTING.md) 和 [CLA.md](CLA.md)。

## 许可

Copyright © 2026 Sam Kuler。

Moonwake 的程序源码、测试和内置皮肤以 [GNU Affero General Public License v3.0 only](LICENSE)（`AGPL-3.0-only`）发布。第三方依赖各自遵循其许可证；分发包含 JUCE 的构建产物时，还须遵守 [JUCE 的许可条款](https://github.com/juce-framework/JUCE/blob/9.0.6/LICENSE.md)。

项目许可证不授予 `Moonwake` 名称、应用图标或 `com.samkuler.moonwake` 品牌标识的商标使用权；未经授权不得将第三方构建以官方名义或原品牌标识上架商店分发。

Skin API 文档、Schema 和示例包分别使用以下许可证：

- `docs/skin-api/` 中的说明文档使用 [CC BY 4.0](docs/skin-api/LICENSE)。
- `docs/skin-api/schema/` 中的 JSON Schema 使用 [MIT](docs/skin-api/schema/LICENSE)。
- `docs/skin-api/examples/CompleteThirdParty/` 示例包使用 [MIT](docs/skin-api/examples/CompleteThirdParty/LICENSE)。

第三方皮肤不因使用 Skin API 而自动采用 Moonwake 的许可证；其作者应在皮肤 manifest 中声明自己有权使用的许可证。

---

<p align="center">Moonwake — by Sam Kuler</p>
