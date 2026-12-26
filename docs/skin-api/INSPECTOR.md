# 通道检查器

Skin API 1 · Moonwake 0.14.0

在布局中将 `console.inspector` 绑定到 `surface` 样式。该样式的 `layers` 覆盖整个检查器，`slots` 分别控制顶部栏、滚动内容和各个模块。使用检查器槽位时，清单的 `minAppVersion` 至少为 `"0.14.0"`。

## 绘制顺序

1. 主体绘制一次。顶部栏显示检查器开关、通道名、输出去向和 Channel / Rack 页签。
2. `inspector.surface` 位于顶部栏下方，随内容滚动。省略此槽或引用主体自身时，内容区透出主体。需要保留外框、圆角和阴影时，可使用 `metrics.inspector.contentInset` 留出边距。
3. 前级、插入效果和均衡器在内容区上方绘制各自的卡片。插入行底板覆盖行头和展开区，参数底板仅覆盖展开区内的编辑器。
4. 标签、按钮、旋钮和输入框按各自槽位绘制。应用管理选择、拖放、焦点顺序、参数编辑和可访问性名称。

以下片段可合入 `components/index.json` 中检查器样式的 `slots`。样式名可来自本包或继承链。

```json
{
  "inspector.tabs": "surface.tabTray",
  "inspector.tab": "textButton.tab",
  "inspector.heading": "textButton.section",
  "inspector.preamp": "surface.module",
  "inspector.inserts": "surface.module",
  "inspector.equalizer": "surface.module",
  "inspector.power": "textButton.power",
  "inspector.insertRow": "surface.insert",
  "inspector.insertName": "textButton.disclosure",
  "inspector.parameters": "surface.controls",
  "inspector.empty": "label.hint"
}
```

## 样式与状态

所有槽位均为可选项。下表省略共同前缀 `inspector.`。

| 槽位 | 目标 | 内容与状态 |
|---|---|---|
| `surface`、`tabs` | `surface` | 滚动区底板、顶部页签底板。Rack 模式下 `state.selected` 为真 |
| `preamp`、`inserts`、`equalizer` | `surface` | 对应模块展开时 `state.selected` 为真 |
| `insertRow`、`parameters` | `surface` | 单个插入或全部效果旁路时 `state.selected` 为真。插件不可用时，行底板的 `state.enabled` 为假 |
| `plot` | `surface` | 均衡器曲线底板 |
| `title`、`readout` | `label` | 通道名、输出去向和模块摘要。缺省使用 `inspector.label` |
| `insertNumber`、`insertStatus` | `label` | 插入序号、格式或当前状态。依次回退至 `inspector.readout` 和 `inspector.label` |
| `empty` | `label` | 参数面板的空态提示。插件暂时不可用时 `state.enabled` 为假，无可自动化参数时为真。缺省使用 `inspector.label` |
| `label`、`knob`、`field` | `label`、`rotarySlider`、`textEditor` | 旋钮说明、旋钮和数值编辑框，覆盖前级、均衡器和插入参数 |
| `button`、`tab` | `textButton` | 通用按钮、全部展开或折叠、顶部页签。选中的页签使用 `state.selected` |
| `heading`、`insertName` | `textButton` | 模块折叠按钮、插件名称。在相应专用槽中，展开时 `state.selected` 为真 |
| `expand`、`add`、`filter` | `textButton` | 整体收展、添加插入、选择滤波器 |
| `band`、`polarity` | `textButton` | 当前频段和反相开关分别使用 `state.selected` |
| `power` | `textButton` | 均衡器、频段及插入的旁路按钮。旁路时 `state.selected` 为真，`icon.name` 为 `power` |
| `zoom` | `textButton` | 打开独立 EQ 窗口时使用 `openWindow`，窗口打开后使用 `close` |
| `dock`、`window`、`options` | `textButton` | `icon.name` 分别为 `externalLink`、`openWindow`、`more` |

EQ 窗口跟随当前选中的通道，与检查器共享频段选择和参数。窗口沿用 `inspector.equalizer` 底板及曲线、频段、旋钮和读数的槽位。调整窗口大小时，曲线区域随之缩放，检查器内各模块保持原有布局和折叠状态。高通和低通在中间位置提供 Slope 旋钮，双击恢复为 12 dB/oct。切换滤波类型时保留该频段的增益和斜率。

专用文字按钮缺省沿用 `inspector.button`。省略图标按钮槽时保留原有图形，省略 `power` 和 `insertName` 时保留彩色电源图标及名称旁的展开箭头。显式映射这几个槽后，由其渲染器绘制完整按钮，包括图标和焦点。可直接使用 `icon.path`，或在按钮样式中配合 `controlStyle.iconBounds` 绑定 `icon.<名称>`。模块、页签和插入行底板缺省使用混音台色板。

模块标题在文字左侧预留标记区。按钮样式中的 `icon.sectionExpanded` 和 `icon.sectionCollapsed` 分别指定展开与折叠图标，目标均为 `surface`。标题行的添加按钮和滤波器按钮分别使用 `icon.showSection` 与 `icon.menu`。检查器开关根据停靠方向使用 `icon.showLeftInspector`、`icon.hideLeftInspector`、`icon.showRightInspector`、`icon.hideRightInspector`、`icon.showBottomInspector` 或 `icon.hideBottomInspector`。文字层使用 `contentBounds` 可避开标记区。

## 插入区

`inspector.add` 是机架的添加按钮。空机架时，按钮占据首个插槽。加载效果后，按钮移到标题行。渲染器从 `text.primary` 读取当前文字。`inspector.empty` 用于参数面板提示。

插入区会为首个自动展开的编辑器留出空间。内容区的最小高度取 `emptyHeight` 与 `rowHeight + editorHeight` 的较大值，标题行和底部留白另计。只显示插入行的宿主按 `rowHeight` 计算。长列表在可用空间内扩展并滚动，折叠模块后仅保留标题行。

## 尺寸与透明度

在 `tokens.json` 的 `metrics` 中使用带点号的键。尺寸采用逻辑像素，按表中范围限制并取整。以下设置为卡片留出边距，并给展开的插件参数指定首选列宽。

```json
{
  "metrics": {
    "inspector.contentInset": 6,
    "inspector.moduleGap": 10,
    "inspector.rowHeight": 36,
    "inspector.rowGap": 4,
    "inspector.editorHeight": 96,
    "inspector.parameterWidth": 100,
    "inspector.parameterGap": 6,
    "inspector.bypassEditorOpacity": 0.7
  }
}
```

表中省略 `metrics.inspector.` 前缀。三个缺省值依次对应高度低于 540 的 `rightDock`、其余高度低于 600 的检查器和高度至少 600 的检查器。

| 名称 | 缺省值 | 范围 | 用途 |
|---|---:|---:|---|
| `toolbarHeight` | 32 | 32–80 | 顶部栏高度 |
| `tabsWidth`、`tabsInset` | 120、2 | 96–320、0–4 | 页签总宽与内边距，总宽最多占开关右侧空间的一半 |
| `contentInset`、`moduleInset` | 0、10 | 0–12、0–16 | 整个内容区的外边距、每张卡片的水平内边距 |
| `moduleGap` | 4 / 6 / 6 | 0–48 | 卡片间隔 |
| `headingHeight` | 28 / 34 / 38 | 28–80 | 模块标题行高度 |
| `preampHeight` | 40 / 42 / 46 | 40–160 | 前级展开后标题下方的 Trim 和极性控制行高度。收起时在标题行显示增益和极性 |
| `plotHeight` | 80 / 160 / 184 | 80–800 | 曲线首选高度。多个插入共用面板时可缩至 80，剩余空间分给曲线 |
| `bandHeight`、`bandWidth` | 26 / 32 / 32、74 | 26–80、44–256 | 频段行高度、每组按钮的首选宽度。可用宽度低于 480 时八个频段分两行显示 |
| `knobHeight`、`knobWidth` | 40 / 46 / 46、122 | 40–160、64–320 | 均衡器参数行高度、每列的首选宽度 |
| `rackPadding`、`emptyHeight` | 4 / 8 / 8、44 | 0–48、28–120 | 插入区底部留白、首个插入槽最小高度 |
| `rowHeight` | 26 / 28 / 30 | 26–100 | 插入行头高度 |
| `rowGap`、`insertInset` | 2 / 3 / 3、4 | 0–48、0–12 | 插入行间距、行头水平内边距 |
| `numberWidth` | 17 | 14–48 | 序号列首选宽度 |
| `powerWidth` | 18、21、26 | 18–48 | 插入、均衡器、频段的电源按钮首选宽度 |
| `actionWidth` | 23、24 | 20–40 | 插入操作、模块操作的图标按钮首选宽度 |
| `statusWidth`、`extendedStatusWidth` | 34、67 | 26–140、32–180 | 短状态和超过六个字符的状态列首选宽度 |
| `editorHeight` | Channel 56 / 58 / 60，Rack 74 / 84 / 88 | 54–320 | 每个展开面板占用的额外高度，含上下各 2 px 留白 |
| `editorInset`、`parameterInset` | 6、4 | 0–16、0–12 | 参数底板和内部旋钮组的水平内边距 |
| `parameterWidth`、`parameterGap` | 0、0 | 0 或 40–480、0–48 | 插入参数的首选列宽和列间距，宽度为 0 时平分可用空间。EQ 旋钮列间距沿用 `parameterGap`，缺省 4，范围 0–12 |

Channel 模式可展开一个插入，Rack 模式支持同时展开多个插入。每个面板最多显示四个可自动化参数。窄面板会压缩列间距和各列宽度，优先保留插件名称按钮。长名称可通过提示查看全文。拖放、点击和键盘滚动使用最终控件边界。

四个透明度键均取 0 到 1。`bypassBandOpacity` 和 `bypassNameOpacity` 分别控制旁路频段按钮和可用插件的名称，缺省为 0.6。`bypassEditorOpacity` 控制旁路参数面板内的控件，缺省为 0.55。`disabledGainOpacity` 控制禁用的参数旋钮，包括 6 dB/oct 时的 Q，缺省为 0.5。设为 1 时仅保留渲染器各图层自身的透明度。
