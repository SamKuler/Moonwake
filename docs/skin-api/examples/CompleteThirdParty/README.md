# Complete Third-Party Skin

这是可加载的 Skin API 1 示例包，包含 Studio、Listening、Effects、Settings、Library、Collection、Immersive、Mini 和 Online 布局。示例展示曲库、播放队列、插件管理、声道路由、仪表和校准控件的布局与样式；未单独定义的默认样式继承自 `builtin.foundation`。从 **Settings → Appearance → Skin actions → Choose developer folder** 选择此目录可进入开发预览。

完整接口见 [开发者指南](../../SKIN_DEVELOPER_GUIDE.md)，机器可读约束见 [JSON Schema](../../schema/)。

## 检查局部替换

在 Studio 的 38 像素高信号路径栏中，通过 `channelMixer.exampleConsole` 比较 `view.title` 与 `view.value`，在 Spatial 查看 `spatial.inspector` 和对象行高。在 Listening 选择 Vinyl 检查 `vinyl.spindle`。在 Settings 的插件列表比较 1040 × 700 和 1240 × 800 两种窗口。列表可用宽度小于 680 时合并格式与停用标记，达到 680 后显示单独的状态列。校准页频率旋钮使用 `rotarySlider.default` 的自绘指针。音乐来源扫描时 `progressBar.sourceActivity` 绘制进度环。更多入口见[各界面的样式索引](../../SKIN_DEVELOPER_GUIDE.md#11-按界面查找样式)。

## 文件与模块

| 文件 | 公开模块 | 作用 |
|---|---|---|
| `manifest.json` | Manifest | 声明身份、版本、capability 和布局入口；对应 `manifest.schema.json` |
| `tokens.json` | Tokens | 定义本示例使用的颜色、尺寸、字体、渐变和动画时长；对应 `tokens.schema.json` |
| `components/index.json` | Renderer Index | 把稳定 target/style 名映射到 Render Definition；对应 `component-index.schema.json` |
| `components/button-primary.json` | Render Definition | 主操作按钮及状态动画；对应 `render.schema.json` |
| `components/button-neutral.json` | Render Definition | 中性按钮；对应 `render.schema.json` |
| `components/console-bank.json` | Render Definition | 定义调音台面板，在组件索引中绑定通道条、插入按钮、发送和 Master 仪表样式 |
| `components/surface-studio.json` | Render Definition | Studio 共享面板背景；通过工作区断点选择 |
| `components/popup-menu-studio.json`、`tooltip-studio.json`、`scroll-bar-studio.json` | Render Definition | Studio 分支的附属控件样式，通过 ancillaryStyles 绑定 |
| `components/artwork.json` | Render Definition | 可选封面氛围与实际封面的圆角裁切 |
| `components/playlist-grid.json`、`collection-card.json` | Render Definition | 集合网格列宽、间距、卡片几何和交互状态 |
| `components/surface-card.json` | Render Definition | 卡片 surface；对应 `render.schema.json` |
| `components/seek-slider.json` | Render Definition | 进度轨道和拖动柄；对应 `render.schema.json` |
| `components/volume-knob.json` | Render Definition | rotary volume 旋钮；对应 `render.schema.json` |
| `components/plugin-list.json` | Render Definition | 自适应的插件格式和状态列 |
| `components/sourceActivity.json` | Render Definition | 等待、确定进度及减少动态时的指示器 |
| `components/spindle.json` | Render Definition | 黑胶轴心的渐变材质 |
| `components/effect-chain.json` | Render Definition | 效果器行及处理声道选择的槽位布局 |
| `components/output-stage.json` | Render Definition | 多声道电平与 LUFS / True Peak 仪表 |
| `components/output-mixer.json` | Render Definition | 每声道增益、Mute、Solo 的槽位布局 |
| `components/output-calibration.json` | Render Definition | Settings 扬声器校准表单、测试信号与错误状态的槽位布局 |
| `layouts/studio.json` | Layout Definition | Studio 深色工作台结构；对应 `layout.schema.json` |
| `layouts/listening.json` | Layout Definition | Listening 亮色聆听结构；对应 `layout.schema.json` |
| `layouts/effects.json` | Layout Definition | VST3/AU 效果链管理结构；对应 `layout.schema.json` |
| `layouts/settings.json` | Layout Definition | 纵向排列的音频设备、可编辑路由、扬声器校准、插件格式与重配置音频设置、插件筛选、皮肤库；对应 `layout.schema.json` |
| `layouts/library.json` | Layout Definition | 集合分类、搜索及封面网格 |
| `layouts/collection.json` | Layout Definition | 集合封面、说明、播放动作及曲目列表 |

本示例省略部分可选组件，包括 `settings.plugins.formats`、`settings.skins.preview`、`settings.skins.remove` 与 `settings.skins.reload`。其他组件及其行为见开发者指南的 Component Catalog。

Effects、Settings、Library 与 Collection 的基础 root 用于 Listening；`when.workspace: "studio"` 分支提供完整的 Studio 布局，并选择 `surface.studio`。Library 与 Collection 为可选页面。示例要求应用 `0.14.0` 或更高。

Studio 与 Listening 使用 `library.collections` 切换全部歌曲、专辑、艺术家、收藏、命名歌单与播放队列，并用 `library.tracks` 展示当前集合。集合选择器支持歌单名称编辑；`library.newPlaylist` 和 `library.actions` 提供创建、批量编辑与 M3U/M3U8 交换入口。单击选择与当前播放标记相互独立。旧皮肤可继续使用 `queue.table`，每个工作区至少保留一个可见的曲库或队列表格。

Studio 使用 `channelMixer.exampleConsole` 绑定扬声器、Group、Aux 和固定 Master。`surface.exampleInspector` 随选中通道显示前级、插入效果与 EQ。检查器采用 `rightDock` 固定在右侧，各模块独立折叠。收起检查器后，调音台获得更多横向空间。Effects 通过 `effects.channelSelect` 切换通道，`effects.chain` 停靠原生插件编辑器。

Studio 和 Immersive 将 `effects.browser.list` 设为 `popover`。从通道条或检查器添加效果时，浮层与按钮相距 6 像素，窗口留边为 12 像素。单击结果即可添加。Effects 页面沿用固定列表，单击选择，双击或按 Return 添加。

听音方案选择与操作位于 Studio 主区和 Settings Audio 区域；效果链预设位于 Studio 主区及 Effects 页面。选择器支持直接命名与保存失败重试，操作菜单提供保存、覆盖、恢复保存值、重命名、复制、删除和导入导出。Settings Audio 下方的 Speaker calibration 卡片按扬声器身份编辑 trim、delay、polarity，并提供具名声道的 Start test / Stop test；Reset 停止测试并恢复默认校准。

Settings → Audio 展示系统播放开关和说明。系统播放活动时，效果架、输出处理视图和分析页在原区域显示可用性说明，实时输入继续使用 Moonwake 的效果及输出处理。

## 验证

从仓库根目录运行：

    ./build/MoonwakeSkinTool validate docs/skin-api/examples/CompleteThirdParty/
    ./build/MoonwakeSkinTool layout docs/skin-api/examples/CompleteThirdParty/ --workspace studio --size 1040x700
    ./build/MoonwakeSkinTool layout docs/skin-api/examples/CompleteThirdParty/ --workspace listening --size 1240x800
    ./build/MoonwakeSkinTool layout docs/skin-api/examples/CompleteThirdParty/ --workspace effects --size 1040x700 --theme studio
    ./build/MoonwakeSkinTool layout docs/skin-api/examples/CompleteThirdParty/ --workspace library --size 1040x700 --theme studio
    ./build/MoonwakeSkinTool layout docs/skin-api/examples/CompleteThirdParty/ --workspace collection --size 1240x800 --theme listening
    ./build/MoonwakeSkinTool snapshot docs/skin-api/examples/CompleteThirdParty/ --workspace settings --size 1240x800 --theme listening --output /tmp/settings-listening.png
    ./build/MoonwakeSkinTool snapshot docs/skin-api/examples/CompleteThirdParty/ --workspace listening --size 1240x800 --output /tmp/complete-third-party.png

包验证会检查 JSON Schema、语义类型、required component、`focusOrder` 唯一性、最小尺寸和资源预算。

## 扩展方式

本示例包按 [MIT License](LICENSE) 发布，可以复制和修改。基于示例创建自己的皮肤时，必须重新填写 `manifest.json` 的 `id`、`name`、`version`、`author`、`description`、`license`、`minAppVersion`、`capabilities` 和全部 `entrypoints`；请按自己作品的作者信息和兼容范围填写。新增 style 时，在 `components/index.json` 注册并确保 renderer 的 `target` 与该 style 的 target 相同。改变布局时只绑定开发者指南 Component Catalog 中的 ID；业务行为和可访问性名称仍由播放器提供。发布前完成开发者指南的发布检查清单。

Collection 的宽表通过 `cell.artist`、`cell.album` 独立展示艺术家与专辑；其他 table renderer 保留合并元数据列。
