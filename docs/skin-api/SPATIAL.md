# Spatial 声场与检查器

Skin API 1 · Moonwake 0.14.0 起

Spatial 使用当前布局为 `console.mixer` 选定的 `channelMixer` 样式。可在样式的 `slots` 中单独指定侧栏检查器和各区域的渲染器，在 `tokens.json` 中配置网格、扬声器、对象和编辑标记。所有设置均为可选项。

## 组件槽

以下片段可合并到混音台样式的 `slots`，引用 Foundation 中的检查器与标题。

```json
{
  "spatial.inspector": "surface.consoleInspector",
  "spatial.title": "label.data",
  "spatial.port": "textButton.default"
}
```

| 槽名 | 目标 | 区域与状态 |
|---|---|---|
| `view.power` | `textButton` | Spatial 场景电源，0.14.0 起可选。旁路时 `state.selected` 为真。默认皮肤与 Mixer 的插件总旁路共用按钮样式，两个开关独立生效 |
| `spatial.header` | `surface` | 场景顶部的工具栏和状态行。场景旁路时 `state.selected` 为真 |
| `spatial.footer` | `surface` | 场景下方的图例、角度、播放位置和跟踪读数 |
| `spatial.inspector` | `surface` | 侧栏底板和三类编辑页共用的控件样式 |
| `spatial.sidebar` | `surface` | 侧栏视口的固定背景，覆盖检查器底板。Monitor 页选中时 `state.selected` 为真 |
| `spatial.controls` | `surface` | 随参数区滚动。Scene 和 Monitor 分别使用普通态与选中态 |
| `spatial.setup` | `surface` | 随扬声器设置区滚动。Positions 和 Output ports 分别使用普通态与选中态 |
| `spatial.objectRow` | `surface` | 每个对象的行底板，可用 `state.selected`、`state.hover` 和 `state.enabled`。定位等待期间保留行并切到禁用态 |
| `spatial.title` | `label` | 取 `label` 文字层的字体和主文字色，默认来自 `strip.name` |
| `spatial.status` | `label` | 取 `label` 文字层的字体和次要文字色。默认使用 `master.speakers` 的字体和 `strip.peak` 的颜色 |
| `spatial.port` | `textButton` | 硬件端口和虚拟扬声器输入选择器。缺省分别沿用 `master.speakers` 和 `strip.action` |

`spatial.inspector` 指向的 `surface` 可声明 `inspector.knob`、`inspector.field`、`inspector.label` 和 `inspector.button`。三个编辑页使用同一组旋钮、数值框和标签，路径名称编辑框也使用 `inspector.field`。对象的 Follow source 和 Fixed 使用 `inspector.button`，静音与独奏沿用 `strip.mute` 和 `strip.solo`。省略 `spatial.inspector` 时，控件继承当前布局的 `console.inspector` 样式。旧布局缺少检查器时沿用混音台的明暗主题回退。

应用先绘制框架，然后在视口内依次绘制检查器底板、侧栏背景、滚动页面和控件。对象行背景位于名称、电平及混音控件下方。每个区域按实际边界裁切。标题和状态槽提供文字样式，应用负责文本内容、对齐、截断和可访问性名称。

## 颜色与尺寸

在 `tokens.json` 的 `colors` 和 `metrics` 下使用带点的键名。例子使用浅蓝色网格、带圆角的方形标记和较高的对象行。

```json
{
  "colors": {
    "spatial.grid": "#66CCFF40",
    "spatial.axes": "#66CCFF70",
    "spatial.speakerSelected": "#FFBB55FF",
    "spatial.objectSelected": "#FFE89AFF",
    "spatial.direction": "#9BE6FFFF",
    "spatial.path": "#93CAFFFF"
  },
  "metrics": {
    "spatial.gridWidth": 1.25,
    "spatial.markerRoundness": 0.35,
    "spatial.objectRowHeight": 42
  }
}
```

下表各颜色名均带 `colors.spatial.` 前缀。缺省颜色从混音台色板及对应状态推导。颜色采用 `#RRGGBBAA` 格式，透明度会与电平、轨迹衰减或旁路状态叠加。

| 部位 | 颜色名与作用 |
|---|---|
| 框架 | `surface` 框架底色，`scene` 场景底色，`divider` 分隔线，`meterTrack` 电平底轨，`objectList` 对象列表底色 |
| 声道 | `bed` 耳平层，`height` 高度层，`bass` 低频，`hold` 保持峰值及提示，`clip` 削波及错误 |
| 场景 | `floor` 地面及平移平面，`overhead` 高度平面，`outline` 平面轮廓，`grid` 网格，`axes` 中轴，`volume` 对象空间外框，`projection` 投影辅助线 |
| 扬声器 | `cabinet` 箱体底色，`energy` 信号亮起色及电平条，`speakerBadge` 标签底色，`speakerSelected` 选中扬声器色。过载时使用 `clip` |
| 对象 | `object` 标记和列表圆点，缺省按对象 ID 区分颜色。`objectFill` 标记底色，`objectTrail` 历史轨迹，`objectSelected` 选中外框 |
| 监听者 | `compass` 方位环，`listener` 监听者轮廓，`direction` 朝向，`cone` 朝向扇区，`elevation` 俯仰指示 |
| 编辑 | `source` 声源，`left`、`right` 双声源，`path` 运动路径，`knot` 路径控制点，`active` 声场中选中的声道，`editing` 绘制路径时的声源 |

下表各尺寸名均带 `metrics.spatial.` 前缀。尺寸使用逻辑像素，比例和分段数单独标明。应用将取值限制在表中范围，布局尺寸取整。

| 名称 | 默认值 | 范围 | 作用 |
|---|---:|---:|---|
| `headerHeight` | 36 | 32–48 | 工具栏单行高度 |
| `footerHeight` | 30 | 24–44 | 图例和底部读数高度 |
| `sidebarWidth` | 自适应 | 324–440 | 侧栏期望宽度 |
| `meterHeight` | 32 | 30–48 | 场景输入与输出电平区高度，窄屏另加 16 |
| `meterThickness` | 4 | 1–8 | 电平条厚度，对象行按 0.75 倍、立体声大表按 2.5 倍绘制 |
| `panelInset` | 12 | 8–16 | 侧栏左右留白 |
| `rowHeight` | 28 | 26–40 | 参数、模式和页签的标准行高 |
| `rowGap` | 4 | 3–8 | 标准行间距及扬声器按钮列间距 |
| `portRowHeight` | 36 | 32–52 | 端口分配行高 |
| `objectRowHeight` | 38 | 36–60 | 对象列表行高 |
| `gridWidth` | 0.85 | 0.25–4 | 网格线宽 |
| `outlineWidth` | 1.15 | 0.25–5 | 平面轮廓线宽 |
| `gridDivisions`、`overheadDivisions` | 8、4 | 2–32 | 地面和高度平面的每轴分段数，奇数向上取偶数 |
| `speakerWidth` | 1.45 | 0.5–4 | 箱体正面线宽，侧面与单元等比调整 |
| `speakerRadius` | 3 | 0–8 | 箱体正面圆角 |
| `speakerMeterThickness` | 2.5 | 1–5 | 扬声器标签内的电平条厚度 |
| `markerRoundness` | 1 | 0–1 | 标记圆角与半径的比值，0 为方形，1 为圆形 |
| `objectRadius` | 11 | 8–14 | 单对象标记半径。密集对象随间距收缩，分组和三位编号预留 14 |
| `objectWidth` | 1.7 | 0.5–4 | 对象标记线宽 |
| `trailWidth` | 1.8 | 0.5–6 | 对象历史轨迹线宽 |
| `trailOpacity` | 0.68 | 0–1 | 对象轨迹起始透明度，按对象密度和历史长度衰减 |
| `listenerDiameter` | 32 | 26–36 | 耳机标记直径 |
| `sourceDiameter` | 20 | 16–22 | 点声源和双声源中心标记直径 |
| `knotDiameter` | 8 | 6–12 | 路径控制点直径 |
| `directionWidth` | 2 | 1–4 | 朝向箭头宽度 |
| `pathWidth` | 1.6 | 0.5–5 | 运动路径线宽 |
| `activeWidth` | 2 | 1–4 | 选中声道外框线宽 |
| `bypassOpacity` | 0.48 | 0.15–1 | 场景旁路时的声源和路径透明度 |

## 视口与交互

侧栏默认占声场组件宽度的 31%，限制在 324–344 px。指定 `sidebarWidth` 后，应用优先为场景保留 508 px。总宽度低于 832 px 时暂时隐藏侧栏和开关，恢复宽度后沿用当前页面和收展状态。侧栏预留 8 px 滚动条，参数、扬声器设置和对象页共享内容边界。长列表按完整行分配空间，坐标编辑区留在列表下方。

工具栏空间不足时将操作按钮移至第二行。应用从左侧场景扣除底部图例和输入输出电平区计算投影视口，场景宽度低于 484 px 时将输入与输出上下排列。多声道标签按视口高度调整间距与行高。旋转、缩放、选择和拖动共用投影坐标，电平标签遮挡区同时从覆盖层绘制和命中范围中扣除。

按 1、2、3 选择 Speakers、Objects、Combined，按 4 收展 Controls，按 5、6、7 打开对象列表、扬声器设置和 Monitor。可用入口随输入类型与监听方式变化。Esc 依次恢复收起的侧栏、返回上一编辑页、退出 Spatial。Home 复位视角。声道映射、监听者姿态、对象轨迹及播放时钟由应用提供。
