# 对象音频播放范围

启用 OpenObjectAudio 的 Moonwake 可以从 E-AC-3 JOC 节目重构对象信号，按扬声器位置渲染，再将多声道 PCM 送入效果链。普通 AC-3 和 E-AC-3 使用节目自身的基础声道。本文对应 OpenObjectAudio 0.2.0 开发预览、C ABI 1.1（SDK 修订 `25dd0f3`）。构建选项 `MOONWAKE_OBJECT_AUDIO` 默认为关闭。[构建选项](../CMakeLists.txt) · [构建与依赖](object-audio-packaging.md) · [读取器](../Source/audio/ObjectAudioReader.cpp)

## 输入与选轨

| 输入 | Moonwake 的处理方式 |
| --- | --- |
| AC-3、E-AC-3 裸流 | 从可定位的压缩字节流识别节目。普通节目解码到基础声道；检测到 JOC 或对象元数据时进入场景读取路径。 |
| MP4/MOV（含 M4A）、Matroska（含 MKV/MKA）、WAVE 中的 AC-3/E-AC-3 | 使用容器中的实际编码类型选轨。恰有一条 AC-3/E-AC-3 候选音轨时自动使用该轨，即使容器还含其他编码的音轨。多条候选时报告需要先选定一条；可先将目标轨单独封装，再交给 Moonwake。MOV 使用节目时间轴和编辑裁剪，Matroska 按块处理 DiscardPadding 与 CodecDelay。 |
| 加密或受保护的节目 | 对象路径接收可读取的明文媒体；识别到所选音轨或数据包的加密信息时报告错误。该路径不提供 DRM 解密。 |
| 普通 PCM WAVE、多声道 WAVE | 由 JUCE 等已注册读取器按音频声道读取。能取得 PCM 或读取部分 WAVE 元数据，不代表能够绑定 ADM 对象。Moonwake 当前没有 ADM/BW64 对象导入或渲染入口。 |
| Dolby TrueHD / AC-4 | 当前对象读取器只接受 AC-3 和 E-AC-3。若容器中识别到 TrueHD 且没有 AC-3/E-AC-3 候选轨，会报告 TrueHD 播放不受支持。AC-4 对象解码同样不在当前集成范围。 |

选定音轨后，如果其中含有多个独立 E-AC-3 节目，Moonwake 固定解码来源 ID 0（`presentation_source_id = 0`）。裸流使用同一规则。将目标音轨单独封装可以消除容器选轨歧义；若目标节目位于同一音轨内的其他来源 ID，重新封装整条音轨仍会选择 ID 0。

文件与外部媒体来源共用对象读取逻辑；外部来源需提供可定位的音频数据。未选中对象路径的普通音频交给已注册格式读取器，具体格式取决于平台与构建。关闭 OpenObjectAudio 后仍可播放这些普通音频；曲库已明确记录为 JOC 的条目要求实际对象呈现可用，无法确认时会报错。[容器识别与选轨](../Source/audio/ObjectAudioInput.cpp) · [读取与回退](../Source/audio/ObjectAudioReader.cpp) · [容器时间轴测试](../Tests/ObjectAudioContainerTests.cpp)

## 从源节目到扬声器

曲库记录源采样率、基础声道数与检测到的格式。例如，标为 E-AC-3 JOC 的 6 声道节目可以渲染为 12 路 PCM。这里的 6 是源基础布局，12 是 7.1.4 的输出宽度；两者都不表示对象数。识别出 JOC 标记后，还要成功重构信号并与对应的 OAMD 对象元数据绑定，才能得到完整场景输出。[曲库字段](../Source/library/TrackMetadataReader.cpp) · [对象播放测试](../Tests/ObjectAudioPlaybackTests.cpp)

| 原生渲染目标 | PCM 声道数 | 环绕与顶部配置 |
| --- | ---: | --- |
| Stereo | 2 | 左、右 |
| 5.1 | 6 | 一对环绕 |
| 7.1 | 8 | 侧环绕、后环绕各一对 |
| 5.1.2 | 8 | 一对环绕、一对顶侧 |
| 5.1.4 | 10 | 一对环绕，顶前、顶后各一对 |
| 7.1.2 | 10 | 侧环绕、后环绕各一对，一对顶侧 |
| 7.1.4 | 12 | 侧环绕、后环绕、顶前、顶后各一对 |

Moonwake 的对象读取器显式选用 **room-v1（ID 2）**。对于床与动态对象，该算法处理适用的空间弯曲（warp）、分层平衡（balance）和有上限的增益修整（trim）。ISF（中间空间格式）支持整环恒定增益；活动槽位若需要生效的角向 warp、balance、非恒定 trim 或立体声中环的非零中心 trim，会返回诊断。JOC 配置 0、1、2 支持未移相路径，配置 3、4 的移相模型适用于 48 kHz。来源绑定要求信号与元数据唯一配对；矩阵行缺失、基础声道身份不匹配、LFE2 或多个 LFE 的赋值都会阻止完整呈现。输出范围取决于实际节目和目标布局，商业渲染器的数值等价性另需参考验证。[宿主算法选择与扬声器角色映射](../Source/audio/ObjectAudioReader.cpp)

渲染器先生成目标布局的逻辑 PCM 声道。7.1.4 可在效果链中处理 12 路；各逻辑声道可以映射到实体端口，也可以保留为 `Disconnected`（路由值 −1）。要将 12 路分别送至实体设备，需提供并映射 12 个独立输出端口。效果链还会按插件作用范围检查并设置实际总线布局，插件拒绝所需布局时会报告错误。12 路 7.1.4 的宿主验证覆盖具名 PCM、内存设备端口和合成 VST3 插件；具体商业插件及实体扬声器布线需在对应系统上验证。[效果链协商](../Source/audio/EffectGraph.cpp) · [12 路插件集成测试](../Tests/PluginFormatIntegrationTests.cpp)

## 系统音频与 HDMI

macOS 的 **System audio** 创建立体声全局 Process Tap，排除 Moonwake 自身的声音，只接收双声道 32 位浮点 PCM，再按当前路由送入效果链。该入口没有文件对象读取器所需的原始 E-AC-3 压缩包和对象元数据。通过 HDMI 音频设备输出多声道 PCM 仍属于扬声器输出；Moonwake 当前未提供 HDMI MAT 编码、直通或向接收器透传原始压缩码流的模式。[macOS 系统音频](system-audio-macos.md) · [立体声采集实现](../Source/audio/LiveAudioCapture_mac.mm) · [主机音频输出](../Source/audio/AudioEngine.cpp)

macOS 的 AVPlayer 可对符合条件的内容进行空间化播放。在 macOS 27.2.1 用 Apple Atmos HLS 示例的本地音轨进行独立验证时，系统播放进入了 Atmos 空间化路径。另两次公开音频处理 tap 测量中，缓冲格式为 12 通道，测量窗口内仅索引 0、1 出现非零样本。这些结果不足以向效果链提供已验证的 12 路扬声器 PCM。默认处理播放使用上文的 OpenObjectAudio 路径。Settings → Audio 的 System playback 将原始媒体交给平台播放器，并旁路 Moonwake 的效果链、声道路由、校准和响度处理。[Apple 空间化播放设置](https://developer.apple.com/documentation/avfoundation/avplayeritem/allowedaudiospatializationformats) · [Apple 音频处理 tap](https://developer.apple.com/documentation/mediatoolbox/mtaudioprocessingtap) · [Apple HLS 示例](https://developer.apple.com/streaming/examples/)


## 系统直出

Settings → Audio 在 **Music player** 来源下提供 **Use system playback**，适用于本地文件和网络音乐。开关默认关闭，并随应用状态保存。macOS 使用 AVPlayer，Windows 使用 MediaPlayer；实际可播放格式与输出表现由系统和已选设备决定。该开关表示平台原生播放，HDMI 压缩码流、Atmos 渲染和接收器状态须按设备分别验证。播放中切换会短暂重开音源，恢复曲目、时间和播放意图。

启用后，Effects 原位显示旁路提示，原插件实例、参数、顺序及旁路偏好保留。Audio 设置保留输出设备选择，并收起处理路径使用的设备配置、采样率、缓冲、扬声器布局和路由控件。校准、响度处理及输出分析显示旁路状态，应用音量交给平台播放器。System audio 和硬件输入沿用 Moonwake 的 PCM 效果链，Audio 设置显示输入启停、监听状态与处理控件。切回 Music player 后恢复保存的播放偏好；关闭开关后恢复处理播放。

macOS 网络歌曲沿用现有鉴权、HTTPS／本地网络策略及原始字节缓存。支持可验证范围请求的来源按平台播放器所需的位置下载，收到必要片段后即可开始解码；跳转取消旧范围请求并读取新位置。地址过期时续期，并核对媒体版本和长度。服务器忽略范围请求或缺少可靠版本标识时，缓存仍需获取完整文件。活动媒体受现有缓存预算约束，超出预算会在系统播放器打开前返回错误。系统无法打开媒体或输出时保留原始错误，曲库条目继续可用于处理播放。

Windows 后端当前接入本地文件，网络来源的 HTTP 传输仍待实现，设备行为需在 Windows 主机验证。macOS 自动回归覆盖假播放器、内存设备以及 AVAssetReader 原生离线解码；测试使用合成 WAV 和本机范围服务器，不打开音频输出或原生窗口。带 Content-Type、缺失类型以及 application/octet-stream 三种响应均在文件完整下载前交出正确 PCM。
