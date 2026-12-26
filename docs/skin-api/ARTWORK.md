# 封面、黑胶和磁带机

Skin API 1 · Moonwake 0.14.0

在布局中放置 `artwork.cover`，把下表的可选槽写入该组件实际使用的 `artwork` 样式。`vinyl.readout` 引用 `label`，其余设备槽引用 `surface`。使用这些槽的包须将 `minAppVersion` 设为 `"0.14.0"` 或更高。省略的部件沿用 Moonwake 的绘制。配置单个轴心即可保留整台设备的其余材质。

## 绘制顺序

1. `frame.background` 绘制底板。若有氛围图，`image-ambience` 决定氛围图的位置、圆角、可见性和透明度。独立的 `artwork.ambience` 还会随播放缓慢漂移。
2. 普通二维封面绘制 `artwork` 主体图层和真实图片。主图缺失时，主体可用 `artwork.hasImage` 显示占位图。三维封套、唱机和磁带机使用设备场景作为主体。`image-clip` 的 `frame` 决定场景构图范围。开启 `clip` 后，绘制和指针命中共用圆角路径。点击须在可见区域内按下并在同一部件的可见区域内松开。已开始的连续拖动可越过裁切边界。
3. 场景先绘制并排展示的封套，再绘制设备。封套正面使用真实图片，缺图时以曲名或 Moonwake 排印。二维黑胶的中心标签使用封面或主体占位图。三维黑胶和磁带盘的标签使用专辑、曲名、艺人等信息印刷。
4. `frame.overlay` 位于最上层。设备获得键盘焦点时，焦点框使用播放键的边界。设备内部的材质槽共享组件的焦点入口。

## 映射设备素材

以下片段可合入 `components/index.json`。在布局中选择 `artwork.device`。示例复用包内的 `components/artwork.json` 和 Foundation 的透明前景。

```json
{
  "artwork": {
    "device": {
      "renderer": "components/artwork.json",
      "slots": {
        "frame.background": "surface.default",
        "frame.overlay": "surface.artworkOverlay",
        "vinyl.spindle": "surface.spindle",
        "vinyl.readout": "label.deckValue",
        "tape.head": "surface.head"
      }
    }
  },
  "label": { "deckValue": "components/deck-value.json" },
  "surface": {
    "spindle": "components/spindle.json",
    "head": "components/head.json"
  }
}
```

在 `components/spindle.json` 中用椭圆绘制轴心。

```json
{
  "apiVersion": 1,
  "target": "surface",
  "layers": [
    { "id": "pin", "type": "ellipse", "frame": { "anchor": "bounds" }, "fill": "#DDA963" }
  ]
}
```

各槽的 `bounds` 和 `contentBounds` 都从部件左上角 `(0, 0)` 起算，单位为部件局部坐标。应用负责缩放、裁切、投影和命中。盘面及盘轴按圆形裁切，其余部件按矩形裁切。皮肤可使用形状、渐变、包内位图或 SVG。替换部件时请为其可见状态提供完整图层，透明区域会露出下层材质。

`artwork.physical` 区分三维与二维，`artwork.part` 区分同一槽的部件。交互部件提供 `state.enabled`、`state.hover` 和 `state.pressed`。开关状态或播放灯使用 `state.selected`。`value.normalized` 取值范围为 0 到 1，具体含义如下。

### 黑胶

| 槽 | `artwork.part` | 绘制与数值 |
| --- | --- | --- |
| `vinyl.plinth` | `plinth` | 三维底座，500 × 420。唱片、活动控件和唱臂位于上方 |
| `vinyl.record` | `record` | 随唱片转动。二维替换沟槽，三维覆盖压片表面。数值为播放或拖动进度，标签仍在上方 |
| `vinyl.labelRim` | `labelRim` | 二维标签边圈。画布边长为唱片直径的 42.5%，上方覆盖直径为唱片直径 40.5% 的中心标签。数值为播放或拖动进度 |
| `vinyl.armBase` | `armBase` | 二维固定轴座及投影，位于唱臂下方。以支点为中心，画布 180 × 180，单位与唱臂相同。数值为抬起程度 |
| `vinyl.arm` | `arm` | 唱臂随支点旋转并投影。数值为抬起程度 |
| `vinyl.spindle` | `spindle` | 轴心，数值为播放或拖动进度。二维悬停时扩大并显示播放动作，三维使用独立播放键 |
| `vinyl.control` | `play`、`rpm`、`pitch`、`lock`、`cue`、`lamp`、`lampSwitch`、`volume` | 三维活动控件。数值依次为按下行程、转速开关位置、变速滑块位置、锁定行程、抬臂程度、灯柱升起程度、灯柱升起程度、音量 |
| `vinyl.lampGlow` | `lampGlow` | 三维照明灯的光晕，画布 96 × 96。灯柱升起时绘制，数值为升起程度。`state.selected` 表示开关已打开 |
| `vinyl.readout` | `pitch`、`rpm`、`lock`、`volume`、`pickup`、`record` | 三维悬停或拖动时的读数。前三项显示转速和变速状态，音量显示分贝，唱针和唱片显示时间。数值对应控件位置，唱针和唱片提供播放或拖动进度 |

唱臂画布为 280 × 1000，支点为 `(100, 190)`，针尖为 `(100, 956.67)`。两种视图共用这对锚点。三维底座的唱片中心为 `(203, 185.05)`，盘直径为 300。播放键中心约为 `(64, 335.61)`，转速开关从 `(107.2, 354.89)` 水平移动 27.6，变速轨道中心为 `(445, 245.58)`，锁定键中心为 `(445, 335.57)`。自绘底座时为这些位置保留控件和刻度空间。

`vinyl.readout` 的画布高 23，宽度随读数长度变化。应用通过 `text.primary` 提供当前读数，`text.align` 为 `center`。在 `components/deck-value.json` 中同时设置底色、圆角和字体。

```json
{
  "apiVersion": 1,
  "target": "label",
  "layers": [
    { "id": "plate", "type": "roundedRect", "frame": { "anchor": "bounds" }, "radius": 5, "fill": "#183638EF" },
    { "id": "value", "type": "text", "frame": { "anchor": "contentBounds" },
      "text": { "$context": "text.primary" }, "align": { "$context": "text.align" },
      "font": { "$ref": "fonts.body" }, "fontSize": 11, "color": "#F8F1DB" }
  ]
}
```

### 磁带机

| 槽 | `artwork.part` | 绘制与数值 |
| --- | --- | --- |
| `tape.body` | `body` | 二维机壳或三维机身底层，数值为啮合程度 |
| `tape.head` | `head` | 二维磁头桥随啮合移动，三维替换前部机械帧。数值为啮合程度 |
| `tape.reel` | `supply`、`takeup` | 左右盘面分别随盘转动。数值为播放或拖动进度。镂空处显示下方的真实带卷 |
| `tape.hub` | `supply`、`takeup` | 位于标签上方，旋转中心和进度与盘面一致 |
| `tape.panel` | `panel` | 叠加在面板底图和操作部件之间。数值为播放或拖动进度 |
| `tape.display` | `display` | 信息屏底板，数值为播放或拖动进度。曲名、时间、音量读数和进度刻度位于上方 |
| `tape.control` | `previous`、`play`、`next`、`shuffle`、`repeat`、`repeatOne`、`queue`、`power`、`volume`、`reference` | 按键数值为按下状态，应用绘制操作符号。音量使用实际旋钮值。参考电平从下至上依次为 0、0.5、1 |
| `tape.indicator` | `play`、`shuffle`、`repeat`、`queue`、`power`、`reference` | 二维提供磁头播放灯，三维提供面板灯。播放灯数值为啮合程度，其他灯的数值为点亮状态 |

面板宽度为 1000，二维高度为 176，三维高度为 200。三维显示屏位于 `(167, 23, 392, 80)`，随缩略图显隐调整正文起点。左右 VU 指针支点约为 `(663.83, 139.72)` 和 `(829.65, 139.72)`。自绘三维面板时，可在刻度、表盘和旋钮处留透明区，沿用内置印刷。

### 图集示例

`components/head.json` 可用一张左右排列的两帧 PNG 表示松开与啮合。应用先将图集宽度缩放到槽宽的两倍，再按啮合程度平移并裁切。制作更多帧时，将宽度乘数换成帧数，将索引改为 `round(value.normalized * (帧数 - 1))`。

```json
{
  "apiVersion": 1,
  "target": "surface",
  "layers": [
    {
      "id": "strip",
      "type": "image",
      "source": "assets/head.png",
      "fit": "fill",
      "frame": {
        "x": { "$expr": "0 - round(value.normalized) * bounds.width" },
        "y": 0,
        "width": { "$expr": "2 * bounds.width" },
        "height": { "$expr": "bounds.height" }
      }
    }
  ]
}
```

图集遵循 Skin API 1 的常规资源约束。单张位图每边最多 4096 像素，解码上限为 64 MiB。整包最多 512 个资源文件、3200 万像素和 128 MiB 解码缓存。缺图报告 `ASSET001`，单图和整包超限分别报告 `ASSET003`、`ASSET004`。安装前请运行 [SkinTool 验证](README.md#验证-sdk)。版本不足报告 `COMPAT005`，上下文使用范围错误报告 `RENDER005`。内置图集的相机参数、切片坐标和帧序列由应用管理，皮肤只提供槽内图层。

## 材质与动效

在 `tokens.json` 的相应分组中设置下列可选键。各键应用于同一皮肤会话中的封面和设备。

| 分组 | 键 | 用途 |
| --- | --- | --- |
| `colors` | `artwork.paper`、`artwork.ink` | 封套纸色、书脊、缺图标题及印刷标签。缺省从封面取色并计算对比色 |
| `colors` | `artwork.shadow`、`artwork.reflection` | 封套投影和反光、三维设备投影及唱片反光线。透明度乘以当前姿态的明暗系数 |
| `colors` | `artwork.vinyl.indicator` | 三维唱机的播放灯、锁定灯、音量线和拾取提示 |
| `colors` | `artwork.tape.indicator`、`artwork.tape.needle`、`artwork.tape.text` | 磁带机的状态色与时间读数、VU 指针、曲名与副标题 |
| `colors` | `artwork.tape.oxide`、`artwork.tape.roller`、`artwork.tape.engraving` | 二维带卷和带路、滚轮顶面、表盘与旋钮等部件的刻度及铭文 |
| `metrics` | `artwork.ambienceDrift`、`artwork.ambienceSpeed` | 氛围图漂移幅度和速度倍率，缺省均为 1。幅度限于 0 到 1，速度限于 0 到 3，任一取 0 即停止漂移 |
| `durations` | `artwork.armLift`、`artwork.armSweep`、`artwork.armMove` | 播放或暂停时的升降、归位或离架摆动、切歌或定位的完整移臂动作。缺省依次为 170、480、720 ms |
| `durations` | `artwork.tapeEngage` | 磁带啮合的指数平滑时间常数，缺省为 80 ms |
| `strings` | `artwork.armEasing` | 使用 `linear`、`easeIn`、`easeOut`、`easeInOut`、`springGentle`。省略或名称未识别时沿用平滑起止曲线 |

时长单位为毫秒，取 0 到 10000 的整数，0 表示直接到达目标。系统开启减少动态效果时，宿主停止自动旋转和漂移，直接更新唱臂与啮合状态。手动拖动继续跟随指针。转速、卷径、实际播放时间、音频处理和操作范围始终由应用控制。
