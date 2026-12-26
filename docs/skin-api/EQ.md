# 均衡器、校准与输出混音

Skin API 1 · Moonwake 0.14.0

使用本页新增的槽位或旋钮上下文时，将清单的 `minAppVersion` 设为 `"0.14.0"` 或更高。尺寸以逻辑像素计。

## 旋钮图层

在 `rotarySlider` 渲染文件根部写入 `"ownsRotaryIndicator": true`，由 `layers` 完整绘制控制台和校准旋钮的底板、刻度、数值弧线与指针。只画底板也可以得到静态外观。省略该项或显式设为 `false` 时，控制台旋钮在底板上补充兼容指针与数值弧线。直接继承 `rotarySlider.consoleKnob` 会沿用内置图层，替换同名渲染文件时以新文件自己的声明为准。独立音量滑杆保持自身图层。拖动、双击复位、数值范围及编辑框提交由应用处理。参见[完整旋钮示例](examples/CompleteThirdParty/components/volume-knob.json)。

| 上下文 | 类型 | 含义 |
|---|---|---|
| `rotary.startAngle`、`rotary.endAngle` | number | 与 `arc` 相同的角度，正右为 0°，顺时针增加。控制台旋钮从 135° 转到 405° |
| `rotary.zero` | number | 跨越零点的量程使用 0 对应的归一化位置，其余量程为 0 |
| `rotary.accent` | color | 当前频段、参数或控件的强调色 |
| `rotary.inspector` | boolean | 检查器内的旋钮为真，可据此选择不同的刻度密度 |
| `value.normalized` | number | 当前值经实际量程映射后的位置，范围为 0–1 |

`controlStyle.trackBounds` 和 `controlStyle.thumbRadius` 在布局时读取当前旋钮的角度、量程、零位和归一化数值，与图层绘制共用同一套映射。

以下指针图层以正右为初始方向。绘制双极弧线时，分别将 `min(rotary.zero, value.normalized)` 与 `max(rotary.zero, value.normalized)` 代入同一插值公式，得到起止角。零点圆点的绘制示例见 [Foundation 旋钮](../../Resources/Skins/Foundation/components/rotarySlider-consoleKnob.json)。

```json
{
  "id": "indicator",
  "type": "line",
  "start": { "x": { "$expr": "bounds.width * 0.55" }, "y": { "$expr": "bounds.height * 0.5" } },
  "end": { "x": { "$expr": "bounds.width * 0.78" }, "y": { "$expr": "bounds.height * 0.5" } },
  "color": { "$context": "rotary.accent" },
  "width": 2,
  "cap": "round",
  "transform": {
    "pivotX": { "$expr": "bounds.width * 0.5" },
    "pivotY": { "$expr": "bounds.height * 0.5" },
    "rotation": { "$expr": "lerp(rotary.startAngle, rotary.endAngle, value.normalized)" }
  }
}
```

[检查器](INSPECTOR.md)通过 `inspector.knob`、`inspector.field`、`inspector.label` 分别绑定旋钮、输入框和说明。说明的 `metrics.console.dialCaptionOpacity` 取值为 0–1，检查器缺省为 0.65，其他位置为 1。设为 1 时，文字透明度完全由标签图层决定。

## 校准表单

`output.calibration` 和混音台的 `panel.strip` 都使用 `outputCalibration`。组件索引的 `slots` 选择样式，渲染文件的 `rowLayout.slots` 指定位置。两者可以分别声明。下表的槽名均带有 `calibration.` 前缀。

| 槽位 | 目标 | 用途与回退 |
|---|---|---|
| `eqMasterBypass` | `textButton` | 整组 EQ 旁路，缺省借用 `eqBypass` 的样式与 `eqBandLabel` 的空间 |
| `eqBypass` | `textButton` | 所选频段的旁路。两个旁路按钮均以 `state.selected` 表示已旁路，`icon.name` 为 `power` |
| `eqType` | `textButton` | 滤波器类型菜单，缺省借用 `polarity` 的样式，与 `eqBand`、`eqBypass` 共用空间 |
| `trimDial`、`delayDial` | `rotarySlider` | 扬声器增益和延时，耳机模式隐藏 |
| `eqFrequencyDial`、`eqGainDial`、`eqQDial` | `rotarySlider` | 频率、增益和 Q。高通和低通模式下，中间旋钮调节斜率 |
| `eqResponse` | `surface` | 可聚焦的响应图底板。图表按下文的颜色、字体和尺寸绘制 |

两个新增的按钮槽位至少为 28 × 28。显式放置 `eqMasterBypass` 会保留完整标题区域，显式放置 `eqType` 会保留完整的频段选择器和频段旁路区域。每个旋钮可以独立放置，至少为 48 × 48，绘制与命中使用整个槽位。缺省样式为 `rotarySlider.consoleKnob`。省略某个旋钮的位置时，应用优先从对应输入框左侧分配空间，其次使用标签右侧，空间不足时保留数值编辑框。

表单超过视口高度时，按扣除滚动条后的宽度重新解析断点。耳机模式将全部 `calibration.eq*` 槽位作为一组上移，保留相对位置，并将状态文字放在组下方。键盘焦点依次经过扬声器、增益、延时、极性、响应图、总旁路、频段、滤波器类型、频段旁路、频率、增益或斜率、Q 和测试信号控件。每组参数先经过旋钮，再经过编辑框。

## 响应曲线与控制点

校准页的 `calibration.eqResponse` 与检查器的 `inspector.plot` 使用相同的频率和增益映射。底板收到的 `state.selected` 表示整组 EQ 旁路。横轴按对数排列 20–20000 Hz，纵轴为 −18 至 +18 dB。拖动控制点改变频率和增益，高通和低通的纵向拖动改变共振。斜率支持 6、12、18、24、36 和 48 dB/oct，默认 12 dB/oct。一阶滤波器（6 dB/oct）仅支持水平拖动，Q 值保留至切回高阶滤波器。Option 拖动或在控制点上滚动可调整 Q，Shift 可微调，数字键 1–8 可选择频段。

底板可以通过 `focused` 变体或 `state.focused` 表达式绘制键盘焦点。正常和旁路状态下都应保持焦点可见。省略焦点样式时，应用使用 `colors.focus` 绘制一层边线。

扣除四边边距后，绘图区至少需要 25 × 4。空间不足时只显示底板，暂停图内选段和编辑，滚轮交给外层容器。尺寸改变会结束当前拖动，空间恢复后可重新拖动。

在 `tokens.json` 中按组写入带点号的键。例如下面的设置会加粗零线、增加选中点半径，并为轴标签预留空间。

```json
{
  "colors": {
    "eq.grid": "#8093AB45",
    "eq.axis": "#8093AB99",
    "eq.trace": "#3B9FD0",
    "eq.ring": "#FFFFFF"
  },
  "metrics": {
    "eq.axisWidth": 2,
    "eq.insetLeft": 36,
    "eq.insetBottom": 26,
    "eq.labelSize": 13,
    "eq.selectedRadius": 7,
    "eq.ringGap": 3,
    "eq.hitRadius": 14
  }
}
```

颜色键共用 `colors.eq.` 前缀。坐标轴、网格、主曲线和旁路曲线分别使用 `axis`、`grid`、`trace`、`bypassTrace`，通道条缩略图也使用这四项。选中环使用 `ring` 和 `bypassRing`，旁路频段的控制点底色为 `bypassHandle`。轴标签、检查器点内编号、校准页读数和旁路提示分别使用 `label`、`handleText`、`readout`、`bypassText`。字体可用 `fonts.eq.label`、`fonts.eq.handle`、`fonts.eq.readout` 指定。

各频段的填色从 0 dB 线向上下边界渐隐，曲线在图表边缘裁切。控制点保留在可操作范围内。

八段强调色使用 `colors.console.eqLowShelf`、`eqPeak1`、`eqPeak2`、`eqPeak3`、`eqPeak4`、`eqPeak5`、`eqPeak6`、`eqHighShelf`。深色文字所在的浅色面板使用同组的 `eqLightLowShelf`、`eqLightPeak1`、`eqLightPeak2`、`eqLightPeak3`、`eqLightPeak4`、`eqLightPeak5`、`eqLightPeak6`、`eqLightHighShelf`。

下表省略 `metrics.eq.` 前缀。绘图和交互按同一组边距计算。透明度限制在 0–1，字号限制在 1–256。

| 键 | 缺省值与用途 |
|---|---|
| `insetLeft`、`insetRight`、`insetTop`、`insetBottom` | 左 29、右 12、下 21。校准页上边距 23，检查器 12 |
| `gridWidth`、`axisWidth` | 网格和零线均为 1，缩略图共用 |
| `traceWidth`、`bypassWidth` | 校准页主曲线 1.65，检查器 1.9，两处旁路虚线 1.4。缩略图两项均为 1.35 |
| `handleRadius`、`selectedRadius` | 校准页为 3.8、5，检查器均为 6.5 |
| `ringGap`、`ringWidth`、`handleOutline` | 选中环与点的间距在校准页为 1.5，检查器为 3.25。选中环和旁路控制点的描边宽度均为 1.4 |
| `hitRadius` | 滚轮命中半径在滚动视口内为 10，其他位置为 14，至少覆盖控制点与选中环 |
| `bandOpacity`、`selectedBandOpacity`、`bypassBandOpacity` | 普通、选中和整组旁路的频段填充透明度分别为 0.14、0.24、0.05 |
| `bypassHandleOpacity` | 整组旁路时控制点的透明度为 0.46 |
| `labelSize`、`handleSize`、`readoutSize` | 分别控制轴标签、编号、读数，默认跟随对应字体 |
| `readoutHeight`、`bypassTextWidth` | 校准页读数行高 18，旁路提示宽 48。行高为 0 时隐藏读数 |

## 输出混音面板

`output.mixer` 的 `row.gain` 与 `row.meter` 通过 `state.selected` 接收静音状态。皮肤可为 `selected` 指定透明度、颜色或其他图层属性。推子按下后 `state.pressed` 为真，指针达到拖动阈值时 `state.dragging` 也为真，释放或禁用时清除两项。`value.display` 包含 dB 单位，最低位置显示 `-inf dB`。

在 `rowLayout.slots` 中放置 `row.editStrip` 即可启用通道条编辑区。标题通过可选的 `panel.heading` 绑定 `label`，缺省沿用 `row.source`。`panel.closeStrip` 绑定关闭按钮，`panel.strip` 绑定校准表单。下表省略 `metrics.outputMixer.` 前缀。

| 键 | 缺省值与用途 |
|---|---|
| `stripMinWidth`、`stripWidthRatio` | 编辑区取最小宽度 320 与面板宽度的 0.5 倍中较大者。最小宽度至少 180，比例范围 0–1 |
| `stripGap`、`dockMinStrips` | 编辑区和通道条之间留 12。剩余空间能容纳 2 条通道及列间距时，编辑区停靠右侧。条数范围 1–16 |
| `stripHeaderHeight` | 标题栏高度 28，至少满足按钮高度，最多占面板高度的一半 |
| `closeStripWidth`、`stripHeaderGap` | 关闭按钮宽度 80，至少 28。按钮与标题间距为 8 |

宽度不足时，编辑区使用整个面板，关闭按钮变为返回按钮。调整窗口尺寸时保留当前扬声器和编辑内容。
