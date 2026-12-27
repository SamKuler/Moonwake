# Studio 混音台通道条

Skin API 1 · Moonwake 0.14.0 起

在 `console.mixer` 的 `channelMixer` 样式中配置 `slots`。通道、总线和 Master 共用下表中的槽。每个实例的 `bounds` 对应实际控件区域，点击、拖动、输入和插件操作由应用处理。

## 布局与部位

Mixer 绑定 `master.levels`，宽度达到 370、高度达到 460 个逻辑像素时，`strip.mode` 为 `overview`。尺寸不足或使用旧版布局时为 `compact`。插件和 EQ 在右侧 Channel 或 Rack 编辑。切换布局会保留通道、插入效果和发送的身份。

| 槽名 | 渲染目标 | `strip.part` 与内容 |
|---|---|---|
| `strip.surface`、`master.surface` | `surface` | `surface`，覆盖单个通道或固定 Master 的底板 |
| `strip.namePlate` | `surface` | `namePlate`，总览顶部名称和通道角色共用的底板 |
| `strip.role` | `label` | 总览的 `role` 为角色文字，`roleIcon` 为角色图标。紧凑布局中的 `busBadge` 为 AUX 或 GRP 标记 |
| `strip.insertWell` | `surface` | `insertWell`，总览插入效果区的整块底板 |
| `strip.divider` | `surface` | 紧凑布局的 `headerDivider` 标题分隔线、`faderDivider` 推子区分隔线、`selectionMark` 顶部选中标记和 `dropEdge` 拖放边缘提示 |
| `strip.caption` | `label` | 兼容原有皮肤的标题槽，当前布局使用共享行标题 |
| `strip.name` | `label` | `name`，通道名，虚拟总线支持改名 |
| `strip.gain` | `label` | `trim` 前级，`gain` 推子读数，`sendLevel` 发送读数 |
| `strip.peak` | `label` | `peak`，峰值读数，点击清除峰值与削波提示 |
| `strip.fader`、`strip.meter` | `linearSlider`、`progressBar` | `fader` 通道推子，`meter` 单条电平轨 |
| `strip.vu` | `progressBar` | `vu`，`value.display` 标识 VU、L、R 或 MAX。`value.normalized` 是相对 +3 VU 的线性偏转，0 VU 约为 0.708 |
| `strip.mute`、`strip.solo` | `toggleButton` | `mute` 静音，`solo` 独奏 |
| `strip.action` | `textButton` | `dim`、`mono`，以及紧凑布局的 `addInsert` |
| `strip.route` | `textButton` | `reference` 传统宽版 Master 表头的 VU 设置，`polarity` 极性，`rackMenu` 通道菜单，`output` 输出去向 |
| `strip.insertSlot` | `textButton` | `insert` 打开插件，`insertPower` 旁路，`insertMenu` 菜单，总览的 `addInsert` 添加插件。`overflow` 保留用于兼容早期皮肤 |
| `strip.sendSlot` | `textButton` | `addSend` 添加发送，`send` 选择目标，`sendTap` 切换取样点。选中态为 Pre，常态为 Post。两个状态都保留文字 |
| `strip.sendGain` | `linearSlider` | `sendGain`，紧凑布局中的水平发送推子。省略此槽时使用 `linearSlider.default` |
| `view.power` | `textButton` | 0.14.0 起，Spatial 场景电源。旁路时 `state.selected` 为真，省略时沿用 `strip.route` |
| `view.icon` | `textButton` | Source 和 Spatial 工具栏图标按钮。可在按钮主体中使用 `icon.name`、`icon.path`，也可绑定 `icon.<语义名>` 子槽 |

工具栏按动作选择呈现方式。若 `view.icon` 的主体读取 `icon.name` 或 `icon.path`，它负责绘制整组动作的图标。只绑定部分图标子槽时，应用对其余动作保留文字和对应宽度。例如仅绑定 `icon.reload` 时，重置使用图标，播放模式和视频窗口按钮使用文字。

`strip.namePlate`、`strip.role`、`strip.insertWell`、`strip.divider` 和 `strip.caption` 均为可选绘制槽。省略某槽时，应用保留该部位原有的绘制方式。绑定后由对应 renderer 完整绘制，`bounds` 从部位左上角的 (0, 0) 起算，绘制裁剪到部位内部。这些部位共用通道的 `state.selected`，`state.hover` 仅覆盖当前部位。

总览中的角色文字和图标分别绘制。总线标明 Mono、Stereo 或当前跟随混音布局的通道数。`role` 的 `text.primary` 包含通道角色或 Master 输出格式。当角色文字旁有足够空间时，Master、Aux 和 Group 还会收到一次 12 × 12 的 `roleIcon` 绘制请求，按 `strip.kind` 选择图形。紧凑布局的总线宽度达到 116 时，`busBadge` 收到 24 像素宽的区域和对应缩写。两条分隔线各高 1 像素，`selectionMark` 占 24 × 2 像素，可用 `state.selected` 控制可见性。

`strip.*` 和 `master.surface` 中的 `channel.index` 是控制台通道索引，`channel.sourceLabel` 为通道名，`channel.deviceLabel` 为目的地，`channel.connected` 表示存在输出去向。工具栏、面板和旧输出混音器槽以自身的文字、状态及数值为准，直接引用路由字段时编译器报告 `RENDER005`。

Source、Input、Spatial 和视图工具栏会复用部分通道样式。复用时没有对应路由，索引为 −1，通道与目的地名称为空，连接状态为假。复用时 `strip.mode`、`strip.kind` 和 `strip.part` 为空字符串。为这些区域保留基础图层，再按模式添加专用图层。下面是一层总览专用的 Aux 底色，放入 `strip.surface` 的 `layers`。

```json
{
  "id": "auxSurface",
  "type": "roundedRect",
  "visible": { "$expr": "strip.mode == 'overview' and strip.kind == 'aux'" },
  "frame": { "anchor": "bounds" },
  "radius": 6,
  "fill": "#203948FF"
}
```

## 状态和编辑

| 上下文 | 类型 | 含义 |
|---|---|---|
| `strip.kind` | 字符串 | `speaker` 扬声器，`group` 编组，`aux` 辅助总线，`master` 主输出 |
| `strip.selected`、`strip.hover` | 布尔值 | 当前通道被选中，指针位于通道或其子控件上 |
| `strip.empty` | 布尔值 | 对应的插入效果或发送列表为空时，添加按钮提供此状态 |
| `strip.editing` | 布尔值 | 标签正在输入，或对应插件编辑器已打开 |
| `strip.dropTarget` | 布尔值 | 插件拖入时，标记目标通道底板和插入后紧随其后的效果行。总览中该行折叠时标记溢出按钮，滚动机架中该行位于视口外时在对应的上沿或下沿绘制 2 像素高的 `dropEdge`。追加到末尾时标记添加按钮，原位移动时清除提示 |
| `insert.tile` | 布尔值 | 总览采用图块模式 |
| `insert.name`、`insert.category` | 字符串 | 插件全名，扫描目录中的小写类别。未知类别为空字符串 |
| `insert.color` | 颜色 | 插件类别的提示色。旁路使用弱化色，缺失插件使用警示色 |
| `insert.bypassed`、`insert.available` | 布尔值 | 旁路包含全局旁路。可用性表示插件加载状态 |
| `insert.x`、`insert.width` | 数值 | 子按钮相对当前效果行的横坐标、整行宽度。连续底板可使用 `-insert.x` 和 `insert.width` 作为局部起点和宽度 |
| `insert.hover` | 布尔值 | 效果行包含悬停或带键盘焦点的控件 |

`state.enabled`、`state.hover`、`state.pressed` 和 `state.focused` 描述具体控件。`state.selected` 在底板和名称上表示通道选中，在峰值上表示削波，在按钮上表示开关状态，插入效果的电源按钮选中表示旁路。图块上的 `text.primary` 是缩写。列表优先显示全名，宽度不足时可省去厂商前缀、格式后缀或缩写多词名称。`insert.name` 和悬停提示保留全名。添加和溢出按钮提供适合当前宽度的文字。`icon.name` 为添加插入效果提供 `add`，为电源按钮提供 `power`。

开关按钮随通道宽度排列，每个按钮最大宽度为 64，按钮组居中。

总览中 VU 行高由普通通道宽度、Master 单个表盘的可用宽度和推子行程共同决定。立体声 Master 将表区平分给 L、R，分别调用一次 `strip.vu`。内置表盘的针轴在同一行对齐，标签居中放在针轴下方。窄表优先标注 −5 和 0，空间充足时成对补上 −20 和 +3。自定义表盘可按每次调用的 `bounds` 调整标注密度，刻度和指针共用同一偏转比例。

Dim、Mono 和极性反转按键的选中状态可以和悬停、按下、焦点同时生效。建议为选中底色与交互反馈各设一层，焦点描边保持单层。拖动效果时，若将 A 移到 B 的位置，原顺序 A、B、C 变为 B、A、C，提示落在 C 上。按住 Option 复制时，提示落在 B 上。

名称和读数编辑期间保留标签槽的背景与焦点，`text.primary` 清空。原生输入框接管文字、选区和光标，按名为 `label` 的文字层取得字体、颜色、对齐和边距。建议让这一层在 `strip.editing` 时可见。名称、增益和峰值标签在键盘聚焦时由 `state.focused` 控制焦点反馈，编辑时也可用 `strip.editing`。省略相应状态的标签样式由应用补绘单层焦点框。

通道推子与电平条共用 −60 至 +6 dB 的非线性刻度，−12 dB 在行程中点，推帽中心在上下各 17 个逻辑像素的范围内移动。推子在按下时设置 `state.pressed`，实际拖动后同时设置 `state.dragging`，松开或禁用时清除两者。`value.display` 包含 dB 单位。发送推子单独使用线性 dB 刻度。

## 尺寸与颜色

在 `tokens.json` 的 `metrics` 中填写带点的键名。下表使用 `console.` 前缀。尺寸按逻辑像素取整并限制在给定范围内。应用根据通道数和可用宽度分配整页列宽，Master 固定在右侧，剩余通道可翻页。

| 名称 | 默认值 | 范围 | 用途 |
|---|---|---|---|
| `stripWidth` | 70 / 65 | 总览 56–160，其他 65–160 | 期望最小列宽，空间有限时优先容纳一列 |
| `narrowStripWidth` | 56 | 56–112 | 总览开启窄通道后采用的列宽 |
| `stripGap`、`masterGap` | 总览 3、10，其他 1、8 | 0–12、0–20 | 列间距、Master 左侧间距 |
| `masterWidth` | 自适应 | 总览 126–240，其他 168–240 | Master 宽度，最多占混音台的 40% |
| `gutterWidth` | 56 | 54–88 | 总览左侧行标题栏 |
| `headerHeight`、`routeHeight` | 36–42、22–28 | 36–46、22–32 | 总览标题、前级行高 |
| `valueHeight`、`switchHeight` | 22–26、24–34 | 22–30、24–36 | 总览读数行、开关行高 |
| `eqHeight` | 24–44 | 24–52 | 总览 EQ 行高 |
| `insertHeight`、`tileHeight` | 20–22、21 | 20–26、21–26 | 单行插入效果、图块行距。窄栏的双行插入效果保留 38 |
| `sendHeight` | 38 / 40、40 | 38–60、40–60 | 总览发送槽的尺寸基准、紧凑布局的单槽高度。总览的单行槽高取基准的一半，双行槽高取基准减 4 |
| `faderWidth` | 30 / 34 | 26–42 | 总览推子宽度，窄栏与多声道 Master 上限 34 |
| `faderTickWidth` | 1 | 0–3 | 总览推子刻线粗细 |
| `meterHoldHeight`、`meterSegmentPitch` | 2、4 | 0–6、2–20 | 峰值保持标记高度、旧版机架分段间距 |
| `mutedOpacity` | 0.45 | 0–1 | 静音或被其他通道独奏抑制时，推子和电平条的整体不透明度 |

`colors.console.faderUnity`、`faderMajor`、`faderMinor` 分别控制零点、主刻线和次刻线。相同前缀下的 `meterScale`、`meterCrest`、`meterHold`、`meterClip`、`meterSegment` 分别控制刻度、峰值延长段的覆盖色、保持标记、削波标记和分段线。

微型 EQ 用 `colors.eq.thumbnail` 设置底色。`metrics.eq.thumbnailInset` 默认 1，纵向内缩为横向的 1.5 倍。`metrics.eq.thumbnailRadius` 默认 3。网格、轴线、曲线和旁路线沿用 `colors.eq.grid`、`axis`、`trace`、`bypassTrace` 以及 `metrics.eq.gridWidth`、`axisWidth`、`traceWidth`、`bypassWidth`。
