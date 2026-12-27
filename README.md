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

- **Home** 汇集继续聆听、Daily Mix、最近播放和常用歌单。侧栏 **Search** 打开搜索页，按 **⌘K**（Windows 为 **Ctrl+K**）在当前页面[快捷搜索曲库和已启用的在线目录](docs/music-sources.md#全局搜索与录音版本)，展开同一录音可选择来源和查看音质。

- 按歌单、专辑、艺人和文件夹浏览，支持跨来源收藏、[Daily Mix 每日歌单](docs/music-sources.md#跨来源收藏与每日歌单)、播放历史和搜索历史。
- 拖入文件或文件夹即可导入，也可设置自动扫描目录和排除规则。
- 支持智能歌单，支持导入 M3U、M3U8、CSV、TXT、Apple Music 和 Spotify 歌单导出文件，可人工核对重名、缺失曲目，导出 CSV、TXT 或本地 M3U8 歌单。
- 浏览 WebDAV 上的音乐，并保存曲目、专辑和歌单供离线播放。macOS 直装版的[音乐源扩展](docs/music-source-api.md)可提供搜索、榜单、新发行、艺人和专辑页面，具体功能取决于所装扩展。

支持 CUE 分轨、缺失文件批量定位、重复歌曲审阅、曲库信息批量编辑和听歌报告。macOS 可[加密备份和迁移曲库与设置](docs/daily-listening.md#备份与迁移)。

本地曲库记录音乐文件的位置。移出歌单或停止扫描文件夹后，原文件仍保留在磁盘上。

### 播放与歌词

- 在 **Play Queue → …** 中开启 **Autoplay similar songs when the queue ends**，播完最后一首后从曲库接着播放相似歌曲。在 **Now Playing** 的预设菜单中切换输出、监听或效果预设，也可以[按歌单、专辑或流派自动应用听音方案](docs/daily-listening.md#听音方案)。

- 支持无缝播放、交叉淡化和智能过渡。智能过渡根据节拍、调性等特征选择衔接方式，详见[歌曲过渡](docs/daily-listening.md#歌曲过渡)。
- 读取 LRC、Enhanced LRC 和内嵌歌词，也可从 LRCLIB 或扩展获取歌词。支持逐字高亮、译文、读音显示和歌词时间调整。macOS 两个版本均可切换[系统音频的歌词来源](docs/daily-listening.md#系统音频的歌词来源)。
- 提供桌面歌词、菜单栏歌词、全屏和迷你播放器，可通过全局快捷键与系统媒体控件操作播放。
- 恢复上次播放位置，也可为歌曲关联本地视频，随音乐同步播放。视频默认静音。

### 音频处理

- 通过 [Signal Path](docs/daily-listening.md#播放链路与设备配置) 查看音频格式、重采样、空间渲染、插件、输出端口和设备。可保存设备专属配置，选择系统采样率、固定采样率或匹配音源，并开启高质量重采样。
- 支持 DSF 和未压缩 DFF 的 DSD 转 PCM 播放。macOS 支持独占输出，并为符合条件的独立 USB DAC 提供[单曲 DoP 直通](docs/daily-listening.md#dsd-与-dop)。
- 耳机渲染支持导入个人 SOFA 文件，可随时切回内置 MIT KEMAR。
- 加载 VST3 / AU 效果器，打开插件自带的编辑器并使用预设。插件扫描在独立进程中运行。macOS 可在 **Settings → Plug-ins** 开启插件进程隔离，分别托管新加载和恢复的插入效果。
- Studio B 的信号链按实际处理顺序显示音源、空间处理、混音、监听和输出设备。点击各环节可查看输入声道、插入效果和监听设置。信号链工具栏的 **Layout** 决定混音台和 Master 插件的声道布局，最高支持 9.1.6。旁边的 **Speakers** 或 **Headphones** 显示当前监听方式。电脑内置扬声器和外接音箱使用 Direct，耳机可以选择 Before Mix 或 After Mix。Before Mix 先用 Moonwake HRTF 渲染至双耳，再送入立体声混音台。After Mix 通过 Moonwake HRTF 或 Apple Spatial Mixer 监听 Master。在双声道设备上也可以用耳机监听 16 声道混音。
- **Source** 可在支持的电影音轨中切换，并选择 JOC 对象解码或兼容声道。**Input** 分别显示基础声道、声床和动态对象的电平。立体声、5.1 和 7.1 可在 **Spatial** 按 `4` 打开渲染控制，选择 **Upmix**，为额外的扬声器生成环境声。
- **Mixer** 为每个混音声道提供独立推子、电平表、静音与独听。Master 固定在推子区右端。选中通道后，右侧检查器同时显示前级、插入效果和八段参数均衡，点击各模块标题可单独折叠。
- 在 **Inserts** 行点击 **+** 添加插件。单击插件名在右侧调整参数，双击打开浮窗。**Rack** 可同时展开多个插件。点击通道标题旁的 **…** 设置发送，在 **Out** 行更改路由。在右侧 **Channel** 或 **Rack** 编辑参数。支持 Group、Aux、推子前后发送和插件延迟补偿。Master 在推子旁显示各路电平。多声道布局下，点击 Master 旁的 **…** 可切换到扬声器空间图或分组电平表。扬声器延时与房间均衡在 Settings → Room Calibration 中调整。
- 支持响度归一化，提供 LUFS / True Peak 仪表。每个 Visualizer 面板和独立窗口都能在 **Signal source** 中选择源输入、Master 混音或监听输出，方便并排对比。macOS 14.2 及以上可直接监听系统音频。
- 在 Studio B 顶部选择 [Spatial](docs/daily-listening.md#空间音频与声道映射)，选择原始立体声、虚拟音箱或可移动声源。点击空间图里的音箱或按 `6` 调整位置和声道映射。选择 **Objects** 可查看动态声源，支持独立信号的片段可逐对象静音、独听、调节增益和位置。
- macOS 可通过 Core Motion 或与当前蓝牙音频输出匹配的 HID 头部追踪器控制听者朝向。在 Studio B 的监听菜单中选择一种 **Headphones** 渲染方式，再打开 **Spatial → Monitor**。戴好耳机并面向前方，点击 **Track head**。按钮显示 **Tracking** 时，转动头部可改变听者朝向。点击 **Recenter** 可重新设定正前方。

对象音频需在构建时[单独启用](docs/object-audio-support.md)。选择 **Use system playback** 时，声音由系统播放器直接输出，跳过 Moonwake 的效果链、路由和校准。

### 界面与皮肤

- 在 **设置 → 外观 → 语言**（**Settings → Appearance → Language**）选择“跟随系统”、English、简体中文、日本語、한국어、Español 或 Français。macOS 也可以从 **显示 → 语言**（**View → Language**）切换。选择会立即生效并保存，播放队列和歌曲信息保持原样。
- 默认跟随系统显示语言。支持英语、简体中文、日语、韩语、西班牙语和法语，其他语言环境显示英文。修改系统语言后，重新打开 Moonwake 即可应用。维护翻译请参阅[界面本地化指南](docs/localisation.md)。
- 可切换明暗外观、调整主题色与封面背景，并选择封面、黑胶或磁带视图。
- 支持第三方皮肤，可通过 Skin API 定制布局和控件样式。

## 安装与使用

目前尚未发布安装包，需要[从源码构建](#从源码构建)。版本发布情况可查看 [GitHub Releases](https://github.com/SamKuler/Moonwake/releases)。

在 macOS 上，将 `Moonwake.app` 拖入“应用程序”即可。部分双向声卡在初始化时可能触发麦克风授权提示。硬件输入监听由 Moonwake 直接处理。

1. 将音频文件或文件夹拖入窗口。自动扫描目录在 **Settings → Music Sources → Folders** 中添加。
2. 在 Library 双击曲目播放，通过队列按钮查看待播歌曲。
3. 在 **Settings → Audio** 选择输出设备；在 **Settings → Plug-ins** 扫描效果器。
4. 歌词设置位于 **Settings → Appearance → Lyrics**，菜单栏设置位于 **Settings → Appearance → Menu Bar**。

按 **F1** 打开独立的帮助窗口，可在操作播放器时查阅快捷键、权限和音频路由。macOS 上也可以通过 **Help → Moonwake Help** 打开。同一次运行中，重新打开帮助会保留搜索词、当前主题和阅读位置。播放时听不到声音，可按 **⌘⇧I**（Windows 为 **Ctrl+Shift+I**）查看当前信号链和排查建议。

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

Moonwake 和随版本分发的内嵌辅助程序使用同一签名身份，签名时关闭在线时间戳。指定身份无法签名时构建会失败。首次使用或切换证书类型后，macOS 可能再次请求授权，详见 [Apple 对代码身份的说明](https://developer.apple.com/documentation/technotes/tn3127-inside-code-signing-requirements/)。

macOS 直装版的播放器、插件扫描器和独立插件宿主均启用 Hardened Runtime。为兼容需要动态执行内存的音频插件，这三个进程使用 [Allow Unsigned Executable Memory](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.security.cs.allow-unsigned-executable-memory) 例外。该权限对宿主进程内的所有插件生效，请只加载可信来源的插件。重新签名时分别沿用各目标的权限文件，打包前用 `scripts/verify-macos-audio-permissions.py` 核验。插件加载中断时可使用[安全启动](docs/daily-listening.md#插件恢复与安全启动)。

macOS 的 `APPSTORE` 构建启用 App Sandbox，插件扫描器和独立插件宿主继承主程序的沙箱。用户选择的音乐文件和文件夹通过[本机书签](docs/music-sources.md#本地文件夹)恢复访问。两个渠道都支持[系统播放器选择](docs/system-audio-macos.md#系统播放信息)。

CMake 会在该构建目录保存选择。用 `-DMOONWAKE_SIGNING_IDENTITY=` 清空身份后，`MOONWAKE_ADHOC_SIGN_LOCAL_BUILDS` 控制是否执行 ad hoc 签名，默认开启。

需要验证签名进程的系统权限时，在独立的 Release 构建目录配置有效签名身份并开启 `-DMOONWAKE_SIGNED_CHECKS=ON`，构建 `Moonwake`。运行 `python3 scripts/check-signed-macos.py <构建目录> <模式>`。

| 模式 | 检查内容 |
| --- | --- |
| `music` | 保持 Music 播放，检查手动选择和自动识别的曲目与进度。只读已有授权，仅输出状态和计数。 |
| `music-authorise` | 与 `music` 相同，首次使用可弹出 Music 自动化许可请求。 |
| `session` | 直装版独立检查系统媒体会话，记录播放器路径、曲目、播放状态与进度的可用性。关闭 Apple Events 回退，缺少可用曲目时返回失败。 |
| `sandbox` | 商店版跨进程恢复书签，检查原子写入、本机 WebDAV 和独立扫描器。扫描并在独立宿主中加载验收构建附带的 VST3 与系统 AU。 |
| `library` | 商店版弹出系统选择框，选择脚本生成的测试曲库，重启后通过书签再次解码测试文件。 |

验收模式使用独立的临时数据。交付前关闭 `MOONWAKE_SIGNED_CHECKS` 并重新构建，移除验收入口和测试插件。

</details>

<details>
<summary><strong>构建 Release 与 DMG</strong></summary>

以下示例将最低系统版本设为 macOS 14.0。启用对象音频时，先按[部署目标说明](docs/object-audio-packaging.md#macos-部署目标)准备 OpenObjectAudio 0.3.0 原生 SDK，再按该文档的 DMG 命令打包。

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0
cmake --build build-release --target Moonwake -j 8
./scripts/package-macos.sh build-release
```

DMG 安装镜像与 SHA256 校验文件位于 `build-release/packages/`。将镜像中的 Moonwake 拖入“应用程序”文件夹。公开分发前还需完成 Developer ID 发行签名和公证。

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

通过 **Help → Send Feedback…** 或 [Issues](https://github.com/SamKuler/Moonwake/issues) 报告问题。请说明复现步骤、预期结果和实际表现。**Export Diagnostics…** 将诊断摘要保存到本机，分享前请检查内容。GitHub 上的公开反馈和附件对所有人可见。

在 **Settings → About & Updates** 中，选择 **Privacy Policy** 阅读隐私政策，或选择 **Licences** 按组件查阅许可和署名。许可窗口中的 **Show original files** 可打开安装包随附的原始材料。macOS 的 **Help** 菜单也提供这两个独立窗口的入口。Windows 上可按 **F1**，从帮助侧栏底部打开 **Privacy** 或 **Licences**。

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
