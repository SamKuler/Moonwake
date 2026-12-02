# 消息与状态反馈审查

审查日期：2026-12-02。源码基线：`23b0a70`，含当前工作区变更。

## 显示渠道

| 渠道 | 用途 | 入口 |
| --- | --- | --- |
| 全局消息栏 | 播放、持久化、设备、插件及用户操作失败；界面外文件导出完成 | `MainComponent::showStatus`，`PlayerWindow::showStatus` 转发 |
| 页内状态 | 歌词请求与空结果、Online 请求与结果、插件及音乐文件夹扫描进度 | 各面板的状态 label、任务按钮或空状态 |
| Tooltip / 无障碍说明 | 文件读取进度、操作说明、播放准备状态 | 控件 `setTooltip` / `setDescription` |
| 内部回调 | 状态刷新、能力变更、错误传播 | Audio/Skin 的 `StatusCallback`，控制器状态字符串 |

全局消息栏的普通反馈显示 7 秒，错误反馈显示 14 秒；支持点击和 Escape 关闭，并使用皮肤动效时长淡入淡出。任务进度由所属控件显示。回调含有成功消息时，具体路由决定其是否出现在消息栏。

## 全局提示处理结果

| 事件 | 当前行为 |
| --- | --- |
| 加载插件 | 添加按钮进入忙碌状态；成功更新效果链；失败显示原因 |
| 导入文件、歌单、拖入播放、重新定位文件 | 通过曲库、歌单、播放状态和文件可用性体现成功；跳过文件、失效目标、缓存写入及播放更新失败继续提示 |
| 取消导入 | 取消按钮禁用后恢复普通导入状态 |
| 启动恢复曲库 | 恢复状态控制相关控件可用性；恢复失败与降级诊断进入消息栏 |
| 自动保存 | 保存失败进入消息栏；恢复成功时仅撤下当前仍属于该次保存的错误 |
| 刷新在线歌单 | 更新列表；源不可用、网络或数据错误进入消息栏 |
| 插件扫描 | 进度、取消及成功结果在插件设置页；存在失败项时进入消息栏 |
| 更换歌单封面、导入预设 | 界面直接更新；失败进入消息栏 |
| 导出歌单或预设 | 保留带目标文件名的完成反馈；失败显示原因 |
| Audio / Skin 设置成功回调 | Audio 刷新效果与播放状态，Skin 通过预览和列表反馈；错误进入消息栏 |

导入控制器保留原返回值，并通过独立 `warningMessage` 输出参数传递部分成功警告。该通道由导入完成回调消费，涵盖跳过文件、不可写封面缓存、失效目标歌单、逐首载入失败与后续播放刷新失败。插件加载成功仅刷新效果链；自动保存恢复仅清理自身仍显示的错误。

## 保留错误及触发条件

| 类别 | 触发条件 |
| --- | --- |
| 播放与队列 | 播放/暂停/切歌/跳转/选择队列项目失败，音频读取、准备、在线载入或输出失败，队列编辑失败 |
| 音频与系统集成 | 输出混音、设备、路由、采样率、缓冲、声道布局、实时输入变更失败，系统播放器控制或 Now Playing 集成失败 |
| 插件与效果 | 插件加载、删除、顺序、处理声道范围、清除尾音失败，扫描启动失败，扫描中存在失败项目，扫描路径或格式偏好保存失败 |
| 文件与曲库 | 导入、重新定位、手动扫描、歌单刷新、重命名、封面更新、导出失败及部分成功警告 |
| 状态与预设 | 会话恢复、自动保存、预设应用或文件读写失败 |
| 皮肤 | 初始化、组件绑定、布局、导入、预览、应用、删除及开发目录载入失败 |

## 控件进度与 Tooltip

| 位置 | 内容 | 渠道与处理 |
| --- | --- | --- |
| `MainComponent::startLibraryImport` progress callback | `Discovering music...`、`Reading n / total filename` | 导入按钮 Tooltip；保留按文件读取的真实进度 |
| `MainComponent::setLibraryImportRunning` | `Cancel the current music import` / `Add music files or folders` | Tooltip；任务按钮同步切换为取消图标 |
| `MainComponent::startMusicDirectoryScan` | `Checking music folders...`、`Reading n / total filename`、扫描结束摘要 | 音乐文件夹页状态；失败或部分成功的手动扫描同时进入全局错误栏 |
| `PluginSettingsPanel::refreshScanState` | `state.message` 与 `state.progress` | 设置页状态、进度条和 Tooltip；全局仅保留失败项 |
| `MainComponent::showStatus` | 原消息加 `Click to dismiss.` | 消息 Tooltip；提供长错误全文及关闭说明 |

## 全局调用点明细

以下覆盖 85 个原始调用点及 3 个入口定义，包括事件生产、内部转发和清除调用。原行号对应修订前工作区快照，当前行号对应修订后的源码。具体错误包含控制器、音频后端、文件系统和扩展返回的动态详情。

### `Source/Main.cpp`

| 原行 / 当前行 | 函数与触发 | 消息 | 处理与依据 |
| --- | --- | --- | --- |
| 36 / 36 | MoonwakeApplication::initialise：Windows 系统媒体身份初始化失败 | identity.getErrorMessage() | 保留错误；平台集成初始化失败 |

### `Source/ui/MainComponent.cpp`

| 原行 / 当前行 | 函数与触发 | 消息 | 处理与依据 |
| --- | --- | --- | --- |
| 105 / 105 | EffectSlotRow scope popup：更改插件处理声道范围 | controller.getLastStatusMessage() | 保留错误；插件处理声道变更失败需要反馈 |
| 691 / 698 | outputMixer.onChange：更改输出通道增益、静音或独奏 | Unable to update output channel | 保留错误；输出混音设置没有应用 |
| 734 / 741 | PresetControls.onApply completion：异步应用 Listening/Effects 预设 | error | 保留错误；预设应用失败需要原因 |
| 743 / 750 | PresetControls.onError：预设创建、保存、重命名、删除等动作失败 | error | 保留错误；控件发出的真实操作失败 |
| 785 / 792 | clearEffectTailsButton.onClick：清空效果尾音失败 | controller.getLastStatusMessage() | 保留错误；音频引擎拒绝清空尾音 |
| 798 / 805 | system player control：启动系统播放器失败 | System player control is unavailable. | 保留错误；目标播放器不可用 |
| 974 / 983 | repairArtwork completion：损坏封面缓存修复失败 | error | 保留错误；缓存修复或持久化失败；无封面本身不走此处 |
| 993 / 1002 | musicLibraryPanel.onStatus：曲库操作消息转发 | message / error | 保留转发；错误在 MusicLibraryPanel 的事件源筛选 |
| 1016 / 1025 | reportStatus callback：Audio/Plugin 设置消息转发并刷新传输状态 | message / isError | 保留转发；Plugin 事件源仅通知错误；Audio 在调用前区分刷新与错误 |
| 1023 / 1032 | audioSettingsPanel status callback：音频设置操作完成 | message | 保留错误路由；成功仅刷新界面，错误才进入全局提示 |
| 1030 / 1039 | skinLibraryPanel status callback：皮肤操作完成 | message | 保留错误路由；成功已由皮肤列表和预览体现，现有入口只通知错误 |
| 1041 / 已删除 | addFilesButton.onClick：取消正在进行的音乐导入 | Cancelling music import... | 删除；取消按钮禁用与导入状态恢复已反馈操作 |
| 1112 / 已删除 | addEffectButton.onClick：开始异步加载插件 | Loading plug-in... | 删除；添加按钮禁用已经表达忙碌状态，成功由效果列表体现 |
| 1123 / 1130 | addPluginByIdentifierAsync completion：插件加载完成 | 失败 message；成功空字符串清栏 | 改为仅错误；成功刷新效果列表；不再清除其他事件的错误 |
| 1147 / 1154 | playPauseButton.onClick：播放或暂停失败 | controller.getLastStatusMessage() | 保留错误；播放请求未执行 |
| 1153 / 1160 | nextButton.onClick：下一曲失败 | controller.getLastStatusMessage() | 保留错误；切歌请求未执行 |
| 1160 / 1167 | previousButton.onClick：上一曲失败 | controller.getLastStatusMessage() | 保留错误；切歌请求未执行 |
| 1202 / 1209 | outputLayoutBox.onChange：扬声器布局变更失败 | error | 保留错误；布局已回滚，需要说明原因 |
| 1218 / 1225 | commitSeek：拖动或调整播放位置失败 | controller.getLastStatusMessage() | 保留错误；跳转请求未执行 |
| 1261 / 1268 | MainComponent startup：音频设备或皮肤初始化失败 | startupErrors.joinIntoString | 保留错误；启动后的功能异常需要原因 |
| 1303 / 1310 | stateRestoreService.start：无法启动保存会话恢复 | Could not start restoring the saved library. Saved data was preserved. | 保留错误；会话无法恢复且原数据保留 |
| 1364 / 已删除 | finishStateRestore：恢复结束清除旧恢复进度 | 空消息（按 Restoring library 前缀清栏） | 删除；进度横幅已移除，相应字符串匹配清理也移除 |
| 1409 / 1416 | finishStateRestore：保存会话应用失败 | controller status + Changes will not be saved until the saved session can be restored. | 保留错误；避免误以为本次会话仍会保存 |
| 1412 / 1419 | finishStateRestore：恢复存在诊断或皮肤错误 | restoreDiagnostics + skinReport | 保留警告；恢复降级、丢失对象等需要用户知晓 |
| 1567 / 1575 | bindSkinComponents：Skin API 组件绑定失败 | report.toText() | 保留错误；皮肤运行失败需要诊断 |
| 1735 / 1743 | resized：皮肤布局解析或应用失败 | report.toText() | 保留错误；皮肤布局不能正确渲染 |
| 1837 / 1845 | keyPressed：Escape 关闭消息 | 空消息 | 保留关闭；明确的用户关闭动作 |
| 1956 / 1964 | showStatus：消息栏展示、定时与动效实现 | message / isError | 保留入口；不通过字符串过滤或全局禁止正常消息处理事件语义 |
| 1987 / 1995 | mouseUp：点击消息关闭 | 空消息 | 保留关闭；明确的用户关闭动作 |
| 2052 / 2060 | timerCallback：消息可见时间结束 | 空消息 | 保留关闭；保留正常自动消失 |
| 2062 / 已删除 | timerCallback restoreStatus loading：每 200ms 报告库恢复进度 | Restoring library... / Restoring library: n / total tracks (metadata and artwork)... | 删除；启动恢复属于后台状态，控件可用性已受恢复状态控制 |
| 2074 / 2071 | timerCallback playback：准备或读取音频失败 | Could not read an audio file. + controller status | 保留错误；播放中断需要原因 |
| 2077 / 2074 | timerCallback output：音频输出错误 | takeAudioOutputError() | 保留错误；实际输出设备或回调失败 |
| 2163 / 2160 | handleAutoSaveCompletion：自动保存失败 | Could not autosave Moonwake state: detail | 保留错误并记录归属；数据持久化失败需要反馈，记录当前保存错误以便恢复 |
| 2168 / 2164 | handleAutoSaveCompletion：自动保存恢复成功 | Autosave recovered. | 改为只清自身旧错误；恢复时静默；仅当前栏仍显示该保存错误时撤掉，避免覆盖其他错误 |
| 2253 / 2250 | removeQueueSelection：删除待播项目失败 | controller.getLastStatusMessage() | 保留错误；队列编辑失败 |
| 2301 / 2298 | playQueueRow：选择并播放队列行失败 | controller.getLastStatusMessage() | 保留错误；所选歌曲未开始播放 |
| 2376 / 2373 | chooseMusicDirectory：添加音乐文件夹失败 | controller.getLastStatusMessage() | 保留错误；目录配置未保存或无效 |
| 2444 / 2441 | startMusicDirectoryScan completion：手动扫描失败或部分成功 | controller status including scan errors | 保留错误与部分成功警告；成功在目录扫描状态显示；自动扫描问题保留在目录页，不全局打扰 |
| 2540 / 已删除 | startLibraryImport completion：音乐导入取消完成 | Music import cancelled. | 删除；导入控件恢复即表示取消完成 |
| 2541 / 2537 | startLibraryImport completion：导入服务失败 | result.error | 保留错误；文件发现、读取或导入服务失败 |
| 2575 / 2568 | startLibraryImport completion：导入文件/歌单、拖入播放或重新定位结束 | Imported ... / File location updated. / 播放状态 + 警告 | 改为仅错误及部分成功警告；正常结果由歌曲、歌单、播放和文件可用性体现；控制器独立输出警告，保留跳过文件、封面缓存写入、目标失效与播放更新失败 |
| 2593 / 2586 | startLibraryImport service start：无法启动导入服务 | Could not start the music import. | 保留错误；用户动作无法开始 |
| 2632 / 2625 | choosePlaylistExport completion：歌单导出文件写入完成 | Exported filename. / error | 保留完成与错误；导出结果位于应用外，简短文件名确认有意义 |
| 2635 / 2628 | choosePlaylistExport start：无法启动后台歌单导出 | Could not start playlist export. | 保留错误；导出没有开始 |
| 2694 / 2687 | choosePlaylistArtwork completion：选择歌单封面完成 | message | 改为仅错误；新封面直接可见，成功消息重复 |
| 2749 / 2742 | choosePluginDirectory：添加扫描目录或启动扫描失败 | controller.getLastStatusMessage() | 保留错误；目录设置或扫描未执行 |
| 3144 / 3137, 3138 | choosePresetFile completion：导入或导出预设文件 | Preset imported. / Preset exported. / error | 导入仅错误；导出保留完成；导入结果在预设选择器；导出文件在应用外，完成消息改为具体文件名 |
| 3178 / 3171 | updateTransportState remote playback：远程音频载入或播放失败 | lastRemotePlaybackError | 保留错误；在线歌曲无法播放 |
| 3179 / 3172 | updateTransportState remote playback：远程音频错误恢复 | 空消息，仅 statusLabel == previousError | 保留限定关闭；只关闭该远程播放错误，成功不会清除无关消息 |
| 3194 / 3187 | updateTransportState system playback：系统播放错误 | mediaError | 保留错误；系统媒体播放失败 |
| 3241 / 3241 | updateTransportState now-playing integration：系统 Now Playing 集成失败 | lastSystemNowPlayingError | 保留错误；系统播放控制或注册失败 |
| 3589 / 3588 | handleRemoteTransportCommand：系统媒体键/远程播放指令失败 | controller.getLastStatusMessage() | 保留错误；外部控制请求未执行 |
| 3606 / 3605 | removeEffect：删除效果失败 | Could not remove effect. | 保留错误；效果链修改失败 |
| 3621 / 3620 | moveEffectFromDrag：拖动调整效果顺序失败 | Could not reorder effect. | 保留错误；效果链修改失败 |

### `Source/ui/MusicLibraryPanel.cpp`

| 原行 / 当前行 | 函数与触发 | 消息 | 处理与依据 |
| --- | --- | --- | --- |
| 557 / 557 | changed：曲库播放、排队、收藏、移除、撤销、歌单管理动作失败 | controller status | 保留错误；成功由列表状态反馈 |
| 611 / 611 | finishRename：歌单重命名失败 | controller status | 保留错误；无效名称等未应用 |
| 825 / 已删除 | performAction refreshPlaylist start：刷新在线歌单开始 | Refreshing playlist… | 删除；请求启动消息重复 |
| 828 / 827 | performAction refreshPlaylist completion：在线歌单刷新完成 | Imported n playlist entries. / error | 改为仅错误；成功列表直接更新；真实源或网络错误仍提示 |

### `Source/ui/PlayerWindow.cpp`

| 原行 / 当前行 | 函数与触发 | 消息 | 处理与依据 |
| --- | --- | --- | --- |
| 82 / 82 | showStatus：窗口通知入口转发 | message / isError | 保留转发；应用级错误转入 MainComponent |
| 84 / 84 | showStatus：窗口通知入口转发 | message / isError | 保留转发；应用级错误转入 MainComponent |

### `Source/ui/settings/AudioSettingsPanel.cpp`

| 原行 / 当前行 | 函数与触发 | 消息 | 处理与依据 |
| --- | --- | --- | --- |
| 375 / 377 | inputToggleButton.onClick：启停实时输入 | controller status | 保留回调；仅错误进入全局；成功回调用于刷新效果范围、效果列表和传输状态；MainComponent 已将正常结果留在控件 |
| 390 / 392 | systemPlaybackToggle.onClick：切换系统播放 | controller status | 保留回调；仅错误进入全局；成功回调用于刷新效果范围、效果列表和传输状态；MainComponent 已将正常结果留在控件 |
| 417 / 419 | deviceConfigurationButton.onClick：打开设备配置失败 | error | 保留回调；仅错误进入全局；成功回调用于刷新效果范围、效果列表和传输状态；MainComponent 已将正常结果留在控件 |
| 426 / 428 | routing change callback：弹出选择后设备或布局变化 | The output device or speaker layout changed. Choose the output again. | 保留回调；仅错误进入全局；成功回调用于刷新效果范围、效果列表和传输状态；MainComponent 已将正常结果留在控件 |
| 431 / 433 | routing change callback：输出路由变更 | Output routing updated. / error | 保留回调；仅错误进入全局；成功回调用于刷新效果范围、效果列表和传输状态；MainComponent 已将正常结果留在控件 |
| 627 / 633 | applyInputSelection：选择输入源 | controller status / error | 保留回调；仅错误进入全局；成功回调用于刷新效果范围、效果列表和传输状态；MainComponent 已将正常结果留在控件 |
| 639 / 645 | applyDeviceSelection：选择输出设备 | controller status / error | 保留回调；仅错误进入全局；成功回调用于刷新效果范围、效果列表和传输状态；MainComponent 已将正常结果留在控件 |
| 652 / 658 | applySampleRateSelection：选择采样率 | controller status / error | 保留回调；仅错误进入全局；成功回调用于刷新效果范围、效果列表和传输状态；MainComponent 已将正常结果留在控件 |
| 665 / 671 | applyBufferSizeSelection：选择缓冲长度 | controller status / error | 保留回调；仅错误进入全局；成功回调用于刷新效果范围、效果列表和传输状态；MainComponent 已将正常结果留在控件 |
| 681 / 687 | applyChannelLayoutSelection：选择扬声器布局 | controller status / error | 保留回调；仅错误进入全局；成功回调用于刷新效果范围、效果列表和传输状态；MainComponent 已将正常结果留在控件 |
| 685 / 691 | reportStatus：音频设置回调入口 | message / isError | 保留回调；仅错误进入全局；成功回调用于刷新效果范围、效果列表和传输状态；MainComponent 已将正常结果留在控件 |
| 688 / 694 | reportStatus：音频设置回调转发 | message / isError | 保留回调；仅错误进入全局；成功回调用于刷新效果范围、效果列表和传输状态；MainComponent 已将正常结果留在控件 |

### `Source/ui/settings/PluginSettingsPanel.cpp`

| 原行 / 当前行 | 函数与触发 | 消息 | 处理与依据 |
| --- | --- | --- | --- |
| 74 / 76 | removeDirectory.onClick：删除自定义 VST3 扫描路径失败 | controller status | 保留错误；扫描路径配置未应用 |
| 82 / 84 | scanAllButton.onClick：启动插件扫描失败 | controller status | 保留错误；扫描未开始 |
| 228 / 234 | changeFormats：VST3/AU 格式偏好变更失败 | controller status | 保留错误；格式偏好未应用 |
| 271 / 277 | refreshScanState：插件扫描结束/取消/部分失败 | state.message | 改为仅失败或部分失败；面板内已有进度、任务状态与扫描结果；存在失败数量时全局提醒 |

### `Source/ui/settings/SkinLibraryPanel.cpp`

| 原行 / 当前行 | 函数与触发 | 消息 | 处理与依据 |
| --- | --- | --- | --- |
| 484 / 488 | importFile：导入皮肤 | Skin imported. Select it to preview. | 保留回调；仅错误进入全局；MainComponent 已只转发错误；成功由皮肤预览及列表体现 |
| 494 / 498 | setDeveloperDirectory：加载开发皮肤预览 | Developer skin loaded in preview mode. | 保留回调；仅错误进入全局；MainComponent 已只转发错误；成功由皮肤预览及列表体现 |
| 497 / 501 | setDeveloperDirectory：开发目录或皮肤加载失败 | reportValue.toText() | 保留回调；仅错误进入全局；MainComponent 已只转发错误；成功由皮肤预览及列表体现 |
| 508 / 512 | previewSelected：预览所选皮肤 | Previewing id. | 保留回调；仅错误进入全局；MainComponent 已只转发错误；成功由皮肤预览及列表体现 |
| 521 / 525 | removeSelected：移除皮肤 | Removed id version. | 保留回调；仅错误进入全局；MainComponent 已只转发错误；成功由皮肤预览及列表体现 |
| 529 / 533 | applyPreview：应用预览皮肤 | Skin applied. | 保留回调；仅错误进入全局；MainComponent 已只转发错误；成功由皮肤预览及列表体现 |
| 538 / 542 | cancelPreview：取消皮肤预览 | Skin preview cancelled. | 保留回调；仅错误进入全局；MainComponent 已只转发错误；成功由皮肤预览及列表体现 |
| 553 / 557 | reloadDeveloperSkin：重新载入开发皮肤 | Developer skin reloaded in preview mode. | 保留回调；仅错误进入全局；MainComponent 已只转发错误；成功由皮肤预览及列表体现 |
| 578 / 582 | report：皮肤校验或执行失败 | reportValue.toText() | 保留回调；仅错误进入全局；MainComponent 已只转发错误；成功由皮肤预览及列表体现 |
| 580 / 584 | report：皮肤动作成功 | successMessage | 保留回调；仅错误进入全局；MainComponent 已只转发错误；成功由皮肤预览及列表体现 |

## 播放、歌词与 Online 反馈

### 播放状态

| 入口 | 反馈方式 | 处理 |
| --- | --- | --- |
| `MainComponent::updateTransportState` → `transportArtistLabel` | 远程准备或缓冲时用 `Loading…` 替换歌手；tooltip 显示 `state.statusMessage` | 始终保留歌手；加载信息进入播放按钮无障碍 description。播放意图仍决定 Play/Pause 状态。 |
| `PlayerController::getViewState` / `prepareRemote` | `Loading <title> (<percent>%)`、`Buffering audio…` | 保留真实传输状态；它们没有自动进入消息栏。 |
| `MainComponent::updateTransportState` → `remotePlaybackError` | 远程播放错误变化时显示错误栏 | 保留实际播放失败。 |
| 同函数 → `NowPlayingCoordinator::getLastError` | 系统媒体集成失败时显示错误栏 | 保留。 |
| 同函数 → `SystemNowPlayingService::snapshot().error` | 读取系统播放器失败时显示错误栏 | 保留。 |
| `NowPlayingCoordinator::project` | 从 selectedTrackTitle/Artist/Album 投影原生媒体信息 | 保留歌曲元数据。 |

### 歌词与封面

| 入口 | 反馈方式 | 处理 |
| --- | --- | --- |
| `showThemeColourPicker` | 无效 HEX 输入错误栏 | 保留可修正的输入错误。 |
| `initialiseListeningControls` 收藏回调 | 收藏操作失败错误栏 | 保留。 |
| 同函数歌词定位回调 | 播放定位失败错误栏 | 保留。 |
| `refreshSourceContent` | 实际封面网络/缓存失败错误栏 | 保留真实错误；没有封面、无封面接口、HTTP 404/410 已由 `PlayerMusicSources::loadArtwork` 返回成功空结果，不弹提示。 |
| `seekSystemPlayback` | 用户定位但系统播放器拒绝时错误栏 | 保留。 |
| `refreshLyricsTrack` | 无歌曲/系统播放器尚未就绪时，歌词区域空状态 | 保留；不进入消息栏。 |
| `reloadLyrics` | 歌词区域 Finding lyrics 加重复歌曲标题 | 保留一个就地请求状态，去掉重复标题。 |
| `applyLyricsResult` | 无歌词/查找失败在歌词区域；成功但缓存写入失败进错误栏 | 保留结果说明和实际存储失败；没有普通“歌词已加载”消息。 |
| `lyricsActionCallback` | 导入/选定/reset 失败可能同时显示区域错误与错误栏，ready 带错误可能再次调用错误栏 | 当前无文档且歌词可见时只显示区域错误；现有歌词保留或旧歌曲写入失败时显示错误栏；成功文档携带缓存错误只处理一次。 |
| `searchLyrics` 请求 | Searching online 加重复歌曲标题 | 去掉重复标题。 |
| `searchLyrics` 失败 | 同时显示区域错误和错误栏 | 空文档且歌词可见时只显示区域错误；已有歌词保留或歌词区域隐藏时用错误栏告知此次替换失败。 |
| `searchLyrics` 无结果 | 区域空状态加 No matching lyrics toast | 删除 toast；无文档显示区域空状态；保留旧歌词时通过原搜索结果菜单显示空结果。 |
| `changeLyricsOffset` | 保存偏移失败错误栏 | 保留，避免让用户误认为设置已保存。 |
| `showLyricsActions` translation/pronunciation 设置 | 保存设置失败错误栏 | 保留。歌词字体配置位于 Appearance。 |
| `enableVisualizerWindows` | 用户请求新分析窗但处于系统播放模式时说明不可用 | 保留具体操作不可用原因。 |

### Online

`OnlineMusicPanel` 没有 `showStatus`/`onStatus` 消息栏调用。所有以下内容属于 Online 页面自身。

| 入口 | 反馈方式 | 处理 |
| --- | --- | --- |
| `updateActions` 请求状态 | 主状态区 Loading…，同时空歌单列 Loading collections…、空专辑列 Loading albums… | 只保留主状态区一个就地请求状态；删除两个重复提示及空专辑分支中请求结束后仍显示 Loading albums 的错误回退。 |
| 同函数失败 | `sources.view().error` | 保留操作失败详情。 |
| 同函数稳定空状态 | 没有目录扩展、没有选目录、无榜单、无专辑、开始搜索指引 | 保留有动作方向的空状态，不弹消息栏。 |
| 同函数统计 | 当前歌曲/专辑/歌手数量与分页 | 保留结果概况。 |
| `playSelection` / `addSelectionToPlaylist` | 添加到收藏/曲库/队列/歌单的页内确认 | 保留离开当前页面才看得到的操作结果；直接播放没有成功提示。 |
| `refreshForProvider` / 导航 / 选中行 | 清理上次 actionFeedback | 已有清理逻辑保留，避免旧确认混到新页面。 |

## MainListening.cpp 当前全部 13 个消息栏调用点

| 行号 | 函数 | 触发与完整消息来源 |
| --- | --- | --- |
| 116 | `showThemeColourPicker` | 自定义强调色 HEX 校验失败；要求六位色值。 |
| 171 | `initialiseListeningControls` | Appearance 歌词外观偏好保存失败；lyricsAppearancePanel.onAppearanceChanged → LyricsService::setAppearance，返回存储错误。 |
| 253 | `initialiseListeningControls` | 收藏写入失败；controller.getLastStatusMessage()。 |
| 273 | `initialiseListeningControls` | 点击歌词定位失败（非系统输入）；controller.getLastStatusMessage()。 |
| 468 | `refreshSourceContent` | 远程封面真实请求、解码或缓存失败；result.getErrorMessage()。空封面不是失败。 |
| 618 | `seekSystemPlayback` | 系统播放器拒绝定位；System player seeking is unavailable.。 |
| 723 | `applyLyricsResult` | 歌词可显示但缓存存储失败；result.error，仅此处报告一次。 |
| 752 | `lyricsActionCallback` | 歌词显式操作失败且保留已有歌词，或旧曲目的写入失败；result.error。当前无文档且歌词区域可见时走局部错误；切换页面后错误栏仍可见。 |
| 784 | `searchLyrics` | 搜索失败并保留已有歌词；response.error。当前无文档且歌词区域可见时走局部错误；切换页面后错误栏仍可见。 |
| 837 | `changeLyricsOffset` | 保存歌词时间偏移失败；result.getErrorMessage()。 |
| 947 | `showLyricsActions` | 保存自动查找歌词开关失败；result.getErrorMessage()。 |
| 957 | `showLyricsActions` | 保存显示译文或显示读音开关失败（两个动作共用同一调用）；result.getErrorMessage()。 |
| 991 | `enableVisualizerWindows` | 用户请求新分析窗口但系统播放模式不提供分析；Analysis is unavailable during system playback.。 |

## 当前局部状态写入点

| 文件及行号 | 函数 | 调用或来源 |
| --- | --- | --- |
| `MainListening.cpp:279` | `initialiseListeningControls` | `lyricsView.setStatus ("Lyrics", "Choose a song to get started.");` |
| `MainListening.cpp:671` | `refreshLyricsTrack` | `lyricsView.setStatus (pending ? "Finding source player" : "Lyrics",` |
| `MainListening.cpp:708` | `reloadLyrics` | `lyricsView.setStatus ("Finding lyrics", {});` |
| `MainListening.cpp:725` | `applyLyricsResult` | `lyricsView.setStatus (lyricsDocument->instrumental ? "Instrumental" : "Lyrics",` |
| `MainListening.cpp:733` | `applyLyricsResult` | `lyricsView.setStatus (result.state == LyricsLoadResult::State::notFound ? "No lyrics found" : "Lyrics unavailable",` |
| `MainListening.cpp:750` | `lyricsActionCallback` | `safe->lyricsView.setStatus ("Lyrics unavailable", result.error);` |
| `MainListening.cpp:776` | `searchLyrics` | `if (! lyricsDocument) lyricsView.setStatus ("Searching online", {});` |
| `MainListening.cpp:783` | `searchLyrics` | `if (! safe->lyricsDocument) safe->lyricsView.setStatus ("Search unavailable", response.error);` |
| `MainListening.cpp:789` | `searchLyrics` | `if (! safe->lyricsDocument) safe->lyricsView.setStatus ("No lyrics found", "Import an LRC file from Lyrics options.");` |
| `MainListening.cpp:799` | `searchLyrics` | `if (! safe->lyricsDocument) safe->lyricsView.setStatus ("Choose a recording", "Select a matching result, or import an LRC file.");` |
| `OnlineMusicPanel.cpp:438` | `playSelection` | `if (action == CatalogTrackAction::playNext) actionFeedback = "Queued " + tracks + " to play next";` |
| `OnlineMusicPanel.cpp:439` | `playSelection` | `else if (action == CatalogTrackAction::library) actionFeedback = "Added " + tracks + " to library";` |
| `OnlineMusicPanel.cpp:440` | `playSelection` | `else if (action == CatalogTrackAction::favourite) actionFeedback = "Added " + tracks + " to favourites";` |
| `OnlineMusicPanel.cpp:441` | `playSelection` | `else if (action == CatalogTrackAction::enqueue) actionFeedback = "Added " + tracks + " to queue";` |
| `OnlineMusicPanel.cpp:469` | `addSelectionToPlaylist` | `actionFeedback = "Added " + juce::String (count) + (count == 1 ? " track to " : " tracks to ") + name;` |
| `OnlineMusicPanel.cpp:762` | `updateActions` | `collectionStatus.setText (juce::String::fromUTF8 (collectionMessage), juce::dontSendNotification);` |
| `OnlineMusicPanel.cpp:766` | `updateActions` | `artistAlbumsStatus.setText (albumsMessage, juce::dontSendNotification);` |
| `OnlineMusicPanel.cpp:769` | `updateActions` | `auto message = v.error.isNotEmpty() ? v.error : v.busy ? juce::String::fromUTF8 ("Loading…") : actionFeedback;` |
| `OnlineMusicPanel.cpp:816` | `updateActions` | `status.setText (message, juce::dontSendNotification); status.setTooltip (message);` |
