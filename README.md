# Moonwake

Moonwake 是一款面向 macOS 的多声道音乐播放器与效果器宿主。它提供两套可切换的工作区：Studio B 用于路由、效果链和输出监看，Listening A 用于日常聆听；应用默认进入 Listening A。

当前版本为 `0.13.0`，处于开发阶段。

## 功能

- 内置 Moonwake Listening Room 皮肤，在 Settings → Appearance 中预览、应用并记住选择；切换保留播放进度、队列、音量和效果链。
- Listening Room 提供 Listening 与 Studio 工作区，以及 Deck、封面、歌词和输出分析视图；亮暗外观与主题色可独立设置。分析画布跟随页面外观，歌词页以当前封面的柔化色彩铺满导航与播放区。
- 原生全屏与可展开的 mini 播放器独立于页面状态，切换时延续播放、队列、效果链与曲库浏览位置。
- 统一侧栏、曲库面包屑与设置分类；Skin API 1 的既有皮肤继续可用。

- 播放本地音乐，并从音频标签读取作品名、艺术家、专辑、年份、曲序、格式、位深和声道信息。
- 以文件选择或拖放方式后台导入音频文件和文件夹；文件夹会递归发现支持的音乐。
- 保留 ID3v2.3／v2.4、FLAC 与 Ogg Vorbis 标签中的多艺术家信息；合作曲目分别出现在每位艺术家的分类中，搜索和智能歌单按成员匹配，已有记录在恢复或目录扫描时补齐。
- 跨平台读取文件中已有的标题、专辑、专辑艺术家、流派、年份、曲序和碟序，自动生成专辑分类；保留 macOS 原生元数据优先级，不联网补资料或改写音乐文件。
- 曲库按文件身份保存唯一音乐记录；命名歌单和独立播放队列允许重复曲目，并保留每次出现的条目身份。
- 曲库首页以封面卡片浏览歌单、专辑和艺术家，展示曲目数、时长及已知的歌单创建日期；封面可由歌曲封面拼合，缺少封面时使用皮肤占位图。
- 曲库首页、歌曲列表与当前播放分为独立页面；Studio B / Listening A 切换保留当前页面与播放状态。
- 集合详情按曲名、艺术家、专辑、时长分列；曲库与播放页队列的右键菜单支持收藏、加入歌单和移除条目，曲库曲目可安排下一首或追加到队列。
- Favourites 作为 Library 内常驻歌单展示；普通歌单可选 PNG/JPEG 自定义封面或恢复自动拼贴。
- 点击播放条的队列按钮展开或收起队列；Default 皮肤以右侧浮层覆盖当前页面，正文与播放条布局保持不变。Now Playing 复用同一列表，随机播放显示实际后续顺序；布局与展开方式由皮肤声明。
- 浏览全部歌曲、收藏、专辑和艺术家；歌单支持新建、重命名、复制、删除、排序和批量编辑。删除歌单或移出歌单不会删除音乐文件。
- 在 Settings → Music library 中登记音乐目录，后台每分钟增量检查；支持手动重扫、取消和暂停自动扫描。停止管理目录保留已有曲库、收藏与歌单。
- 自动扫描使用持久物理文件标识关联同一文件系统中的移动与重命名；完整枚举后才标记缺失，离线、无权限和取消扫描不会清空曲库。跨文件系统迁移可通过重新定位关联。
- 智能歌单与普通歌单一起浏览，支持全部／任一条件、标签文字、年份、格式、声道数、采样率、收藏、可用状态及最近添加时间；规则编辑器提供即时匹配数量。结果随曲库更新，已开始播放的队列保持独立。
- 智能歌单支持重命名、封面、复制、删除和另存为普通歌单；结果由规则决定，手动加入、移除或重排需使用普通歌单。
- 单击选择，双击或显式播放动作建立播放队列；支持下一首播放、追加到队列末尾和将队列另存为歌单。浏览与编辑其他歌单不切换当前音轨。
- Cmd/Shift 多选，拖动重排，右键与 Actions 菜单操作当前可见选区；可撤销列表移除和重排，播放位置保持不变。搜索状态下禁用含糊的拖放位置。
- 后台导入本地 UTF-8 M3U/M3U8，保留重复与缺失条目；支持相对路径与本地 file URI，原子导出 UTF-8 M3U8。网络和流媒体引用报告为不支持。缺失曲目可重新定位。
- 按作品名、艺术家、专辑、格式或声道数即时搜索；浏览选区与当前播放标记独立。
- 手动切歌与自然播放结束采用独立的导航语义；随机播放保留实际播放历史，支持后退和前进，并跳过无法读取的曲目。
- 后台预读后续曲目并转换到设备采样率，在音频块内连续衔接曲目，支持单曲及队列循环。
- 读取嵌入式或同目录封面并保存为受限尺寸的本地缓存；MP3 ID3v2.3／v2.4 和 FLAC 的 PNG/JPEG 内嵌封面支持跨平台读取，优先使用正面封面。旧曲库缺少的封面会在启动恢复时补齐。曲库、歌单、收藏、队列、所选集合、歌曲搜索条件、播放偏好和工作区变更会自动原子保存。
- macOS 单实例运行；再次打开 Moonwake 或向其传入音乐文件时会唤回现有窗口。
- 在 macOS 控制中心发布当前作品、艺术家、专辑、封面、进度与队列位置，并响应键盘和耳机的播放、暂停、切歌及进度跳转命令。
- 在 Windows 系统媒体面板发布作品、艺术家、专辑、封面与进度，并通过 SMTC 接收播放、暂停、上一首、下一首及进度跳转命令。
- 保存当前作品的播放位置；重新启动后恢复到该位置并保持暂停。播放期间自动保存使用缓存的插件状态，暂停或正常退出时补存最新插件参数，避免捕获插件状态打断音频。
- 旧会话自动迁移为曲库、播放队列和 Imported queue 歌单，保留条目身份、顺序、循环／随机偏好和播放位置。
- 在后台读取保存的曲库与队列、重验证元数据和封面，并持续显示已处理曲目数；恢复期间接收的导入与媒体键命令会在完成后执行。首次补齐封面可能较慢，连续相同封面会复用压缩结果，已有有效缓存不重新生成。
- 输出路由支持为逻辑扬声器分配实际设备端口或断开，按设备和布局保存；设备设置可打开原生配置应用。
- 插件清单支持格式筛选、单格式扫描和自定义 VST3 目录管理。取消扫描保留已有记录及已完成的有效结果。
- Studio B / Listening A 两套完整布局在同一窗口内切换，切换时保持窗口外边界和播放状态，并共享统一的皮肤组件规范。
- Studio B 的播放页提供待播队列、效果链和可切换的 Sample Peak、True Peak + RMS、LUFS / True Peak 仪表；Listening A 以封面、缓存的封面氛围背景和曲名／艺术家列表为主体。曲库、详情与播放页共用固定位置的导航和播放控制，Studio 内直接管理效果链，Settings 及弹出菜单、提示和滚动条跟随当前工作区主题。随机与循环图标位于播放控制组两侧。
- 在独立扫描进程中发现 VST3 与 Audio Unit 插件，并将其作为插入效果器加载。
- 插件目录支持类型、厂商、AU/VST3 格式与文字组合筛选。Settings 可分别启用 AU/VST3 扫描及新增插件，偏好自动保存；已有和已保存的效果链继续可用。
- 提供 Single speaker（单扬声器）、Stereo、2.1、LCR、Quad、5.0、5.1、6.1、7.0、7.1、5.1.2、5.1.4、7.1.2、7.1.4、7.1.6、9.1.4、9.1.6 共 17 种真实输出布局，最多 16 声道；扬声器布局不代表 Dolby Atmos 对象解码。
- 可选启用独立的 OpenObjectAudio SDK，在工作线程解码 AC-3/E-AC-3 并对完成对象绑定的 JOC 场景进行多声道呈现。当前原生目标包括 Stereo、5.1、7.1、5.1.2、5.1.4、7.1.2、7.1.4；5.1.2 和 7.1.2 使用顶侧扬声器，7.1.4 提供侧／后环绕与四个顶层声道，共 12 路实际 PCM。输出受设备端口与插件总线能力约束。[对象音频播放范围](docs/object-audio-support.md) · [构建与对应源码材料](docs/object-audio-packaging.md)。
- 对象呈现显式采用 OOA room-v1，支持范围由输入的对象绑定及空间控制决定。TrueHD、AC-4 的对象解码仍待实现。System audio 处理系统提供的 PCM；压缩对象音频解码用于文件或外部来源提供的原始音频数据。
- 效果链支持展开插件原生界面并直接调整参数，Pop out 将同一编辑器移入独立窗口，关闭窗口后回到已收起的 Rack；超出可用宽度的界面支持横向滚动，展开状态随槽位排序保留。缺少原生界面的插件使用 JUCE 参数编辑器。
- Mono (L+R) 使用真实双声道输出，在效果链之后将左右信号按 `(L+R)/2` 合成并送入两侧扬声器；逐声道增益与校准继续独立生效，切换使用 20 ms 平滑。
- 每个效果器可选择整个输出总线、单个扬声器或任意声道对；其余声道保留直通，延迟补偿保持各声道对齐。不兼容的插件总线或作用范围会被拒绝并显示原因。
- Studio B 的 Clear tails 清理插件尾音与宿主延迟缓冲，保留插件参数和播放位置；Bypass all 在原声与效果输出之间淡变，保留每个插件的旁路状态。全链旁路为会话内监听状态，插件继续处理，切换工作区不会改变该状态。
- Output 的 Mixer 模式提供每声道增益、Mute 和可多选的 Solo；Mute 优先，增益变化使用 20 ms 平滑。控制位于效果链之后、主音量之前，按扬声器身份保存，临时不在布局内的 Solo 不影响当前输出。
- 响度测量位于效果链与输出增益之后，使用固定版本 libebur128 1.2.6；加载、跳转或输出配置改变时开始新测量，工作区与仪表视图切换不重置累计值。
- True Peak + RMS 以满幅正弦为 0 dBFS 的 RMS 绘制实心柱，并叠加 True Peak 标记；皮肤接口同时保留数学 RMS。插件在每个音频块获取真实播放状态和曲目位置，覆盖暂停、定位、连播与循环。Reset 清零 Moonwake 的统计，插件自身的统计周期由其 Reset / Hold 控制。
- 音频设备、采样率、缓冲区和输出布局设置，以及可编辑的输出端口路由。
- Settings → Audio 提供音频来源和实时监听启停；macOS 14.2 起可直接捕获系统音频，虚拟输入设备通过同一效果链输出。切回曲库恢复原歌曲、进度和播放意图。可选 [Moonwake 2ch 虚拟设备](docs/system-audio-macos.md) 独立构建和安装。
- 保存输出设备、采样率和缓冲区偏好；设备暂时不可用时保留期望配置，使用可用设备并显示恢复诊断。
- 听音方案保存设备、采样率、缓冲、扬声器布局、输出路由、逐声道混音与校准、效果链；应用方案保留曲库、队列、播放位置和主音量。
- 效果链预设保存插件顺序、参数状态、处理声道和旁路设置，支持另存、更新、重命名、复制、删除及 `.moonwake-preset` 导入导出。预设库独立于播放会话保存。
- Settings → Speaker calibration 提供逐声道粉红噪声与正弦测试、增益（−24 至 +12 dB）、延时（0 至 200 ms）和极性调整。测试暂停音乐并绕过效果链与声道 mute/solo，经过校准、主音量和输出路由；停止测试不会自动恢复音乐。离开校准区域或更改输出配置会停止测试，测试状态不会随会话恢复。
- Listening A 提供歌词视图、全屏播放器和可置顶的 mini 播放器。窗口形态共用播放状态，返回主窗口时恢复原有位置和大小。
- 同步歌词按导入覆盖、同名 LRC、内嵌歌词、下载缓存、在线匹配的顺序加载；支持双语同时间戳、点击歌词跳转、手动浏览后恢复跟随，以及逐曲保存 ±60 秒时间偏移。纯文本歌词保持普通阅读方式。
- 内嵌歌词支持 ID3v2.3/v2.4 USLT 和 FLAC/Ogg Vorbis 的 `LYRICS`、`UNSYNCEDLYRICS` 标签。当前不解析 SYLT、MP4 或 Opus 内嵌歌词。
- Settings → Music sources → Extensions 中的 Lyrics source 可为每个在线平台指定歌词扩展或 LRCLIB。扩展未提供歌词时，Moonwake 使用歌曲标题、艺人、专辑和时长查询 LRCLIB。歌词菜单支持手动选词和关闭自动联网。歌词导入与缓存写入 Moonwake 的应用目录。[LRCLIB 接口](https://lrclib.net/docs)
- 声明式 Skin API 1：皮肤控制页面布局、复合组件内部行与槽位布局，以及图标、滑块、菜单、提示、滚动条和输入框的视觉度量。绘制、点击区域和滚动使用同一份几何；皮肤可作为 `.moonwake-skin` 包导入。

## 构建要求

- macOS
- Xcode Command Line Tools
- CMake 3.22 或更高版本
- 支持 C++20 的 Apple Clang
- 已初始化固定到 JUCE 9.0.6 的 `ThirdParty/JUCE` submodule

## 构建、运行与测试

```sh
git submodule update --init --recursive
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j 8
open build/Moonwake_artefacts/Debug/Moonwake.app
ctest --test-dir build --output-on-failure
```

macOS 的 UI 回归需要已解锁的桌面。测试会打开原生测试窗口并切换至前台，以验证弹出菜单与键盘焦点。

默认构建包含：

- `Moonwake`：主应用。
- `MoonwakePluginScanner`：嵌入应用包的隔离插件扫描器。
- `MoonwakeTests`：单元与集成测试。
- `MoonwakeSkinTool`：皮肤验证、布局检查、快照与 Schema 工具。
- `MoonwakeHostingFixture`：仅供测试使用的多声道 VST3 fixture。

`MoonwakeTests` 使用独立的临时配置目录，目录路径记录在测试日志中。多个 `--filter` 参数可在同一原生窗口会话中运行相关测试；`--background-filter` 省略入口的原生窗口激活，用于已确认使用纯逻辑或合成 peer 的用例。测试内部的原生窗口和焦点操作仍需前台会话。例如：

```sh
./build/MoonwakeTests.app/Contents/MacOS/MoonwakeTests --background-filter AutoSaveScheduler --background-filter "Search history"
./build/MoonwakeTests.app/Contents/MacOS/MoonwakeTests --filter DailyListeningSettings --filter LyricsAppearancePanel
```

macOS 默认配置会对本地构建的应用包及其内嵌扫描器 helper 执行 ad-hoc 签名；关闭 `MOONWAKE_ADHOC_SIGN_LOCAL_BUILDS` 后不执行。正式分发仍需要使用开发者证书完成签名、公证与发布流程。

生成可拖入 Applications 的本地 macOS 安装镜像：

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target Moonwake -j 8
./scripts/package-macos.sh build-release
```

镜像与 SHA256 文件位于 `build-release/packages/`。脚本检查应用签名，完整保留内嵌 helper、framework 和许可证，再校验生成的 DMG。镜像中的应用保留现有签名；ad-hoc 构建用于本机开发验收。应用图标由 `Resources/AppIcon.svg` 通过 JUCE 生成。

### 分发通道构建选项

CMake 提供以下构建开关以区分开源分发与官方 Mac App Store 商业构建：

- `-DMOONWAKE_DISTRIBUTION_CHANNEL=OPENSOURCE|APPSTORE`（默认 `OPENSOURCE`）：
  - `OPENSOURCE`：按 `AGPL-3.0-only` 构建，随包附带 JUCE provenance、补丁记录及上游 `LICENSE.md`。
  - `APPSTORE`：用于维护者依据自有版权及已取得的贡献和第三方授权制作的官方商业 / Mac App Store 构建，JUCE 的使用须符合适用的 JUCE EULA（包括符合资格的 Starter 档位）。该模式强制禁止 `MOONWAKE_OBJECT_AUDIO=ON`，默认剥离 `mediaremote-adapter`，包内采用 [APPSTORE_THIRD_PARTY_NOTICES.md](Resources/Licenses/APPSTORE_THIRD_PARTY_NOTICES.md)（`THIRD_PARTY_NOTICES.md`）。
- `-DMOONWAKE_BUNDLE_MEDIAREMOTE_ADAPTER=AUTO|ON|OFF`（默认 `AUTO`）：`OPENSOURCE` 下默认启用 `mediaremote-adapter`；`APPSTORE` 下默认关闭，避免打包调用私有 `MediaRemote` 框架的子进程脚本。

两个通道均在 `licenses/juce-dependencies/` 保留固定 JUCE 源码中的依赖版权与许可原文；开源通道另外保留 `licenses/juce/` provenance。构建复用同一目录切换通道时会更新相应材料。`MoonwakeDistributionBundle` 核对依赖原文的文件集合与 SHA-256，`MoonwakeDistributionNotices` 验证通道往返切换和陈旧文件清理。

### Windows 适配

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

## 开发第三方皮肤

公开接口从 [Skin API 开发者指南](docs/skin-api/SKIN_DEVELOPER_GUIDE.md) 开始。配套目录还包含：

- [错误码参考](docs/skin-api/ERROR_CODES.md)
- [JSON Schema](docs/skin-api/schema/)
- [可直接验证的第三方参考皮肤](docs/skin-api/examples/CompleteThirdParty/)

构建完成后，可以直接验证公开文档与示例：

```sh
./build/MoonwakeSkinTool schema --output-dir docs/skin-api/schema --force
./build/MoonwakeSkinTool validate docs/skin-api/examples/CompleteThirdParty
./build/MoonwakeSkinTool verify-docs \
  --guide docs/skin-api/SKIN_DEVELOPER_GUIDE.md \
  --example docs/skin-api/examples/CompleteThirdParty
```

Skin API 1 是声明式、受限的外观与布局接口。皮肤不能执行代码、访问网络或任意用户文件，也不能改变播放器操作的业务含义；只能引用皮肤包内经过验证的 JSON、字体和图像资源。

## 运行时数据

Moonwake 会在当前用户目录写入以下数据：

```text
~/Library/Application Support/Moonwake/
├── state.xml       # 队列及原始音乐路径、播放位置、工作区、音量、音频设备与插件格式偏好、输出布局、效果链、皮肤选择与开发皮肤目录
├── presets.xml     # 听音方案与效果链预设；包含设备、路由、逐声道校准和插件状态
├── plugins.xml     # 已扫描插件缓存
├── Artwork/        # 从音乐标签或同目录图片生成的受限尺寸封面缓存
├── Lyrics/         # 导入与选择的歌词、下载缓存、逐曲偏移和在线查找偏好
└── Skins/          # 已安装的外部皮肤及内部校验元数据
```

Windows 使用 `%APPDATA%\Moonwake\`，其文件和子目录结构相同。

应用包本身不会把播放的音乐复制到该目录。需要彻底清理开发运行数据时，先退出 Moonwake，再删除上面的 `Moonwake` 目录；这会同时清空保存状态、预设库、封面缓存、插件缓存与已安装皮肤。

构建产物位于仓库的 `build/` 或 `build-*` 目录，均已被 `.gitignore` 排除。

## 仓库结构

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

## 作者

Moonwake — by Sam Kuler
