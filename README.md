<p align="center">
  <img src="Resources/AppIcon.svg" width="96" height="96" alt="Moonwake 应用图标">
</p>

<h1 align="center">Moonwake</h1>

<p align="center">
  <strong>音乐播放器 · 多声道音频处理 · VST3 / AU 效果器宿主</strong><br>
  macOS 优先 · by Sam Kuler
</p>

<p align="center">
  <a href="#安装与使用">安装与使用</a> ·
  <a href="#功能">功能</a> ·
  <a href="#从源码构建">从源码构建</a> ·
  <a href="#文档与扩展">文档与扩展</a> ·
  <a href="https://github.com/SamKuler/Moonwake/issues">反馈问题</a>
</p>

Moonwake 是 macOS 优先的音乐播放器，支持本地文件、WebDAV、在线来源扩展和 VST3 / Audio Unit 效果器。

**Listening A** 用于播放、封面和歌词；**Studio B** 用于效果链、仪表和声道路由。切换工作区保留播放进度和队列。

当前版本 **0.13.0**，处于开发阶段。macOS 支持 Apple Silicon 和 Intel 构建；Windows 适配仍在验证中。

## 功能

### 曲库与来源

- 按歌单、专辑、艺人和文件夹浏览，支持收藏、播放历史和搜索历史。
- 拖放导入、文件夹增量扫描、排除规则、智能歌单和 M3U/M3U8 导入导出。
- WebDAV 与在线来源扩展。搜索、榜单、新发行、艺人和专辑浏览取决于扩展提供的接口。

本地曲库引用原文件，移出歌单或停止扫描文件夹不会删除音乐。

### 播放与歌词

- 无缝播放、交叉淡化和智能过渡。智能过渡使用节拍、调性及音频特征选择方案，分析条件不足时回退。
- LRC、Enhanced LRC、内嵌歌词、LRCLIB 和扩展歌词；支持逐字高亮、译文、读音和时间偏移。
- 桌面歌词、菜单栏歌词、全屏、mini 播放器、全局快捷键和系统媒体控制。
- 播放位置恢复，以及与音乐同步的本地视频窗口。视频默认静音。

### 音频处理

- VST3 / AU 效果链、原生插件编辑器和预设。插件扫描在独立进程中执行。
- 17 种输出布局，最多 16 声道，包括 Stereo、5.1、5.1.2 和 7.1.2；可用声道受设备和插件限制。
- 全总线、单声道或声道对效果处理，配合延迟补偿、逐声道增益、Mute / Solo 和扬声器校准。
- 响度归一化、LUFS / True Peak 仪表和输出分析。macOS 14.2 及以上支持直接监听系统音频。

对象音频是[可选构建功能](docs/object-audio-support.md)。**Use system playback** 使用平台播放器输出，旁路 Moonwake 的效果链、路由和校准。

### 界面与皮肤

- 明暗外观、主题色、封面背景，以及封面、黑胶和磁带视图。
- 声明式 Skin API，可定制布局和控件样式，支持第三方皮肤与 Foundation 回退。

## 安装与使用

公开安装包尚未发布。发布后可从 [GitHub Releases](https://github.com/SamKuler/Moonwake/releases) 下载；目前可[从源码构建](#从源码构建)。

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

已有仓库可运行 `git submodule update --init --recursive` 补齐依赖。构建产物保存在忽略的 `build/`、`build-*` 目录。

<details>
<summary><strong>构建 Release 与 DMG</strong></summary>

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target Moonwake -j 8
./scripts/package-macos.sh build-release
```

安装镜像与 SHA256 文件位于 `build-release/packages/`。本地构建默认使用 ad-hoc 签名；正式站外分发需使用 Developer ID 签名并完成 Apple 公证。打包脚本验证应用签名、保留内嵌 helper 与许可证，并校验生成的 DMG。

</details>

<details>
<summary><strong>运行测试与验证皮肤</strong></summary>

```sh
ctest --test-dir build --output-on-failure
./build/MoonwakeSkinTool validate docs/skin-api/examples/CompleteThirdParty
./build/MoonwakeSkinTool verify-docs \
  --guide docs/skin-api/SKIN_DEVELOPER_GUIDE.md \
  --example docs/skin-api/examples/CompleteThirdParty
```

原生 UI 测试需要已解锁的桌面，会打开测试窗口并切换焦点，适合独立交互会话或 CI 桌面。多个 `--filter` 可在同一会话中运行相关用例。已确认使用纯逻辑或合成 peer 的用例可使用 `--background-filter`，省略入口的原生窗口激活：

```sh
./build/MoonwakeTests.app/Contents/MacOS/MoonwakeTests --background-filter AutoSaveScheduler --background-filter "Search history"
./build/MoonwakeTests.app/Contents/MacOS/MoonwakeTests --filter DailyListeningSettings --filter LyricsAppearancePanel
```

测试使用独立的临时配置目录，路径记录在日志中。`--background-filter` 仅影响测试入口，具体用例内的原生窗口与焦点操作仍需交互会话。

修改 Skin API 后，用 `./build/MoonwakeSkinTool schema --output-dir docs/skin-api/schema --force` 同步生成 Schema。完整开发约定见 [AGENTS.md](AGENTS.md)。

</details>

<details>
<summary><strong>分发通道与依赖许可</strong></summary>

CMake 提供以下构建开关以区分开源分发与官方 Mac App Store 商业构建：

- `-DMOONWAKE_DISTRIBUTION_CHANNEL=OPENSOURCE|APPSTORE`（默认 `OPENSOURCE`）：
  - `OPENSOURCE`：按 `AGPL-3.0-only` 构建，随包附带 JUCE provenance、补丁记录及上游 `LICENSE.md`。
  - `APPSTORE`：用于维护者依据自有版权及已取得的贡献和第三方授权制作的官方商业 / Mac App Store 构建，JUCE 的使用须符合适用的 JUCE EULA（包括符合资格的 Starter 档位）。该模式强制禁止 `MOONWAKE_OBJECT_AUDIO=ON`，默认剥离 `mediaremote-adapter`，包内采用 [APPSTORE_THIRD_PARTY_NOTICES.md](Resources/Licenses/APPSTORE_THIRD_PARTY_NOTICES.md)（`THIRD_PARTY_NOTICES.md`）。
- `-DMOONWAKE_BUNDLE_MEDIAREMOTE_ADAPTER=AUTO|ON|OFF`（默认 `AUTO`）：`OPENSOURCE` 下默认启用 `mediaremote-adapter`；`APPSTORE` 下默认关闭，避免打包调用私有 `MediaRemote` 框架的子进程脚本。

两个通道均在 `licenses/juce-dependencies/` 保留固定 JUCE 源码中的依赖版权与许可原文；开源通道另外保留 `licenses/juce/` provenance。构建复用同一目录切换通道时会更新相应材料。`MoonwakeDistributionBundle` 核对依赖原文的文件集合与 SHA-256，`MoonwakeDistributionNotices` 验证通道往返切换和陈旧文件清理。

</details>

<details>
<summary><strong>Windows 构建与验证范围</strong></summary>

macOS 是优先验证平台。Windows 已加入平台格式选择、扫描 helper 部署、文件读取及系统媒体控制适配。设备播放和第三方 VST3 插件兼容性仍需在目标机器上验证。

实时输入使用已安装虚拟音频线的 WASAPI 录音端点，并输出到独立的实体监听设备。路由检查依赖驱动公开的端点、适配器和物理连接信息；共享设备或身份不明确时会提示重新选择。同一实体声卡的全双工监听也受该隔离策略限制。Windows 原生输入与路由校验尚待目标主机构建和实机验收；独立的 Moonwake Windows 虚拟驱动尚未提供。

在安装 Visual Studio 2022 的“使用 C++ 的桌面开发”组件和 Windows 10/11 SDK（含 C++/WinRT 头文件）后，可使用 PowerShell 构建 x64 版本：

```powershell
git submodule update --init --recursive
cmake -S . -B build-windows -G "Visual Studio 17 2022" -A x64
cmake --build build-windows --config Debug --parallel 8
ctest --test-dir build-windows -C Debug --output-on-failure
& .\build-windows\Moonwake_artefacts\Debug\Moonwake.exe
```

构建会把 `MoonwakePluginScanner.exe` 和第三方许可证复制到 `Moonwake.exe` 所在目录。移动或分发应用时应保留这些文件；扫描始终在独立 helper 进程中执行。`MoonwakeScannerDeployment` 测试检查 helper 副本与当前构建一致，并验证它能启动。

重建前请退出正在运行的同一配置应用，避免 Windows 锁定可执行文件。UI 测试需要已解锁的交互式桌面，会创建并激活原生测试窗口；不要同时运行多个 UI 测试进程。文件别名测试在 Windows 使用硬链接和目录 junction，无需管理员权限；访问拒绝测试只修改临时夹具目录的 ACL，结束时恢复原权限。macOS 保留符号链接和 POSIX 权限测试。

Windows 使用 VST3；Audio Unit 只在 macOS 注册，Windows 的 AU 开关不可用，扫描范围中不提供 AU。默认扫描目录由 JUCE 提供，包含 `%LOCALAPPDATA%\Programs\Common\VST3` 和当前进程对应的 `%ProgramFiles%\Common Files\VST3`；其他位置可在 Settings → Plug-ins 添加。已有缓存中的不支持格式保留为不可用记录。

Windows 构建沿用 JUCE 的默认音频后端配置，包括 WASAPI；当前未启用 ASIO。Windows 的音频设备、驱动缓冲和多声道输出能力需要在目标设备上验证。

实时输入期间，系统媒体控制权保留给提供音频的音乐软件。Moonwake 的启动／停止处理由应用内监听条控制；切回音乐库后恢复歌曲媒体会话与系统切歌键。

Windows 系统媒体控制使用 [SMTC 的桌面窗口接口](https://learn.microsoft.com/en-us/windows/win32/api/systemmediatransportcontrolsinterop/nf-systemmediatransportcontrolsinterop-isystemmediatransportcontrolsinterop-getforwindow)，绑定主窗口并沿用现有播放控制器；无需额外播放器或 MSIX 打包。曲目信息、播放状态和进度会同步到系统媒体面板，媒体键命令通过消息线程执行；清空队列、窗口重建和退出会清理对应会话。系统接口失败会在应用状态提示中显示，并重试发布。封面读取失败不影响媒体控制。

Windows 启动时会在主窗口创建前设置应用身份 `com.samkuler.moonwake`，并在当前用户的开始菜单 Programs 目录下维护 `Moonwake/Moonwake.lnk`，让直接运行构建产物时的系统媒体面板也能解析名称 Moonwake。快捷方式指向最近启动的可执行文件；身份和路径未变时不会重复写入，不需要管理员权限。注册失败会显示提示，不影响播放器启动。卸载便携构建时可一并删除该快捷方式。应用身份与快捷方式使用相同的 [AppUserModelID](https://learn.microsoft.com/en-us/windows/win32/shell/appids)。

`Windows now playing bridge` 集成测试需要可用的 Windows 桌面媒体会话服务，会创建独立测试身份、临时开始菜单快捷方式、测试窗口和临时封面，验证系统名称解析、真实 SMTC 身份、元数据、时间轴、命令回传和清理；结束时删除临时快捷方式。可单独运行：

```powershell
& .\build-windows\Debug\MoonwakeTests.exe --filter "Windows now playing bridge"
```

手动验收时播放两首带封面的曲目，在系统媒体面板检查标题、艺术家、专辑与播放状态，并测试媒体键的播放／暂停、上一首／下一首；在系统提供进度拖动控件时验证跳转。再检查无封面曲目、空队列、最小化、Studio / Listening 切换和退出后的会话清理。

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
| 可选对象音频能力与分发材料 | [支持范围](docs/object-audio-support.md) · [构建与打包](docs/object-audio-packaging.md) |

Skin API 1 使用包内 JSON、字体和图像定义布局与样式。播放行为和可访问性名称由应用维护。

## 数据存储

播放状态、歌单、偏好和缓存保存在：

- **macOS**：`~/Library/Application Support/Moonwake/`
- **Windows**：`%APPDATA%\Moonwake\`

在线音频支持缓存设置。在线歌词查找可以关闭，搜索历史可以删除、清空或停止记录。

<details>
<summary><strong>源码目录</strong></summary>

```text
Resources/Skins/   内置皮肤与布局
Source/app/        应用协调、产品身份与系统媒体控制
Source/audio/      实时音频、设备、声道路由与效果处理
Source/library/    曲库、文件标签读取、元数据导入与封面提取/缓存
Source/lyrics/     歌词解析、获取与缓存
Source/plugins/    插件发现、独立进程扫描与效果链状态
Source/state/      状态存储、保存与恢复任务
Source/skin/       皮肤解析、验证、编译与渲染
Source/ui/         JUCE 组件、窗口与设置面板
Tests/             单元、集成与视觉隔离测试
Tests/fixtures/    可复用的音频、文件系统、窗口、插件与皮肤测试夹具
Tools/             MoonwakeSkinTool 入口
docs/skin-api/     第三方 Skin API 公开文档、Schema 与示例
ThirdParty/JUCE/   固定版本的 JUCE submodule（源码本体不进入 Moonwake 历史）
```

</details>

## 反馈与贡献

通过 [Issues](https://github.com/SamKuler/Moonwake/issues) 报告问题，请附上系统版本、设备或插件信息、复现步骤和日志。公开日志前请移除凭据和私人路径。

提交贡献前请阅读 [CONTRIBUTING.md](CONTRIBUTING.md) 和 [CLA.md](CLA.md)。

## 许可

Copyright © 2026 Sam Kuler。

Moonwake 采用双轨分发与许可机制：

- **GitHub 开源源码与构建分发**：Moonwake 的程序源码、测试和内置皮肤以 [GNU Affero General Public License v3.0 only](LICENSE)（`AGPL-3.0-only`）发布。第三方分发包含 JUCE 的构建产物时，还必须遵守 [JUCE 9 自身的 AGPLv3 或商业许可条款](https://github.com/juce-framework/JUCE/blob/9.0.6/LICENSE.md)；Moonwake 的许可证不会替代或修改 JUCE 的许可证。
- **官方商业 / Mac App Store 分发**：维护者 Sam Kuler 依据自有版权及已取得的贡献和第三方授权，按商业条款分发官方版本。JUCE 的使用遵守适用的 [JUCE EULA](https://juce.com/legal/juce-9-licence/)（包括符合资格的 Starter 档位）；商店最终用户条款按实际分发安排适用。商业构建应随包提供与实际依赖一致的第三方许可声明。
- **外部贡献与 CLA**：代码、测试、构建脚本、内置皮肤、资源及文档贡献，均按 [CONTRIBUTING.md](CONTRIBUTING.md) 的流程，在合入前明确同意具体版本的 [CLA.md](CLA.md)。贡献者保留原有版权，授权覆盖项目开源与官方商业分发；第三方材料沿用其原许可。
- **商标与品牌标识**：本项目的开源许可证不授予对 `Moonwake` 名称、应用图标（[Resources/AppIcon.svg](Resources/AppIcon.svg)）或 `com.samkuler.moonwake` 品牌标识的商标使用权；未经授权不得将第三方构建以官方名义或原品牌标识上架商店分发。

Skin API 资料采用目录级例外：

- `docs/skin-api/` 中的说明文档使用 [CC BY 4.0](docs/skin-api/LICENSE)。
- `docs/skin-api/schema/` 中的 JSON Schema 使用 [MIT](docs/skin-api/schema/LICENSE)。
- `docs/skin-api/examples/CompleteThirdParty/` 示例包使用 [MIT](docs/skin-api/examples/CompleteThirdParty/LICENSE)。

第三方皮肤不因使用 Skin API 而自动采用 Moonwake 的许可证；其作者应在皮肤 manifest 中声明自己有权使用的许可证。

---

<p align="center">Moonwake — by Sam Kuler</p>
