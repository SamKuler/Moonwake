# 歌词、阅读窗口与选择器

Moonwake 0.14.0 起支持以下可选样式。使用新增槽位的皮肤在 `manifest.json` 中声明 `minAppVersion` 为 `0.14.0` 或更高。度量写入 `tokens.json` 的 `metrics` 对象，颜色写入 `colors`，字体写入 `fonts`。带点的键名写成一个字符串。长度采用逻辑像素，布局尺寸取整，超出支持范围的数值取最近边界。

## 歌词

`lyrics.view` 由所在页面和断点指定样式。播放器设置预览按当前窗口尺寸、深浅色和播放视图解析 Listening 或 Immersive 的歌词正文。当前页面隐藏歌词时，预览采用该页面展开歌词后的样式。仅设置页回退到 Foundation 时，预览仍从播放页的皮肤读取字号和行距。预览区自身的颜色、内边距、对齐和注释槽来自设置布局。桌面设置预览从独立桌面窗口取得默认字号和行距。

预览刷新时，行距取正文的 `controlStyle.lineGap`，字号按当前原文行的 `line.text` 样式计算。同步歌词的 `line.index` 和 `line.timeSeconds` 对应当前播放位置。没有活动行时，以第 0 行的选中样式估算字号。

用户可以分别覆盖字体、字号和行间距。双击滑块，或按住 Option 或 Command 单击，相应参数恢复跟随皮肤。字体下拉框提供 Follow Skin。重置外观保留翻译和读音开关，以及桌面窗口的位置、行数、透明度、置顶、锁定和鼠标穿透状态。

| metrics 键 | 默认值 | 范围 | 作用 |
|---|---:|---:|---|
| `lyrics.annotationGapRatio` | 0.25 | 0–2 | 原文、读音和译文之间的距离等于当前行距乘此值 |
| `lyrics.wordLift` | 2 | 0–12 | 逐字上移峰值，随文字缩放 |
| `lyrics.wordPendingOpacity` | 0.52 | 0–1 | 当前行中尚未唱到的文字透明度系数 |
| `lyrics.line.wordLift`、`lyrics.line.wordPendingOpacity` | 继承正文 | 同正文 | 为 Mini 单行显示独立设置 |
| `lyrics.blurDistance` | 0.44 | 0.05–1 | 从跟随锚点到完全虚化位置的距离，占视口高度的比例 |
| `lyrics.blurContrastLoss` | 0.36 | 0–1 | 虚化时的最大不透明度衰减 |
| `lyrics.blurContrastRate` | 6 | 0–20 | 让对比度随虚化量更快或更慢变化 |
| `lyrics.desktop.lineHeightRatio` | 1.28 | 1–2.5 | 桌面行高相对当前文字高度的倍数 |
| `lyrics.desktop.futureOpacity` | 0.68 | 0–1 | 后续歌词的不透明度系数 |
| `lyrics.desktop.wordLift`、`lyrics.desktop.wordPendingOpacity` | 0、0.65 | 同正文 | 桌面逐字上移与待唱文字透明度 |
| `lyrics.desktop.margin` | 0 | 0–64 | 窗口边框与正文之间的留白，至少保留 40 像素的内容高度 |

逐字强调使用歌词的时间标记。开启“减少动态效果”后，桌面长句固定显示行首，逐字上移关闭，填色进度继续跟随播放时间。文档虚化使用 `controlStyle.inactiveBlurRadius`，用户选择关闭时直接显示清晰文字。开启后，距离锚点越远的行越模糊。虚化量为 `a` 时，叠加的不透明度系数为 `1 - blurContrastLoss × min(1, a × blurContrastRate)`。手动浏览和悬停查看时保留清晰文字。

桌面入口为 `components/index.json` 中的 `lyrics.desktop`。可选槽 `desktop.content` 指向任意 `lyrics` 样式，`desktop.surface` 指向铺满窗口的 `surface` 样式。窗口只解析一层正文映射。省略正文槽时，直接使用 `lyrics.desktop` 的渲染器和行槽。省略底板时，保留透明窗口。下面的片段展示了继承 Foundation 时的映射，`components/caption.json` 由皮肤包提供。

```json
{
  "lyrics": {
    "desktop": {
      "renderer": "components/caption.json",
      "slots": {
        "line.text": "label.desktopOriginal",
        "empty.title": "label.desktopDetail",
        "empty.detail": "label.desktopDetail",
        "desktop.content": "lyrics.document",
        "desktop.surface": "surface.default"
      }
    }
  }
}
```

## 字体与强调色

`settings.appearance.lyrics.font` 和 `settings.desktop.font` 的 `comboBox` 样式可分别声明 `font.surface`（surface）、`font.search`（textEditor）与 `font.list`（table）。省略底板时使用当前页面的弹出菜单背景。下表中的键共用 `lyrics.fontPicker.` 前缀。

| metrics 后缀 | 默认值 | 范围 | 作用 |
|---|---:|---:|---|
| `minWidth`、`height` | 300、320 | 220–960、200–880 | 弹层至少和选择框等宽，最终尺寸受宿主窗口约束 |
| `windowInset`、`offset` | 12、4 | 0–48、0–32 | 窗口安全边距和弹层到选择框的间隔 |
| `padding`、`gap` | 12、8 | 0–32、0–24 | 内容内边距和搜索框到列表的距离 |
| `searchHeight` | 32 | 28–64 | 搜索框高度 |

`settings.appearance.accentCustom` 的 `textButton` 样式通过 `picker.surface`（surface）和 `picker.input`（textEditor）控制窗口底板与十六进制输入框。从预设菜单进入 Custom 时使用同一映射。底色和样本边线可用 `colors.accentPicker.background`、`colors.accentPicker.swatchBorder` 设置。色样始终显示当前选择的 RGB 值，`colors.accentPicker.swatchText` 的文字颜色按实际色样校正对比度。下表中的键共用 `accentPicker.` 前缀。

| metrics 后缀 | 默认值 | 范围 |
|---|---:|---:|
| `width`、`height` | 320、340 | 240–720、280–800 |
| `padding`、`gap` | 16、12 | 0–32、0–24 |
| `inputHeight`、`swatchHeight` | 32、30 | 28–56、22–56 |
| `swatchBorderWidth`、`swatchTextSize` | 1、14 | 0–6、10–20 |

## 帮助、隐私和第三方许可证

三个阅读窗口共享 `help` 样式。浅色优先读取 `colors.help.listening.*`，深色优先读取 `colors.help.studio.*`，其后依次采用 `colors.help.*`、对应工作区颜色和通用颜色。支持 `background`、`sidebar`、`border`、`text`、`muted`、`title`、`emphasis`。字体使用 `fonts.help.body`、`fonts.help.emphasis`、`fonts.help.title`，省略时继承工作区的正文字体、中等字重字体和标题字体。

窗口打开时采用皮肤推荐尺寸，随后保留用户调整的大小。侧栏最多占窗口宽度的一半。并排的动作在可用区域内等宽收缩。正文按实际阅读区宽度自动换行，侧栏和正文分别滚动。下表中的键共用 `help.` 前缀。

| metrics 后缀 | 默认值 | 范围 |
|---|---:|---:|
| `windowWidth`、`privacyWidth`、`windowHeight` | 880、720、600 | 720–1600、720–1600、460–1200 |
| `sidebarWidth`、`readingWidth` | 窗宽的四分之一，限 238–284、720 | 200–360、320–1440 |
| `padding`、`separatorWidth` | 工作区内边距、1 | 4–28、0–6 |
| `rowHeight`、`groupHeight` | 34、28 | 28–72、20–60 |
| `buttonHeight`、`actionWidth` | 32、172 | 28–64、112–280 |
| `titleHeight`、`captionHeight` | 34、22 | 22–80、16–56，至少容纳实际字高 |
| `bodySize`、`emphasisSize`、`titleSize` | 工作区正文字号、正文字号、工作区设置标题字号 | 10–32、10–36、12–48 |
| `lineSpacing`、`paragraphGap`、`columnGap` | 正文字高的 0.24、0.4、1.6 倍 | 0–32、0–48、4–80 |

组件索引可单独提供 `textEditor.helpSearch`、`textEditor.helpLicence`、`label.helpSection`、`textButton.helpTopic`、`textButton.helpPrimary` 和 `textButton.helpSecondary`。省略时沿用工作区对应控件样式。许可证正文保持只读，并支持文字选择和复制。

## 播放倍率菜单

倍率选项使用页面的 `popupMenu` 样式。`menu.part` 为 `item`，`text.primary` 提供模式名称或微调标题，`text.secondary` 提供实时倍率或微调百分比。选中状态通过 `state.selected` 与 `icon.name` 传递。只绘制主文本的旧样式会在标签区域内给倍率预留空间。`metrics.menu.speedDialWidth` 设置速度微调旋钮的区域宽度，默认为 54，范围为 32–96。
