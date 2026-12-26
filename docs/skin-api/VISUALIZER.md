# 分析仪绘制与面板布局

Skin API 1 · Moonwake 0.14.0

使用本页新增的槽位时，在清单中将 `minAppVersion` 设为 `"0.14.0"` 或更高。图表模式、信号来源、声道及坐标单位见[开发者指南](SKIN_DEVELOPER_GUIDE.md)。

## 图层和独立窗口

`visualizer.view` 的 `layers` 在所有图表下方绘制一次。每幅图通过 `plot.surface` 绘制自己的底板。透明底板会露出工作区背景，实色底板让背景只出现在面板间隙和空白区域。停靠提示由最上层的 `panel.insertion` 绘制。

页面使用 `presentation: "plotsOnly"` 时，布局中的 `visualizer.toolbar` 独立绘制自己的 `layers`。自带工具栏的页面使用工作区的 `toolbar.surface`。两个入口均使用各自所属 renderer 的按钮和状态文字槽。

| `visualizer.view` 的可选槽 | 目标 | 缺省行为 |
| --- | --- | --- |
| `toolbar.surface` | `surface` | 内嵌工具栏透出工作区背景 |
| `panel.emptyAction` | `textButton` | 面板全部移除后的添加按钮沿用 `plot.focus` |
| `plot.window` | `visualizer` | 浮窗沿用当前 Listening 布局选出的 `visualizer.view` 样式 |

浮窗按自身尺寸、缩放、明暗外观和全屏状态选择 Listening 断点。该断点的分析仪样式可以用 `plot.window` 指定一个完整的浮窗 renderer。应用只查找这一层映射，随后从选中的 renderer 解析主体、`controlStyle` 和 `plot.*` 槽。浮窗主体的 `bounds` 覆盖客户区，`contentBounds` 对应扣除外边距后的图表。原生窗口按钮保留安全区域。

以下片段可合入 `components/index.json` 中分析仪样式的 `slots`。示例中的样式名需在同一包或继承链中声明。

```json
{
  "toolbar.surface": "surface.tools",
  "panel.emptyAction": "textButton.addPanel",
  "plot.window": "visualizer.floating"
}
```

## 颜色与能量色带

`controlStyle` 继续定义 `padding`、`itemGap`、`traceWidth`、`gridColour`、`leftColour`、`rightColour` 和 `energyLow`、`energyMid`、`energyHigh`。在 `tokens.json` 中按组声明附加值。应用先查找完整样式名下的 token，例如 `metrics.visualizer.floating.headerHeight`，再查找所有分析仪共享的 `metrics.visualizer.headerHeight`，最后使用下表的缺省值。

在 Options → Signal colours 选择 Theme 时，声谱和瀑布图使用 `gradients.visualizer.energy` 的 2–16 个有序色标。位置 0 代表显示范围下限，1 代表 0 dBFS。应用沿能量轴取色，将半透明颜色合成到 `energyLow` 上。渐变的空间方向仅用于普通图层。省略该 token 时，三个 `energy*` 颜色分别位于 0、0.5、1。

每幅图单独保存用户选择。Monochrome、Ice、Ember、Violet、Inferno、Viridis 和 Phosphor 沿用各自的信号配色，选择 Theme 即恢复跟随皮肤。换色时复用已有历史的能量值，冻结画面保持同一帧和时间位置。

```json
{
  "metrics": {
    "visualizer.headerHeight": 36,
    "visualizer.floating.headerHeight": 44,
    "visualizer.toolbarHeight": 40,
    "visualizer.toolbarActionSize": 36,
    "visualizer.gridWidth": 1.2,
    "visualizer.markerRadius": 3,
    "visualizer.peakDash": 6
  },
  "colors": {
    "visualizer.reference": "#8491A8",
    "visualizer.marker": "#DC922A"
  },
  "gradients": {
    "visualizer.energy": {
      "type": "linear",
      "angle": 0,
      "stops": [
        { "position": 0, "color": "#18212B" },
        { "position": 0.3, "color": "#37539A" },
        { "position": 0.8, "color": "#41B3A3" },
        { "position": 1, "color": "#FFDE89" }
      ]
    }
  }
}
```

## 布局度量

下表键名均省略 `metrics.visualizer.` 前缀。长度使用逻辑像素，应用将数值限制在列出的范围内。标题、按钮、拖动区域和最小布局共用同一组度量。图表空间不足时提供滚动，用户调整过的分区比例随窗口缩放和换肤保留。

| 键 | 范围 | 缺省值和用途 |
| --- | --- | --- |
| `toolbarHeight` | 32–72 | 内嵌工具栏高度 32。独立工具栏由页面布局分配高度 |
| `toolbarActionSize` | 32–72 | 按钮首选尺寸 32，文字按钮按字体扩展。高度受工具栏约束，窄布局保留最小 32 的命中宽度 |
| `toolbarGap`、`toolbarInset` | 0–24 | 按钮间距沿用 `itemGap`，内边距为 0。空间紧张时优先保留操作和设备状态 |
| `headerHeight` | 32–72 | 每幅图的标题栏高度 32 |
| `actionGap`、`titleGap` | 0–24、0–32 | 设置与展开按钮间距、标题和按钮间距，均为 2 |
| `axisGap` | 4–32 | 刻度与图面间距为 `itemGap` 的 60%，至少 4 |
| `legendGap`、`footerGap` | 0–24 | 图例和页脚与图面的间距，分别为 2、4 |
| `emptyActionWidth`、`emptyActionHeight` | 32–480、32–72 | 空面板添加按钮首选 180 × 32，按文字和可用宽度调整 |
| `dividerWidth`、`dividerHitWidth` | 1–8、8–24 | 分隔线默认宽 2，拖动区域默认宽 8。整个面板间隙均可拖动。间隙较窄时，拖动区域向两侧延伸，标题栏内的按钮和标题拖动优先 |
| `insertionOpacity` | 0–1 | 停靠区域预览的整体透明度为 0.25 |
| `windowInset` | 0–48 | 浮窗左、右和下方的边距 12 |

## 线条和透明度

`colors.visualizer.reference` 控制波形零线、声像十字线和极坐标参考线。`colors.visualizer.marker` 控制三维坐标轴及极坐标的两条声道导线。两者默认沿用 `controlStyle.gridColour`。`colors.visualizer.clip` 控制 Polar Level、Polar Sample 外圈及 M/S 菱形边界的过载标记，默认红色。

以下数值也使用 `metrics.visualizer.` 前缀。透明度按信号颜色自身的 alpha 相乘。长度、笔触与透明度仅影响绘制，频率、声道、峰值和历史衰减仍来自分析器。

| 键 | 范围 | 缺省值和用途 |
| --- | --- | --- |
| `gridWidth`、`referenceWidth` | 0.25–6 | 网格、刻度和参考弧 0.65，零线、十字线和三维底网 1 |
| `markerWidth`、`spokeWidth` | 0.25–6 | 声道导线与三维坐标轴 0.8，极坐标其余射线 0.55 |
| `markerRadius` | 0–6 | 极坐标声道导线端点圆半径，0 隐藏圆点 |
| `peakWidth`、`barPeakHeight` | 0.5–6 | 连续频谱峰值线宽为 `traceWidth` 的 80%，至少 0.8。柱状峰值标记高 1 |
| `peakDash` | 0–32 | 峰值虚线每段长 3，设为 0 绘制实线。长路径按 2048 段预算自动放大虚线间隔 |
| `peakOpacity` | 0–1 | 峰值标记 0.9 |
| `curveFillTop`、`curveFillBottom` | 0–1 | 频谱曲线填充上、下端 0.13、0.015 |
| `barTop`、`barBottom` | 0–1 | 频带柱填充上、下端 0.86、0.28 |
| `envelopeWidth` | 0.5–6 | 波形包络线宽为 `traceWidth` 的 73%，至少 0.8 |
| `envelopeFill`、`overlayFill`、`envelopeStroke` | 0–1 | 分行填充 0.25，叠加填充 0.16，包络轮廓 0.84 |
| `waterfallFar`、`waterfallNear` | 0–1 | 三维曲面远端和近端的着色强度 0.16、0.88 |
| `trailOld`、`trailNew` | 0–1 | 三维轨迹旧、新采样 0.07、0.79 |
| `xyOld`、`xyNew` | 0–1 | XY 和 M/S 轨迹旧、新采样 0.2、0.92 |
| `fanFill`、`polarLevelOpacity` | 0–1 | 相对电平扇形填充 0.16，Polar Level 轮廓 0.86，历史填充取轮廓不透明度的一半 |
