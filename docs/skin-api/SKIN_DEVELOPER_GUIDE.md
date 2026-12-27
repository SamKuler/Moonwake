# Moonwake Skin API 1 开发者指南

- 接口版本：Skin API 1
- 文档状态：开发期稳定契约；公开发布后在 Skin API 1 内保持兼容
- 面向对象：第三方皮肤作者、设计工具作者和自动化构建工具作者
- 兼容版本：各字段与组件分别标注最低应用版本

## 1. Skin API 能做什么

Skin API 允许皮肤包重新定义：

- Studio、Listening、Effects 和 Settings 四个基础响应式布局，以及可选的 Library、Collection、Immersive 和 Mini 页面。
- 应用背景、面板、按钮、开关、下拉框、滑杆、旋钮、列表、仪表和装饰图层。
- normal、selected、hover、pressed、focused、disabled 和 dragging 状态。
- 字体、SVG、图片、渐变、阴影、圆角和状态动画。
- 播放器公开组件的位置、尺寸、层级和键盘焦点顺序。

Skin API 不允许皮肤：

- 执行 JavaScript、Lua、原生代码或 shell。
- 访问网络、任意用户文件、进程、音频缓冲或插件实例；包内资源只能由宿主在验证后读取。
- 改变 Play、Add Music、Scan Plug-ins 等操作的业务含义。
- 注册新的业务事件或调用未公开的播放器方法。

皮肤是一个声明式视图。播放器拥有数据、音频处理、操作行为、键盘语义和可访问性名称；皮肤定义公开组件的布局、绘制和 `focusOrder`。复合组件的行与槽位几何同时用于绘制、原生点击区域、滚动和拖放。

macOS 文件选择器、系统窗口管理按钮和第三方插件编辑器由各自宿主管理，不受 Skin API 控制。

一个皮肤包需提供或继承 Studio、Listening、Effects 和 Settings 四个基础入口。切换工作区时使用同一皮肤，作者可在各入口绑定不同 style，例如 `textButton.primary` 和 `textButton.neutral`。

### 1.1 按界面查找样式

下表列出 Moonwake 0.14.0 的新增绘制入口。使用这些槽位、布局字段和表达式上下文的包将 `minAppVersion` 设为 `"0.14.0"` 或更高。内置皮肤与第三方包遵循同一份组件目录和资源限制。

| 界面 | 配置参考 |
|---|---|
| Studio、混音台、效果器 | [通道条与插入效果](STRIPS.md) · [检查器](INSPECTOR.md) · [均衡器、校准和输出](EQ.md) |
| 声场与图表 | [Spatial 场景与对象](SPATIAL.md) · [分析仪与浮窗](VISUALIZER.md) |
| 曲库、播放队列、设置 | [表格、插件列表与弹层](TABLES.md) · [在线目录、音乐来源与账号](CATALOGUE.md) |
| 播放与阅读 | [封面、唱片与磁带机](ARTWORK.md) · [歌词、帮助与选择器](READING.md) |
| 窗口与过渡 | [网页、视频与系统菜单栏](NATIVE.md) · [页面、抽屉与 Mini 动效](MOTION.md) |

从布局中找到控件的 `style`，再在 `components/index.json` 中查找它的 `renderer` 和 `slots`。主体图层与复合控件内部区域分别绘制。为某个区域单独指定样式时，按槽位目标类型引用已定义或继承的样式。宿主可替换的图形槽留空时保留原有绘制。常规控件槽沿用各组件的默认或继承规则。尺寸、颜色和动画参数在 `tokens.json` 中按类别声明，例如 `metrics.signalPath.rowHeight` 写作 `metrics` 下的键 `"signalPath.rowHeight"`。

[组件索引 Schema](schema/component-index.schema.json) 的 `x-slotTargetsByComponent` 按组件 ID 列出槽位，`x-slotTargetsByRenderer` 按 renderer target 汇总可用映射，包含宿主动态创建的按钮和菜单。嵌套的通道条按钮同样通过自身的 `controlStyle.iconBounds` 放置 `icon.power`、`icon.add` 等图形。实际绘制取决于控件用途。例如标有下拉箭头的按钮会读取 `icon.menu`，普通文字按钮只绘制其文字和主体。

## 2. 快速开始

创建目录：

    MyFirstSkin/
    ├── manifest.json
    ├── tokens.json
    ├── components/
    │   ├── index.json
    │   └── primary-button.json
    └── layouts/
        ├── studio.json
        ├── listening.json
        ├── effects.json
        └── settings.json

最小 manifest.json：

~~~json
{
  "skinApi": 1,
  "id": "com.example.my-first-skin",
  "name": "My First Skin",
  "version": "1.0.0",
  "author": {
    "name": "Example Studio"
  },
  "minAppVersion": "0.7.0",
  "extends": "builtin.foundation",
  "capabilities": ["tokens", "renderers", "layouts"],
  "entrypoints": {
    "tokens": "tokens.json",
    "components": "components/index.json",
    "layouts": {
      "studio": "layouts/studio.json",
      "listening": "layouts/listening.json",
      "effects": "layouts/effects.json",
      "settings": "layouts/settings.json"
    }
  }
}
~~~

开发预览：在 **Settings → Appearance → Skin actions → Choose developer folder** 选择目录。应用验证后进入预览；已有开发目录时，该入口显示为 **Reload folder**，对应可选组件 `settings.skins.reload`。

独立验证：运行 `MoonwakeSkinTool validate`。

安装使用：先用 Skin Tool 打包为 `MyFirstSkin.moonwake-skin`，再通过 **Import skin → Preview → Apply** 导入并应用。开发目录只供预览。

播放器启动时恢复有效的开发目录路径并保持已应用皮肤；点击 Reload folder 后重新捕获目录快照并执行完整校验。

`schema/` 中的 JSON Schema 由 `SkinSchemaRegistry` 通过 `MoonwakeSkinTool schema` 生成，定义字段、类型和枚举。本文解释其语义，`verify-docs` 检查文中的 JSON 示例和完整示例包。Schema、指南与示例应保持一致。

### 2.1 可直接运行的完整示例

`docs/skin-api/examples/CompleteThirdParty/` 是可直接加载的 Skin API 1 参考包，包含四个基础布局、曲库总览和集合详情、tokens、renderer index，以及按钮、封面、歌单网格、效果链和输出仪表等 renderer。示例满足全部 required component 规则，并选用曲库集合、歌单编辑、插件筛选、格式开关、输出 Mixer 等可选组件；完整目录见第 10 节 Component Catalog。从仓库根目录执行：

    ./build/MoonwakeSkinTool validate docs/skin-api/examples/CompleteThirdParty/
    ./build/MoonwakeSkinTool layout docs/skin-api/examples/CompleteThirdParty/ --workspace listening --size 1240x800
    ./build/MoonwakeSkinTool snapshot docs/skin-api/examples/CompleteThirdParty/ --workspace listening --size 1240x800 --output /tmp/complete-third-party.png

快照默认使用 representative 状态：当前 workspace 按钮为 selected，首个可聚焦控件为 focused。视觉验收可附加 `--state normal|hover|pressed|selected|focused|disabled`，把同一状态注入全部公开组件 renderer；这可生成可比较的状态矩阵，同时仍经过生产 SkinRenderer，且不会启动音频设备。

Skin Tool 的 verify-docs 命令会解析本文每个 json fenced block；对带 `skin-doc-test` 标记的完整文档执行对应 Schema 和语义校验，并用同一编译器验证完整示例：

    ./build/MoonwakeSkinTool verify-docs --guide docs/skin-api/SKIN_DEVELOPER_GUIDE.md --example docs/skin-api/examples/CompleteThirdParty/

示例目录中的 README.md 说明各文件的用途。字段约束以生成的 Schema 为准，行为语义以本指南相应章节为准。

## 3. 发布包和路径规则

### 3.1 两种输入形式

- 开发目录：未压缩目录，允许手动 Reload。
- 发布包：扩展名为 .moonwake-skin 的 ZIP 文件。

两种形式的根目录结构完全相同。

### 3.2 路径

- JSON 中一律使用相对于包根目录的正斜杠路径。
- 路径区分大小写，即使当前文件系统不区分。
- 不允许绝对路径、反斜杠、..、符号链接或包外资源。
- 不允许空 segment、"." segment、NUL、加密 ZIP 或多卷 ZIP。
- 单条路径最长 512 UTF-8 bytes，单个 segment 最长 255 bytes，归档最多 2048 entries。
- 所有路径必须使用 Unicode NFC 规范化。
- NFC 后重复、以及 Unicode case-fold 后重复的路径会被拒绝，避免在不区分大小写的文件系统上覆盖。此规则在 macOS 和 Windows 上一致。
- Windows 版本使用系统 ICU 进行 Unicode 规范化，需要 Windows 10 1903 或更高版本。
- assets/ 之外的资源引用会被拒绝。

有效：

    assets/icons/play.svg

无效：

    ../shared/play.svg
    /Users/me/play.svg
    assets\icons\play.svg

### 3.3 固定资源限制

| 项目 | 限制 |
|---|---:|
| .moonwake-skin 压缩大小 | 25 MiB |
| 解压后总大小 | 100 MiB |
| ZIP entry 数 | 2048 |
| 路径 / segment | 512 / 255 UTF-8 bytes |
| 单个 JSON | 2 MiB |
| 单张位图 | 4096 × 4096 |
| 单张位图解码内存 | 64 MiB |
| 全包位图总像素 | 32,000,000 |
| 全包图片解码缓存 | 128 MiB |
| 资产文件总数 | 512 |
| 单个字体 | 12 MiB |
| 布局和声明绘制节点总数 | 5000 |
| 单个 Render Program 最坏展开绘制操作 | 5000 |
| 最大嵌套深度 | 32 |
| 单个 SVG XML 元素 | 10,000 |
| 全包 SVG XML 元素 | 100,000 |
| 全包 SVG path command | 250,000 |
| 单个 Render Program 阴影层 | 8 |
| 单帧阴影离屏像素预算 | 16,000,000 |
| 单条表达式词法单元 | 256 |
| 同时活动动画 | 128 |
| 单段动画时长 | 10000 ms |

SVG 解析器禁用 DTD 与 entity。允许元素仅为 svg、g、path、rect、circle、ellipse、line、polyline、polygon、defs、linearGradient、radialGradient、stop、clipPath；允许属性仅为对应几何属性、fill、stroke、stroke-width、stroke-linecap、stroke-linejoin、opacity、transform、gradientUnits、gradientTransform、stop-color、stop-opacity、id 和 clip-path。url() 只能引用同文件 #id。script、style、事件属性、image、foreignObject、外链与远程资源一律拒绝。

## 4. manifest.json

### 4.1 完整示例

~~~json
{
  "skinApi": 1,
  "id": "io.meridian.warm-hifi",
  "name": "Warm Hi-Fi",
  "version": "1.2.0",
  "author": {
    "name": "Meridian Audio Design",
    "url": "https://example.invalid"
  },
  "description": "A warm listening-room skin.",
  "license": "MIT",
  "minAppVersion": "0.7.0",
  "extends": "builtin.foundation",
  "capabilities": ["tokens", "renderers", "layouts", "assets", "animations"],
  "entrypoints": {
    "tokens": "tokens.json",
    "components": "components/index.json",
    "layouts": {
      "studio": "layouts/studio.json",
      "listening": "layouts/listening.json",
      "effects": "layouts/effects.json",
      "settings": "layouts/settings.json"
    }
  }
}
~~~

### 4.2 字段

| 字段 | 类型 | 必需 | 规则 |
|---|---|---|---|
| skinApi | integer | 是 | Skin API 1 固定为 1 |
| id | string | 是 | 反向域名，小写 ASCII，最长 128 |
| name | string | 是 | 1 至 80 个 Unicode 字符 |
| version | string | 是 | SemVer，不允许省略 patch |
| author.name | string | 是 | 1 至 80 个字符 |
| author.url | string | 否 | http 或 https URL，仅作为文字展示，不由应用打开或加载 |
| description | string | 否 | 最长 500 个字符 |
| license | string | 否 | SPDX ID 或自定义短名称 |
| minAppVersion | string | 是 | SemVer |
| extends | string | 否 | Skin API 1 只允许 builtin.foundation |
| capabilities | string[] | 是 | 条目唯一，排列顺序不限 |
| integratedTitleBar | boolean | 否 | 默认 false；macOS 原生窗口按钮与皮肤顶栏融合 |
| entrypoints.tokens | path | 否 | 省略时继承基础 tokens |
| entrypoints.components | path | 否 | 省略时继承基础 renderers |
| entrypoints.layouts | object | 否 | 四个基础入口可继承 Foundation；library、collection、immersive、mini 为可选入口 |

ID 必须匹配：

    ^[a-z0-9]+([.-][a-z0-9]+)+$

### 4.3 Capabilities

Skin API 1 已知 capability：

- tokens
- renderers
- layouts
- assets
- animations

`integratedTitleBar` 从应用 0.12.0 起可用。设为 true 时，macOS 将内容延伸至窗口顶部，隐藏独立窗口标题并保留原生窗口按钮。普通窗口各视图需为左上角 96 × 28 逻辑像素的窗口按钮区留白，或将工具栏操作放在该区域右侧；Mini 的顶部按钮区由宿主预留。窗口和主内容的空白背景支持 macOS 原生拖动，交互控件保留各自的鼠标操作。声明作用于整个皮肤，保持工作区切换时窗口边界稳定。省略或设为 false 时沿用原生标题栏和原有可用内容边界，Foundation 与既有第三方皮肤继续保持原布局。其他平台保持原生窗口装饰。声明该字段需将 minAppVersion 设为 0.12.0 或更高。

manifest 声明了某项 capability，但未提供相应入口或内容时产生错误。播放器不认识的 capability 产生 COMPAT003 错误。

## 5. Tokens

### 5.1 文件结构

~~~json
{
  "colors": {
    "app.background": "#CBC4B8",
    "surface.primary": "#EEE9E0",
    "surface.secondary": "#E3DDD3",
    "control.default": "#D8D0C4",
    "control.active": "#D69762",
    "text.primary": "#292A28",
    "text.secondary": "#5E5A53",
    "focus": "#A85F38",
    "danger": "#B75445"
  },
  "metrics": {
    "radius.surface": 12,
    "radius.control": 7,
    "stroke.default": 1,
    "space.xs": 4,
    "space.sm": 8,
    "space.md": 12,
    "space.lg": 20
  },
  "durations": {
    "control.fast": 90,
    "control.normal": 150
  },
  "fonts": {
    "display": {
      "families": ["Avenir Next", "sans-serif"],
      "weight": 700
    },
    "body": {
      "families": ["Avenir Next", "sans-serif"],
      "weight": 400
    },
    "data": {
      "families": ["SF Mono", "monospace"],
      "weight": 400
    }
  },
  "gradients": {
    "knob.metal": {
      "type": "linear",
      "angle": 135,
      "stops": [
        { "position": 0, "color": "#F0EADF" },
        { "position": 0.52, "color": "#B9B3A8" },
        { "position": 1, "color": "#77736D" }
      ]
    }
  },
  "strings": {
    "appearance": "light"
  }
}
~~~

### 5.2 Token 类型

| 分组 | 值类型 |
|---|---|
| colors | #RRGGBB 或 #RRGGBBAA，alpha 在末尾 |
| metrics | 有限 JSON number，逻辑像素 |
| durations | 0 至 10000 的毫秒整数 |
| fonts | Font Object |
| gradients | Gradient Object |
| strings | 最长 256 字符的字符串 |

所有数字必须为有限值。NaN、Infinity 和科学计数法溢出会被拒绝。

### 5.3 引用

任何支持 token 的属性都可以使用：

~~~json
{ "$ref": "colors.control.active" }
~~~

引用目标必须存在且类型兼容。引用在导入时解析，循环引用产生 TOKEN004。

皮肤可以覆盖 builtin.foundation 的同名 token，也可以定义自有 token。第三方自有 token 应以 vendor. 前缀组织，例如 colors.vendor.meridian.recordRed。

### 5.4 字体

系统字体：

~~~json
{
  "families": ["Avenir Next", "Helvetica Neue", "sans-serif"],
  "weight": 600,
  "italic": false,
  "tracking": 0
}
~~~

`sizeUnit` 选择 `fontSize` 的尺寸语义，省略时为 `"height"`，保持既有皮肤的排版。

| sizeUnit | fontSize 含义 | tracking 含义 |
|---|---|---|
| height | 字体 ascent 与 descent 之和，单位为逻辑像素 | 字体行高的比例 |
| em | 字体 em 方框尺寸，单位为逻辑像素，与 CSS px 字号对应 | em 尺寸的比例 |

例如 `"sizeUnit": "em"` 配合 `fontSize: 34`，以 34 个逻辑像素绘制字形的 em 方框；实际行高由字体度量决定，布局应为其保留足够高度。声明 `sizeUnit` 的皮肤要求 `minAppVersion: "0.12.0"` 或更高。字形度量、文字测量、编辑控件和 renderer 共用相同的字体解析。

`lineHeight` 在 `fontSize` 确定字形尺寸后设置行框；`sizeUnit: "height"` 先按字体原始度量换算 em 尺寸，再应用行高。该字段可选，取值 1–3，表示相邻文字基线之间的距离相对于 em 尺寸的倍数。例如正文使用 `1.45`，紧凑展示标题使用 `1.12`。播放器将额外行距平均分配到基线上方与下方，并将基线限制在行框内；字形尺寸、字宽及 em 字距保持稳定。省略该字段时使用字体自身的 ascent/descent 度量。`lineHeight` 同时用于 renderer、文字测量与编辑控件，要求 `minAppVersion: "0.12.0"` 或更高。行框可高于字形，也可更紧凑；布局仍需为实际内容保留足够空间。

`system-ui` 使用 JUCE 的平台界面字体接口，再按 `weight` 匹配原生可用样式；macOS 由 CoreText 提供系统 UI 字体。正文可使用 `["system-ui", "Helvetica Neue", "sans-serif"]`，展示标题可单独指定 `Avenir Next`。

包内字体：

~~~json
{
  "source": "assets/fonts/ExampleSans-Regular.ttf",
  "families": ["Example Sans"],
  "weight": 400
}
~~~

如果 source 字体成功加载，该文件中的具体 typeface 优先；如果未声明 source 或加载失败，按 `families` 顺序选择第一个在当前平台可用的字体族，再匹配该字体族的字重与斜体样式。未安装的字体族会被跳过，例如 `SF Mono` 不可用时，`["SF Mono", "Menlo", "monospace"]` 会继续选择可用的 `Menlo`；后续字体族仍可用于缺失字形回退。`sans-serif`、`serif` 和 `monospace` 是三个大小写不敏感的精确逻辑别名，分别映射到 JUCE 在当前平台上的默认无衬线、衬线和等宽字体。它们不是名为这些字符串的物理字体，也不会进行前缀或模糊匹配。

`weight` 是数值字重请求，不是简单的 regular/bold 开关。播放器读取候选系统字体的真实 style 名称，把常见名称归一为下列权重，并选择与请求值距离最近且斜体状态一致的样式：

| style 名称类别 | 权重 |
|---|---:|
| Thin、Hairline | 100 |
| Ultra Light、Extra Light | 200 |
| Light | 300 |
| Regular、Book、Roman、Plain | 400 |
| Medium | 500 |
| Semi Bold、Demi Bold | 600 |
| Bold | 700 |
| Extra Bold、Ultra Bold | 800 |
| Black、Heavy | 900 |

斜体不匹配的代价高于任何字重距离，因此 `500 + italic` 会优先选择 `Medium Italic`，而不是非斜体 Medium。若字体没有相同斜体状态，才使用最接近的可用样式。包内字体与系统 fallback 仍受每个 Skin Session 的资源命名空间和包字体隔离规则约束。皮肤作者必须拥有分发字体的许可。

## 6. 值、上下文和表达式

### 6.1 四种值

字面量：

~~~json
{ "fill": "#D69762" }
~~~

Token 引用：

~~~json
{ "fill": { "$ref": "colors.control.active" } }
~~~

上下文引用：

~~~json
{ "text": { "$context": "text.primary" } }
~~~

表达式：

~~~json
{ "radius": { "$expr": "min(bounds.width, bounds.height) * 0.5" } }
~~~

包含 $ref、$context 或 $expr 的对象不能包含其他字段。

### 6.2 表达式语法

允许：

- 有限数字、true、false。
- 使用单引号的 UTF-8 字符串；允许反斜杠、单引号、换行和制表符转义，不允许插值。
- 使用 color('#RRGGBB') 或 color('#RRGGBBAA') 构造 color。
- 小括号。
- +、-、*、/。
- ==、!=、<、<=、>、>=。
- and、or、not。
- min(number...)、max(number...)、clamp(number, number, number)、abs(number)、round(number)、lerp(number, number, number)。
- alpha(color, number) 和 mix(color, color, number)，比例 clamp 到 0 至 1，mix 使用预乘 alpha 的 linear-sRGB 插值。
- token.<group>.<name> token 引用。
- 由 renderer target 声明的白名单上下文路径。

不允许：

- 赋值。
- 数组或对象构造。
- 自定义函数。
- 循环、递归。
- 动态字段访问。
- 字符串拼接。
- 文件系统访问、系统时钟、随机数或网络。

静态类型只有 number、boolean、string 和 color，没有隐式转换。+、-、*、/ 与有序比较只接受 number；== 和 != 要求两侧同类型；and、or、not 只接受 boolean，and 与 or 短路。

优先级从高到低：

1. 函数、token/context 引用和小括号。
2. unary - 与 not。
3. * 与 /。
4. + 与 -。
5. ==、!=、<、<=、>、>=。
6. and。
7. or。

除法分母为零返回 number 0，并在当前 Skin Session 记录一次 EXPR021 warning。其他非有限结果记录 EXPR020，使用该属性在 renderer target 中定义的默认值。token 在导入时解析为带类型常量；token 类型与表达式位置不兼容时导入失败。

### 6.3 通用 Render Context

所有 renderer 可以读取：

| 路径 | 类型 | 含义 |
|---|---|---|
| bounds.x | number | 本地绘制区左侧，通常为 0 |
| bounds.y | number | 本地绘制区顶部，通常为 0 |
| bounds.width | number | 绘制宽度 |
| bounds.height | number | 绘制高度 |
| contentBounds.* | number | 扣除组件内容边距后的区域 |
| scaleFactor | number | 显示缩放 |
| state.enabled | boolean | 控件是否可用 |
| state.hover | boolean | 指针是否悬停 |
| state.pressed | boolean | 是否按下 |
| state.focused | boolean | 是否需要显示键盘焦点反馈；鼠标点击取得的焦点不启用该状态，Tab 导航启用 |
| state.selected | boolean | 按钮、开关或行是否选中 |
| state.dragging | boolean | 是否拖动 |
| value.normalized | number | 0 至 1 的归一化值 |
| value.minimum | number | 控件最小值 |
| value.maximum | number | 控件最大值 |
| value.display | string | 应用生成的显示值 |
| text.primary | string | 主文本 |
| text.secondary | string | 次文本 |
| text.align | string | 应用提供的语义文字对齐；九个值见下文 |
| icon.name | string | 应用提供的语义图标名 |
| icon.path | string | 应用提供的 24 × 24 SVG 图标路径。适用于 textButton 及其 icon slot，0.14.0 起也适用于 popupMenu |
| menu.leadingWidth | number | popupMenu 当前层级的图标或勾选列宽，单位为逻辑像素，0.14.0 起可用 |
| menu.hasSubMenu | boolean | popupMenu 当前项是否带子菜单，0.14.0 起可用 |

未被某个组件提供的路径不能引用；编译器根据 renderer target 检查。

`text.align` 的可能值为 `topLeft`、`top`、`topRight`、`left`、`center`、`right`、`bottomLeft`、`bottom`、`bottomRight`。Text layer 可以写：

~~~json
{
  "align": { "$context": "text.align" }
}
~~~

这是对齐可随组件语义变化的唯一动态形式；Skin API 1 的 `align` Schema 不接受 `$expr`。Renderer 若写字面量，例如 `"align": "center"`，该字面量就是有意覆盖，不读取组件的 `text.align`。

### 6.4 应用主题色

应用 0.12.0 起，全部 renderer target 与复合 slot 提供四个 `color` 类型上下文：

| 路径 | 用途 |
|---|---|
| `appearance.accentLight` | 浅色表面的强调色 |
| `appearance.onAccentLight` | 浅色强调色上的文字与图标 |
| `appearance.accentDark` | 深色表面的强调色 |
| `appearance.onAccentDark` | 深色强调色上的文字与图标 |

主题色在 Appearance 中选择，独立于亮暗、工作区及音频状态保存。浅深变体分别以 `#E8E8E8`、`#303030` 为参考表面调整至至少 4.5:1 对比度；对应前景选取对比度较高的黑色或白色。皮肤采用其他表面色时，应校验自己的最终对比度。

~~~json
{ "fill": { "$context": "appearance.accentLight" } }
~~~

~~~json
{ "fill": { "$expr": "alpha(appearance.accentLight, 0.12)" } }
~~~

主题色为可选能力。既有 `$ref` token 继续使用皮肤自己的配色；绑定 `appearance.*` 的 renderer 跟随应用主题色。使用这些上下文的包将 `minAppVersion` 设置为 `0.12.0` 或更高。

## 7. Renderer Index

components/index.json 将 style 名映射到 renderer 文件：

~~~json
{
  "textButton": {
    "primary": "components/primary-button.json",
    "neutral": "components/neutral-button.json",
    "danger": "components/danger-button.json",
    "effectSlotAction": "components/effect-slot-action.json",
    "effectSlotDanger": "components/effect-slot-danger.json"
  },
  "toggleButton": {
    "default": "components/toggle.json"
  },
  "comboBox": {
    "default": "components/combo.json"
  },
  "linearSlider": {
    "default": "components/linear-slider.json",
    "seek": "components/seek-slider.json"
  },
  "rotarySlider": {
    "default": "components/knob.json"
  },
  "progressBar": {
    "default": "components/progress.json"
  },
  "table": {
    "queue": {
      "renderer": "components/queue-table.json",
      "slots": {
        "header.surface": "surface.tableHeader",
        "header.text": "label.tableHeader",
        "row.surface": "surface.tableRow",
        "cell.title": "label.tableCell",
        "cell.location": "label.tableCellMuted",
        "cell.duration": "label.tableCellData"
      }
    }
  },
  "label": {
    "tableHeader": "components/table-header-label.json",
    "tableCell": "components/table-cell-label.json",
    "tableCellMuted": "components/table-cell-muted-label.json",
    "tableCellData": "components/table-cell-data-label.json",
    "effectSlotName": "components/effect-slot-name.json"
  },
  "surface": {
    "card": "components/card.json",
    "tableHeader": "components/table-header-surface.json",
    "tableRow": "components/table-row-surface.json",
    "effectSlot": "components/effect-slot-surface.json",
    "dragIndicator": "components/drag-indicator.json"
  },
  "outputStage": {
    "default": "components/output-stage.json"
  },
  "effectChain": {
    "default": {
      "renderer": "components/effect-chain.json",
      "slots": {
        "slot.surface": "surface.effectSlot",
        "slot.name": "label.effectSlotName",
        "slot.bypass": "textButton.effectSlotAction",
        "slot.editor": "textButton.effectSlotAction",
        "slot.remove": "textButton.effectSlotDanger",
        "slot.dragIndicator": "surface.dragIndicator"
      }
    }
  }
}
~~~

Style 的完整名称为 target.variant，例如 textButton.primary。布局绑定的 style target 必须与组件描述符要求的 target 相容。

简单 style entry 是 renderer 文件路径。复合组件使用对象 entry：renderer 绘制组件整体，slots 把组件内部稳定的调用点绑定到其他 style。slot 名由 target/Component Catalog 固定，不能自定义；style 引用的 target 必须与该 slot 的类型一致。具有语义图标的 textButton 额外公开 `icon.<semantic>` surface slot；只有 style 显式绑定该 slot 时才绘制图标，旧皮肤因此保持原样。

复合组件中逐行或逐槽变化的专属 Context 只在对应 slot 调用时有效，并会继承到该 slot 绑定的子 renderer；例如 pluginList 的 `plugin.*` 可用于 `row.surface` 绑定的 surface renderer 和 `row.name` 绑定的 label renderer。复合组件自身的主体 renderer 每个组件只调用一次，因此不能引用逐行字段。`effects.browser.list` 的键盘焦点可以由 `row.surface` 表达；选中行接收 `state.focused`，采用此方式时，该 slot 的样式须提供可见焦点反馈；既有列表主体的焦点反馈继续有效。只读的 `settings.plugins.knownList` 使用列表主体表达焦点。编译器分别校验主体与 slot 上下文，避免导入成功后才出现缺值。

### 7.1 复合组件的行布局（应用 0.5.0）

#### 列表内容裁切

应用 0.6.1 起，table、channelMap、pluginList、skinList renderer 可声明顶层 `"contentClip": "body"`；应用 0.8.0 新增的 directoryList 同样支持该字段。它引用该 renderer 根层的 rect、roundedRect 或 ellipse。原生列表的内容、表头和滚动条按该形状的描边内缘裁切；外层背景与焦点反馈保持完整。几何随 frame、radius、transform 和状态 variants 解析。被引用层的 visible/opacity 不影响裁切形状，因此可使用透明专用层。

未声明 contentClip 的皮肤保留矩形内容区域。引用未知层、嵌套层或不支持的形状／target 会产生 RENDER004。声明该字段的包将 minAppVersion 设为 0.6.1 或更高；使用 directoryList 时须为 0.8.0 或更高。

#### 行布局

`table`、`effectChain`、`channelMap`、`channelMixer`、`pluginList`、`skinList`、`playlistGrid`、`directoryList`、`smartPlaylistEditor`、`smartPlaylistRuleList`、`outputCalibration` 和 `popupMenu` renderer 可声明顶层 `rowLayout`，为行高、行间距、表头高度和内部 slot 提供统一几何。应用将同一份解析结果用于原生控件边界、绘制、滚动、拖放索引和焦点可见性。颜色、字体、图形与状态绘制继续由 renderer layers 和 slot styles 定义。

下例为 `pluginList` 的行布局：

```json
{
  "apiVersion": 1,
  "target": "pluginList",
  "layers": [],
  "rowLayout": {
    "rowHeight": 52,
    "rowGap": 8,
    "headerHeight": 0,
    "slots": {
      "row.name": {
        "x": 16,
        "y": 0,
        "width": { "$expr": "bounds.width - 32" },
        "height": { "$context": "layout.rowHeight" }
      }
    },
    "breakpoints": [
      { "when": { "maxWidth": 400 }, "rowHeight": 80 }
    ]
  }
}
```

`rowHeight` 和 `slots` 必需。`effectChain` 和 `channelMixer` 在合并当前断点后必须包含其目录定义的全部原生交互 slot；`playlistGrid` 必须放置全部五个卡片 slot；`smartPlaylistEditor`、`smartPlaylistRuleList` 和 `outputCalibration` 必须放置其目录定义的必需 slot；其余 target 的 `slots` 可为空对象。`rowGap`、`headerHeight` 缺省为 `0`。数值接受 number、`$ref`、`$context`、`$expr`，与绘制属性共用类型检查、受限表达式和继承 token 重绑定。`rowHeight` 至少为 `1`，间距、表头高度和 slot 宽高不得为负；这些度量及 slot 坐标沿用 Skin Layout 的 100000 逻辑像素范围。slot 名称必须属于该 target 的 Component Catalog；原生交互 slot 同时遵循对应控件的目录最小尺寸，换算后的原生控件矩形必须完整位于行内，避免裁切后无法操作。声明 `header.label`、`empty.message` 等公开 slot 时，坐标相对于它们各自的宿主绘制区域。

度量解析时，`bounds`、`contentBounds` 来自整个组件；slot 矩形解析时，两者为从 `(0, 0)` 开始、宽度等于组件宽度、高度等于 `rowHeight` 的行矩形。`container.width`、`container.height` 表示传入的可用容器尺寸，供空态和表头布局引用。slot 表达式另可读取 `layout.rowHeight`、`layout.rowGap`、`layout.headerHeight`。所有行布局可读取 `table.rowCount`、`table.columnCount`；table 的宿主额外提供 `table.presentation`（`table` 或 `list`）。逐项业务字段仍只用于相应 slot 的绘制 context。

`breakpoints` 最多 16 项；`when` 接受 `minWidth`、`maxWidth`，端点包含在内，至少声明一项。断点按声明顺序处理，匹配项覆写所声明的度量和 slot；未声明的值保留，slot 按 ID 合并。宽度为扣除可见滚动条后可用容器的局部宽度，单位与 Skin Layout 一致。布局几何不参与 renderer 状态动画。

未声明 `rowLayout` 的既有 Skin API 1 renderer 继续有效，应用可采用 Foundation 的行布局。应用 0.7.0 新增的 `playlistGrid` 必须声明 `rowLayout` 和 `controlStyle`，并放置全部五个卡片 slot。应用 0.8.0 新增的 `directoryList`、`smartPlaylistEditor` 和 `smartPlaylistRuleList` 必须声明 `rowLayout`；两个智能歌单 target 还须放置全部公开 slot。无效尺寸、未知或缺少必需 slot、交互区域过小或越出行边界时报告 `RENDER004`；context 和表达式结果类型错误沿用 `RENDER005`，token 类型错误沿用 `RENDER006`，表达式诊断沿用 `EXPR` 错误码。应用 0.9.0 新增的 `outputCalibration` 也必须声明 `rowLayout` 并放置必需 slot。Foundation 为原有复合组件提供完整布局，使旧皮肤也有可用的几何回退。

### 7.2 Renderer 调用粒度与专属 Context

| target | 调用粒度 | 额外 Context | 固定 slots |
|---|---|---|---|
| label | 每个 Label 一次 | text.primary、text.secondary、text.align | 无 |
| textButton | 每个按钮主体一次；显式绑定时再调用 icon slot | text.primary、text.align、icon.name、icon.path、state.* | 该组件声明的 icon.&lt;semantic&gt; surface slot；playPause 同时声明 icon.play 与 icon.pause |
| toggleButton | 每个开关一次 | text.primary、text.align、state.selected | 无 |
| comboBox | 主体一次；弹出菜单使用当前布局解析出的 popupMenu 样式 | text.primary、text.align、state.*、combo.popupOpen、combo.hasSelection | 无 |
| textEditor | 主体一次 | text.primary、text.align、state.focused | 无 |
| linearSlider | 每帧一次 | value.*、state.dragging | 无 |
| rotarySlider | 每帧一次 | value.*、state.dragging、rotary.*（见 [EQ](EQ.md)） | 无 |
| progressBar | 每帧一次 | value.normalized、value.display、progress.* | 无 |
| scrollBar | 每个原生滚动条一次 | scroll.orientation、scroll.thumbStart、scroll.thumbSize、scroll.part、state.* | 无 |
| popupMenu | 背景、item、separator 或 sectionHeader 各一次 | menu.part、menu.itemIndex、menu.leadingWidth、menu.hasSubMenu、text.primary、text.secondary、text.align、icon.name、icon.path、state.enabled、state.selected、state.hover | 无 |
| tooltip | 每个原生 tooltip 一次 | text.primary、text.align | 无 |
| surface | 每个 container 或 visual 节点一次 | bounds.* | 无 |
| table | 表主体一次 | table.rowCount、table.columnCount | header.surface、header.text、row.surface、cell.title、cell.location、cell.duration、cell.artist、cell.album、cell.index |
| artwork | 封面组件一次 | artwork.hasTrack、artwork.hasImage、artwork.aspectRatio、artwork.ambienceBrightness | frame.background、frame.overlay |
| effectChain | 链主体一次；每个动态槽分别调用 slots | 主体：chain.slotCount；slots：chain.slotCount、slot.index、slot.bypassed、slot.expanded、slot.hasError、slot.name、slot.byline | slot.surface、slot.name、slot.bypass、slot.editor、slot.remove、slot.dragIndicator；可选 slot.scope（应用 0.4.0 起）、slot.expand（应用 0.10.0 起） |
| outputStage | 输出级每帧一次 | text.primary（曲目标题）、text.secondary（当前设备名）、meter.*、output.* | 无 |
| channelMap | 输出端口映射 | 绘制行 slots：channel.index、channel.sourceLabel、channel.deviceLabel、channel.connected；row.output：标准 comboBox context | row.surface、row.source、row.destination、row.output（routing 的 comboBox）、header.label、empty.message |
| outputCalibration | 选中扬声器的 Channel Strip 与测试信号控制 | 标准 state.*；子控件提供 text.* 和控件 context | [Channel Strip 槽位](#1081-channel-strip) |
| channelMixer | 每声道混音行及原生控制槽位 | text.primary、value.*、state.* | row.surface、row.source、row.destination、row.peak、row.gain、row.mute、row.solo，另有可选的 row.meter、row.editStrip、panel.strip、panel.closeStrip |
| pluginList | 主体一次；每个可见插件调用 slots | slots：plugin.index、plugin.name、plugin.manufacturer、plugin.format、plugin.enabled | row.surface、row.name、row.manufacturer、row.format、row.status、header.label、empty.message |
| skinList | 主体一次；每个可见皮肤分别调用 slots | 行 slots：skin.index、skin.id、skin.name、skin.author、skin.version、skin.builtin、skin.active、skin.previewed | row.surface、row.name、row.author、row.version、row.status、empty.message |
| directoryList | 主体一次；每个可见目录分别调用行 slots；空列表调用 empty.message | 行 slots：directory.index、directory.id、directory.name、directory.path、directory.automatic | row.surface、row.name、row.path、row.status、empty.message |
| smartPlaylistEditor | 覆盖层主体一次；内部控件使用对应 slot 样式 | 标准 state.*、text.* 和控件 context | editor.heading、editor.nameLabel、editor.name、editor.match、editor.rules、editor.add、editor.preview、editor.save、editor.cancel |
| smartPlaylistRuleList | 列表主体一次；每条规则的原生控件使用对应 slot 样式 | 标准 state.*、text.* 和控件 context | rule.field、rule.operator、rule.value、rule.boolean、rule.remove |

复合 entry 与简单 entry 使用同一规范查找顺序：当前皮肤精确 style → 父皮肤同名精确 style → 当前皮肤 target.default → 父皮肤 target.default → builtin.foundation target.default。component 省略 style 时从当前皮肤 target.default 开始。某个 slot 未显式绑定时从该 slot 类型的当前皮肤 target.default 开始。Foundation 为原有 target 提供默认 renderer；`playlistGrid` 是应用 0.7.0 新增的可选 target，使用它的皮肤必须提供可解析的网格样式。未使用网格的旧皮肤无需增加 renderer 或页面。

scrollBar、popupMenu 和 tooltip 是 JuceSkinAdapter 使用的 ancillary target，不对应可放进 layout 的 Component ID。它们与其他 renderer target 使用相同的命名样式规则，可以在 components/index.json 注册 `studio`、`listening` 等样式，并通过布局的 `ancillaryStyles` 选择。每个完整皮肤仍必须提供或继承 scrollBar.default、popupMenu.default 和 tooltip.default；builtin.foundation 提供三者，确保未指定映射的 Viewport、菜单和提示使用稳定回退。ComboBox 的自身 style 不传播给 popup；ComboBox 与其他来源的菜单均使用当前布局解析出的 popupMenu 样式。使用这些命名附属样式及布局映射的皮肤要求应用 `0.3.0` 或更高。

`combo.popupOpen` 表示原生弹出菜单已打开，`combo.hasSelection` 表示有有效选项；两者要求应用 `0.5.0` 或更高。菜单会根据可用空间定位，这两个字段不表示菜单是否覆盖触发控件。内置皮肤在菜单打开时保持按钮、文字与箭头可见。

scroll.orientation 为 `horizontal` 或 `vertical`；scroll.thumbStart 与 scroll.thumbSize 是 target 本地轴上的逻辑像素；scroll.part 为 `bar`、`buttonStart` 或 `buttonEnd`。`bar` 一次绘制轨道与 thumb，两个 button part 分别绘制可选箭头。menu.part 为 `background`、`item`、`separator` 或 `sectionHeader`；普通 item 的 menu.itemIndex 是当次菜单绘制中从 0 开始、跳过 separator 与 sectionHeader 的稳定视觉序号，非 item 调用固定为 -1。禁用菜单项的 `state.enabled` 为 false，renderer 的 disabled 变体应同时减弱文字、勾选标记和子菜单箭头，并将高亮背景隐藏。table 的 row.surface 接收整行 bounds，cell.* 分别接收其实际列 bounds；不要假定 cell slot 共享整行几何。tooltip 使用应用提供的 text.primary，皮肤不能替换其可访问性内容。

应用 0.14.0 起，`popupMenu` 可使用以下字段。每一级菜单单独排版。

- `menu.leadingWidth` 是当前菜单为图标或勾选标记预留的列宽，单位为逻辑像素。纯文字命令列表为 0，带图标或勾选的菜单和下拉选择器为 22。内置皮肤的文字左缩进使用 `10 + menu.leadingWidth`，与菜单外边距分别计算。
- `icon.path` 提供 24 × 24 坐标系内的操作图标路径。没有图标或已勾选时路径为空。使用 `path` 图层的 `data` 绑定此字段，随文字颜色绘制描边。`icon.name` 在勾选时为 `checked`，未勾选的子菜单为 `submenu`，其他操作项为对应图标名。
- `menu.hasSubMenu` 表示当前项具有子菜单，用于控制右侧箭头。左侧的操作图标或勾选标记可以与箭头同时显示。禁用时同步降低图标、文字和箭头的不透明度。

scrollBar 的 bounds 与 contentBounds 表示轨道绘制区域。滑块沿对应轴使用 scroll.thumbStart 与 scroll.thumbSize 定位，主轴尺寸与原生拖动命中区域一致；视觉留白放在交叉轴，thumbSize 为 0 时隐藏滑块。内置样式的 thickness 为 12、minThumbLength 为 24，水平与垂直滚动条遵循同一规则。

宿主在滚动、鼠标进入或键盘聚焦滚动条时显示完整控件，短暂空闲后淡出轨道、滑块及箭头。淡出只改变绘制透明度，布局预留宽度和原生命中区域保持稳定。鼠标悬停、拖动或键盘焦点停留期间保持显示；减少动态效果开启时，空闲等待结束后直接切换透明度。

原生 textEditor 的编辑内容、选区和光标由应用拥有。renderer 中 ID 为 `label` 的 text 层提供它们的 `font`、`fontSize`、`color`、`opacity`、`visible`、`frame` 和 `align`；这些值按当前状态 variants 和控件 bounds 解析。原生编辑区域采用该 frame 的控件坐标矩形及对齐方式，窗口改变尺寸或皮肤预览切换后会重新同步。`label` 应使用未变换的控件坐标；layer/group 的 transform 仍只影响声明式绘制，不改变原生编辑坐标。`maxLines`、`overflow` 不会更改应用决定的单行、多行、编辑或滚动行为。

textEditor 的占位文字仍由应用设置。空内容且未聚焦时，该文字通过 `text.primary` 交给同一 `label` 层绘制；已有输入或获得焦点时，主体 renderer 的 `text.primary` 为空，由原生文字层负责内容。应用关闭原生占位文字的第二次绘制，字号、颜色与目标矩形均遵循上述 label 配置。popupMenu 和 tooltip 的原生尺寸测量也使用其 `label` 字体及 frame 内边距，tooltip 的可用行数遵循 `maxLines`。

### 7.3 原生控件度量（应用 0.5.0）

renderer 可声明 `controlStyle`，为宿主的原生命中区域和附属窗口提供与绘制一致的度量。省略整个对象时继承 target.default；声明时须包含该 target 的必需字段，可选字段采用其约定的缺省行为，字段范围限定于当前 target。

| target | controlStyle 字段 |
|---|---|
| textButton | iconBounds：x、y、width、height |
| linearSlider / rotarySlider | trackBounds：x、y、width、height；thumbRadius |
| tooltip | maxWidth（含文字内边距）、offsetX、offsetY |
| scrollBar | thickness、minThumbLength |
| textEditor | selectionColour、selectedTextColour、caretColour |
| playlistGrid | minItemWidth（至少 120）、itemGap（至少 0） |
| channelMixer | minItemWidth（至少 84）、itemGap（至少 0）。兼容排列的缺省为单列 |
| popupMenu | padding（0–64） |
| lyrics | padding、lineGap（至少 0）、followAnchor（0–1）、followDurationMs（0–2000）；可选 edgeFadeHeight（0–256，缺省为 0）、inactiveBlurRadius（0–8，缺省为 0） |

Tooltip 的尺寸由字体与内边距决定，作为所属窗口内容的子组件显示。提示以触发控件为定位基准，间距采用 `offsetY`：控件位于内容区下半部时优先放在上方，其余位置优先放在下方；空间不足时尝试另一侧和左右两侧，并约束在所属内容区内。主窗口与独立分析窗口沿用各自皮肤的 Tooltip renderer。

`popupMenu.controlStyle.padding` 从应用 0.12.0 起表示菜单内容相对外边界的统一内边距，单位为逻辑像素，范围为 0–64。宿主向上取整后映射到 JUCE 菜单边距：上下预留同等空间，每一列中的条目绘制在左右各内缩同等空间的区域；滚动中的条目按实际菜单 bounds 内缩该距离裁剪。绘制 renderer 的背景和边框继续使用完整菜单 bounds。建议令 padding 覆盖背景描边和圆角处需要保留的空间，内置值为 6。该值在菜单测量前解析，支持数值与 number token，以及仅使用全局常量的表达式；bounds、状态与其他运行时 context 留给绘制属性。省略 controlStyle 时继承 popupMenu.default；默认 renderer 也省略时使用 6，兼容既有 Skin API 1 包。显式声明时须提供 padding，越界沿用 RENDER004，缺失字段沿用 SCHEMA004，context／token 类型错误沿用 RENDER005／RENDER006。使用此字段的包应将 minAppVersion 设为 0.12.0 或更高。

数值和颜色可以引用 token，几何字段可使用受限表达式。Slider 的 layers 以完整控件 bounds 绘制，trackBounds 描述原生输入映射使用的同一轨道；自定义滑块必须让两者一致。复合组件中原生子控件使用其 slot 映射出的 style。图标使用公开语义路径，尺寸和位置由 iconBounds 控制。Tooltip 会在父窗口边界内避让，滚动条 thickness 同时参与布局留白和原生滚动条宽度。TextEditor 的选区、选中文字和光标使用对应皮肤颜色。

`scrollBar.thickness` 是布局级的逻辑像素度量，接受数值、token 引用和只依赖 token 的表达式，不读取控件 bounds、状态或显示器缩放 context。不同页面和断点可通过 `ancillaryStyles` 选择不同宽度，保证页面预留空间与所有原生滚动条使用相同值。

### 7.4 宿主控件与弹层（应用 0.14.0）

| 所属样式 | 可选槽位及目标 | 生效位置 |
|---|---|---|
| `channelMixer` | `view.stage` → textButton，`view.title`、`view.value` → label，`view.divider` → surface | 信号路径栏的阶段底板、标题、读数和分隔。栏本身由 `console.views` 的 surface 绘制 |
| `channelMixer` | `view.icon`、`view.power`、`bank.channel`、`bank.mode` → textButton，`bank.label` → label，`bank.meter` → progressBar | 工具栏图标按钮、通道导航、显示方式、行标题与电平 |
| `channelMixer` | `source.section`、`source.title`、`source.value` → label，`source.vinyl`、`source.tape`、`source.placeholder` → surface | 播放源分组、曲名、读数、两类设备和无图占位 |
| `channelMixer` | `input.heading` → label，`input.object` → surface，`input.meter` → progressBar | 输入页标题、对象底板和归一化电平 |
| `effectChain` | `editor.background` → surface | 插件编辑器的嵌入区域。独立编辑器窗口底色取 `colors.effects.editorBackground` |
| `comboBox` | `editor.input` → textEditor | 可编辑的曲库集合、听音方案与效果链预设。外层组合框负责焦点反馈，输入框提供文字、选区与光标 |
| `label` | `notice.thumb` → surface | `app.status` 的长消息滚动滑块。布局不透明度与临时淡入淡出相乘 |
| `popupMenu` | `signal.source`、`signal.output`、`signal.neutral`、`signal.change`、`signal.unverified` → surface | Signal Path 两端的图形和三种状态标记。报告中的实际状态、建议和操作由播放器生成 |

`metrics.effects.editorPadding` 控制效果架内插件编辑器四周的留白，默认 0，范围 0–48。`metrics.effects.editorAlignment` 在编辑器窄于可用宽度时指定水平位置，0 靠左、0.5 居中、1 靠右。可缩放的编辑器在扣除留白后协商尺寸。固定宽度的编辑器保留插件原始尺寸，过宽时横向滚动。浮窗标题栏和插件图形由系统和插件管理。

原生输入期间，JUCE 负责输入法、选区、光标和密码遮蔽。编辑控件读取皮肤的字体、文字色、对齐、内边距及选区和光标样式。自绘文字图层仅用于静态内容，输入法候选窗遵循操作系统设置。

`textButton` 可单独绑定 `icon.menu`、`icon.showSection`、`icon.hideSection`、`icon.sectionExpanded`、`icon.sectionCollapsed`，以及 `icon.showLeftInspector`、`icon.hideLeftInspector` 及对应的 Right、Bottom 方向。目标为 `surface`。折叠箭头占用左侧区域，菜单标记位于右侧，纯图标使用整个可用区域。带文字按钮用 `metrics.button.markWidth` 调整图标区域宽度。

`musicSources` 的 `progress` 绑定 `progressBar`。圆形与线形进度都执行样式图层。`value.normalized` 为 0–1，`progress.circular` 和 `progress.indeterminate` 分别指示圆形和等待态。等待时 `progress.phase` 在每个周期从 0 增至小于 1。进度已知、周期为 0 或启用减少动态时相位为 0。`progress.reducedMotion` 可选择静态图形。参见[等待指示器](examples/CompleteThirdParty/components/sourceActivity.json)。

| 配置项 | 缺省行为与范围 |
|---|---|
| `metrics.inspector.dockRatio` | 侧停靠宽度比例 0.319，范围 0.2–0.5，受检查器和混音区最小宽度约束 |
| `metrics.inspector.autoDockRatio`、`metrics.inspector.autoDockGap` | autoDock 横向布局比例 0.45，范围 0.25–0.65。间隙 10，范围 0–32 |
| `metrics.notice.thumbWidth`、`metrics.notice.thumbGap`、`metrics.notice.maxWidthRatio` | 宽 2、间隔 3、最长扩展到原宽的 4/3，比例范围 1–4 |
| `metrics.metadata.scrollSpeed`、`durations.metadata.pause` | 溢出的播放信息以每秒 30 逻辑像素横移，停留 1400 毫秒。速度 0 停止横移 |
| `durations.progress.cycle`、`durations.tooltip.delay` | 等待周期 1000 毫秒，提示延迟 600 毫秒 |
| `durations.scrollBar.delay`、`durations.scrollBar.fade` | 滚动结束后等待 900 毫秒，淡出 220 毫秒 |
| `fonts.signalPath`、`metrics.signalPath.*` | 字体、textSize、padding、rowHeight、iconSize、markerSize、focusRadius、focusWidth。尺寸受菜单 600 逻辑像素高度限制 |
| `colors.signalPath.*` | text、muted、accent、neutral、connector、focus。入口标签已有 focused 变体或使用 `state.focused` 时，焦点由标签样式绘制 |

## 8. Render Definition

应用 0.14.0 起，`rotarySlider` 可以在渲染文件根部声明布尔值 `ownsRotaryIndicator`。设为 `true` 时，图层接管控制台旋钮的刻度和指针。使用旧底板的皮肤省略该项即可保留宿主指示。具体语义与角度映射见[旋钮图层](EQ.md#旋钮图层)。版本检查覆盖当前包的图层、`controlStyle` 表达式、索引槽映射、基础行布局和各断点的槽位置。仅继承父包的现成渲染器沿用原有版本要求。

### 8.1 按钮示例

~~~json
{
  "apiVersion": 1,
  "target": "textButton",
  "layers": [
    {
      "id": "body",
      "type": "roundedRect",
      "frame": {
        "anchor": "bounds",
        "inset": 0.5
      },
      "radius": { "$ref": "metrics.radius.control" },
      "fill": { "$ref": "colors.control.default" },
      "stroke": {
        "color": "#00000018",
        "width": 1
      }
    },
    {
      "id": "focus",
      "type": "roundedRect",
      "visible": { "$context": "state.focused" },
      "frame": {
        "anchor": "bounds",
        "inset": 1.5
      },
      "radius": { "$ref": "metrics.radius.control" },
      "fill": "#00000000",
      "stroke": {
        "color": { "$ref": "colors.focus" },
        "width": 2
      }
    },
    {
      "id": "label",
      "type": "text",
      "frame": {
        "anchor": "contentBounds"
      },
      "text": { "$context": "text.primary" },
      "font": { "$ref": "fonts.body" },
      "fontSize": 13,
      "color": { "$ref": "colors.text.primary" },
      "align": "center",
      "maxLines": 1,
      "overflow": "ellipsis"
    }
  ],
  "variants": {
    "selected": {
      "body.fill": { "$ref": "colors.control.active" }
    },
    "hover": {
      "body.opacity": 0.92
    },
    "pressed": {
      "body.opacity": 0.82,
      "label.transform.translateY": 1
    },
    "disabled": {
      "body.opacity": 0.42,
      "label.opacity": 0.55
    }
  },
  "transitions": {
    "hover": {
      "durationMs": { "$ref": "durations.control.fast" },
      "easing": "easeOut",
      "properties": ["body.opacity"]
    },
    "pressed": {
      "durationMs": 60,
      "easing": "easeOut",
      "properties": ["body.opacity", "label.transform.translateY"]
    }
  }
}
~~~

### 8.2 Layer 类型

| type | 主要属性 |
|---|---|
| rect | frame、fill、stroke |
| roundedRect | frame、radius、fill、stroke |
| ellipse | frame、fill、stroke |
| line | start、end、color、width、cap |
| arc | center、radiusX、radiusY、startAngle、endAngle、stroke |
| path | data、fill、stroke、transform |
| text | frame、text、font、fontSize、color、align、overflow |
| image | frame、source、fit、nineSlice、opacity、tint |
| svg | frame、source、fit、opacity、tint |
| group | children、transform、opacity、clip |
| repeat | source、limit、template |

所有角度使用度，0 度指向右侧，正值顺时针。颜色使用线性插值，但 JSON 输入仍为 sRGB 十六进制。

Text 的 `align` 支持九个字面枚举，也支持 `{ "$context": "text.align" }`。字面值始终优先表达皮肤作者的固定设计；只有显式绑定上下文时，组件目录的语义对齐才会生效。

Text 的 `maxLines` 是实际显示的最大行数，显式换行与自动换行都计入上限。`overflow: "clip"` 与 `"ellipsis"` 保持声明的 `fontSize` 和字宽；多行空间不足时减少显示行数，不自动缩字。clip 隐去超出内容，ellipsis 在最后可见行标记被省略的内容，包括被行数上限截断的后续段落。只有 `overflow: "shrink"` 可以缩小字号或横向压缩字形；其结果仍受 maxLines 和 frame 限制。Unicode 字形、组合字符、字体回退和双向文字交由 JUCE 排版。

path.data 使用 SVG 1.1 path-data 子集 M/m、L/l、H/h、V/v、C/c、S/s、Q/q、T/t、A/a、Z/z；只允许有限十进制数，不允许 CSS、变量或 URL。它可以直接写字符串，也可以用 `$ref` 引用 strings token。默认 fill rule 为 non-zero。单个 path 最多 65536 UTF-8 bytes，命令数计入全包 250000 path-command 预算。

transform 的 pivotX/pivotY 使用 layer 本地逻辑像素；省略时为 layer frame 中心。固定顺序为先围绕 pivot scale，再 rotation，最后 translate，即矩阵 translate × pivot × rotate × scale × inverse-pivot。rotation 使用度。

### 8.3 Frame

简写：

~~~json
{
  "anchor": "bounds",
  "inset": 2
}
~~~

完整形式：

~~~json
{
  "x": 4,
  "y": 4,
  "width": { "$expr": "bounds.width - 8" },
  "height": { "$expr": "bounds.height - 8" }
}
~~~

anchor 允许 bounds 或 contentBounds。inset 可以是一个数字或：

~~~json
{
  "top": 4,
  "right": 8,
  "bottom": 4,
  "left": 8
}
~~~

### 8.4 Fill、Stroke 和 Shadow

fill 可以是颜色字面量、color token 引用或 gradient token 引用。Skin API 1 不允许 inline Gradient Object；渐变必须在 tokens.json 的 gradients 中定义，以便预算、排序与缓存只执行一次。stroke：

~~~json
{
  "color": "#292A28",
  "width": 1.5,
  "placement": "inside"
}
~~~

placement 为 inside、center 或 outside。`stroke.dashLength` 是可选的 0–64 整数，也支持数值 token 引用；0 表示实线，正数表示等长线段与间隔，单位为逻辑像素，各子路径分别从实线段起点开始。例如 `"dashLength": 3` 绘制 3 像素线段、3 像素间隔。该字段适用于 rect、roundedRect、ellipse、arc 和 path，省略时保持实线。每个 Render Program 每帧最多展开 5000 段虚线，超出后按 renderer 的 required 状态报告 RUNTIME001 或 RUNTIME002。Layer 可附加 shadow：

~~~json
{
  "color": "#00000035",
  "radius": 10,
  "offsetX": 0,
  "offsetY": 4
}
~~~

渐变坐标相对当前 layer frame。linear 的 angle 0 度从左到右，90 度从上到下，渐变轴穿过 frame 中心并延伸到边框交点。radial 的 centerX/centerY 与 radius 都以 frame 为归一化坐标；center 为 0 至 1，radius 大于 0 且不超过 2，radius 1 表示较短边的一半。stops 必须按 position 非递减排列。

image/svg 的 source 可以直接写安全的 `assets/...` 路径，也可以用 `$ref` 引用 strings token；token 所声明包的资源命名空间会随编译结果保留，因此父子皮肤存在同路径资源时不会串包。font token 的 source 采用同一逐绑定归属规则。fit 为 contain、cover、fill 或 center；位图 image 还支持 tile。tint 省略时不改变资源；存在时把解码后的预乘 linear-sRGB RGBA 分量与 tint 相乘。SVG tint 在矢量栅格化后执行，不允许通过 CSS currentColor 获取外部状态。

位图平铺和九宫格要求 `minAppVersion >= 0.13.0`，沿用 Skin API 1。`fit: "tile"` 以 frame 左上角为平铺原点，源图一个像素对应一个逻辑像素，超出 frame 的部分裁切；opacity、tint 与 transform 继续作用于整层。该模式适用于金属、织物等可重复纹理。

`image.nineSlice` 将位图分为四角、四边和中心，填满 frame。它包含两个必填字段，均采用与布局 inset 相同的数字简写或 `{ "top": ..., "right": ..., "bottom": ..., "left": ... }` 四边对象，缺省边为 0：

| 字段 | 单位与取值 |
| --- | --- |
| sourceInsets | 源位图像素，0–100000 的整数 |
| destinationInsets | 目标逻辑像素，0–100000 的数值 |

四角按目标边缘尺寸绘制，四边沿长度方向拉伸，中心填充剩余区域。源边缘总和超过相应轴的可用像素时按比例缩小并取整，中心至少保留 1 像素；源边缘归零时，相应目标边缘也归零。目标尺寸小于目标两边之和时，两边按比例缩小，中心可归零；内部切线对齐当前物理像素栅格，避免分片抗锯齿接缝。1×1 源图退化为中心整幅拉伸。九宫格始终使用完整 frame，普通 fit 值不改变切片位置；`nineSlice` 与 `fit: "tile"` 组合报告 `RENDER004`，SVG 使用这些位图字段会被 Schema 拒绝。九宫格每层按 9 个绘制操作计入展开预算。

例如，2 倍分辨率的边框使用 24 源像素作为 12 逻辑像素边缘：

```json
{
  "id": "rackFrame",
  "type": "image",
  "frame": { "anchor": "bounds" },
  "source": "assets/rack-frame.png",
  "nineSlice": { "sourceInsets": 24, "destinationInsets": 12 }
}
```


### 8.5 Variant 合并

base layers 创建初始值。运行时按以下顺序应用匹配 variant：

1. selected
2. hover
3. pressed
4. dragging
5. focused
6. disabled

Variant 的键是 layer-id.property-path。引用不存在的 layer 或不可修改字段产生 RENDER012。

### 8.6 Repeat

repeat 只允许白名单数据源。输出仪表可以使用 meter.channels：

~~~json
{
  "id": "channels",
  "type": "repeat",
  "source": "meter.channels",
  "limit": 16,
  "template": {
    "id": "channel-bar",
    "type": "roundedRect",
    "frame": {
      "x": { "$expr": "item.index * 18" },
      "y": { "$expr": "bounds.height * (1 - clamp((item.peakDb + 60) / 60, 0, 1))" },
      "width": 12,
      "height": { "$expr": "bounds.height * clamp((item.peakDb + 60) / 60, 0, 1)" }
    },
    "radius": 3,
    "fill": { "$ref": "colors.control.active" }
  }
}
~~~

允许的数据源：

- meter.channels，最多 16（应用 0.4.0 起）。
- table.visibleColumns，最多 4；按实际可见列顺序提供 item.index 和 item.label，0.7.0 起支持第四列。
- output.channelLabels，最多 16（应用 0.4.0 起）。

repeat.template 不能包含 repeat，即使藏在 group 子树中也不允许。编译器按 source 的最大元素数静态展开计数；单个 Render Program 的最坏绘制操作超过 5000 时拒绝导入。Skin API 1 不允许皮肤创建任意数组。

### 8.7 默认值与运行时表达式失败

下表给出可选绘制属性的默认值，以及 required/optional 动态属性发生 EXPR020 时采用的回退值。表达式求值过程中任一 number 中间结果变成非有限值，会终止整个当前表达式并只替换当前属性，不跳过整个 renderer：

| 属性 | 默认 / EXPR020 回退 |
|---|---|
| frame x、y、width、height；point x、y | 0 |
| frame inset 及各边 | 0 |
| visible | true |
| opacity | 1 |
| transform translateX、translateY、rotation | 0 |
| transform scaleX、scaleY | 1 |
| transform pivotX、pivotY | 当前 layer frame 的中心 |
| fill；line/path/text color；stroke.color | transparent black `#00000000` |
| stroke.width；line.width | 0 |
| stroke.placement | center |
| stroke.dashLength | 0（实线） |
| stroke.cap；line.cap | butt |
| shadow.color | `#00000000` |
| shadow.radius、offsetX、offsetY | 0 |
| roundedRect.radius；arc radiusX、radiusY、startAngle、endAngle | 0 |
| fontSize | 12 |
| text.align | left |
| text.maxLines | 1 |
| text.overflow | clip |
| image/svg fit | contain |
| image/svg tint | opaque white `#FFFFFFFF` |
| clip | false |

必需字段在导入时仍必须存在；该表不会把缺失 required 字段变成合法。number 结果可以直接触发 EXPR020；boolean 或 color 结果的表达式如果内部包含非有限 number 子表达式，也可以触发 EXPR020，并使用该属性对应的 boolean 或 color 回退。string 不支持包含数字运算的字符串构造，font 与 fit 不接受 `$expr`，因此它们只有省略时默认值而没有可触发的 EXPR020 路径。静态类型不匹配直接拒绝导入。EXPR021 除零固定返回 number 0，因此不再应用本表的其他回退。

## 9. Layout Definition

### 9.1 文件结构

~~~json
{
  "apiVersion": 1,
  "root": {
    "id": "root",
    "type": "column",
    "children": []
  },
  "breakpoints": [
    {
      "when": {
        "maxWidth": 1099
      },
      "root": {
        "id": "root-compact",
        "type": "column",
        "children": []
      }
    }
  ]
}
~~~

系统按声明顺序选择第一个匹配 breakpoint；没有匹配时使用 root。每个 breakpoint 提供完整 root，不执行隐式树补丁。

布局文件最多声明 32 个 breakpoint，覆盖视图、音频来源和外观组合。超过 16 个时须声明 `minAppVersion: "0.12.0"`；布局树节点数和深度预算继续适用于全部分支。

when 支持 minWidth、maxWidth、minHeight、maxHeight、minScaleFactor、maxScaleFactor，以及可选的 `workspace`。尺寸与 scale factor 的边界比较均为包含；所有已声明条件同时成立时才匹配。宽高使用逻辑像素，scale factor 只参与断点选择和最终绘制，不把布局数字重复放大。

`workspace` 仅接受 `studio` 或 `listening`，省略时匹配两个工作区。它可以独立作为条件，也可以与尺寸条件组合：

```json
{ "workspace": "studio", "maxWidth": 1099 }
```

Studio、Listening、Effects 和 Settings 是四个基础入口。应用 0.7.0 增加可选的 `library` 和 `collection` 入口，分别用于曲库总览和集合详情；Foundation 不提供这两个页面；播放器在皮肤同时提供或继承 `library` 与 `collection` 时启用分层曲库导航，否则保持原有工作区布局。单独的页面仍可在 Skin Tool 中预览。页面导航与 Studio／Listening 工作区独立，应用将当前工作区传给 Effects、Settings、Library 和 Collection，因此它们可以通过完整 breakpoint root 选择相应样式与结构。未显式提供工作区的解析器调用和 Skin Tool 预览，从 Studio 入口推导 `studio`；其余入口默认 `listening`。没有 `workspace` 条件的既有皮肤保持原来的匹配行为，未匹配时仍使用 root。

不可达检查也包含工作区：相同尺寸下的 Studio 和 Listening 分支可以并列；若某分支在它匹配的每个工作区中，尺寸与 scale factor 范围都被先前分支完整覆盖，则报 `LAYOUT010`。不同分支部分重叠仍遵循声明顺序。`workspace` 的未知枚举值报 `SCHEMA003`，字段类型和其他 Schema 限制沿用现有错误码。使用工作区条件的皮肤必须设置 `minAppVersion` 为 `0.3.0` 或更高。

共享面板的完整双工作区示例见 `examples/CompleteThirdParty/layouts/effects.json` 和 `layouts/settings.json`。

布局文件与每个 breakpoint 还可声明可选的 `ancillaryStyles`，用于没有独立 Component Node 的 popup menu、tooltip、scroll bar，以及应用创建的智能歌单编辑器和附属文本输入框：

```json
{
  "popupMenu": "popupMenu.studio",
  "tooltip": "tooltip.studio",
  "scrollBar": "scrollBar.studio",
  "smartPlaylistEditor": "smartPlaylistEditor.studio",
  "textEditor": "textEditor.studio"
}
```

该对象允许 `popupMenu`、`tooltip`、`scrollBar`、`smartPlaylistEditor` 和 `textEditor` 五个键，每个值是已注册的完整 `target.style` 名称。选中 breakpoint 的映射逐键覆盖布局文件的映射；省略的键继承文件级映射，最终没有映射的 target 保持 `target.default`。该映射只替换相应附属控件的默认样式请求，不修改显式指定的 Component style 或 renderer slot。未知键报 `SCHEMA001`；target 不匹配或引用不存在报 `LAYOUT013`。前三个键要求应用 `0.3.0` 或更高，`smartPlaylistEditor` 要求 `0.8.0` 或更高。`textEditor` 要求 `0.12.0` 或更高，用于颜色选择器 Hex 等应用创建的附属输入框。完整示例在 Effects 与 Settings 的 Studio 分支中覆盖前三个映射，并继承文件级的 `smartPlaylistEditor.default`；内置 Default 皮肤为编辑器提供独立的 Studio 与 Listening 样式。

### 9.2 节点通用字段

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| id | string | 无 | 布局文件内唯一 |
| type | enum | 无 | 节点类型 |
| width | length | auto | 宽度 |
| height | length | auto | 高度 |
| minWidth | number | 0 | 最小宽度 |
| maxWidth | number | 无上限 | 最大宽度 |
| minHeight | number | 0 | 最小高度 |
| maxHeight | number | 无上限 | 最大高度 |
| margin | inset | 0 | 外边距 |
| padding | inset | 0 | 内边距 |
| grow | number | 0 | 剩余空间增长权重 |
| shrink | number | 1 | 空间不足收缩权重 |
| alignSelf | enum | auto | 单节点交叉轴对齐 |
| aspectRatio | number | 无 | width / height |
| opacity | number | 1 | 0 至 1 |
| clip | boolean | false | 是否裁剪子节点 |
| zIndex | integer | 0 | stack 层级 |
| visible | boolean | true | 静态可见性 |
| visibleWhen | string | 无 | 0.7.0 起支持 `view.queueOpen`，0.10.0 起增加 `view.lyricsOpen`，0.12.0 的完整上下文见 9.10；布尔表达式为 false 时移除整个子树并回收其 flex 空间与间距 |
| selectedBy | Component ID | 无 | 0.12.0 起，带 surface style 的容器或 visual 可读取同一完整 root 中公开 textButton／toggleButton 的 selected 状态 |
| animationId | string | 节点 id | 0.12.0 起，为 surface 提供跨页面与互斥分支共享的动画身份 |

`selectedBy` 将应用拥有的按钮选中值映射到该 surface 的 `state.selected`，按钮的点击动作、键盘焦点与位置保持原有职责。应用直接更新选中值时也会刷新 surface。`animationId` 与 surface style 在当前皮肤会话中共同标识过渡缓存；不同页面或互斥分支可复用同一身份，使 `selected` transition 从当前显示位置继续。每个可达 root 中同时可见的 surface 须使用不同 `animationId`，同一共享身份应保持相同的状态来源与绘制属性。节点 `id` 继续在布局文件内唯一。缺少 surface style、状态来源未出现在 root，或动画身份发生可见冲突时报告 `LAYOUT021`。

完整示例的 Studio 标题行使用 `selectedBy: "workspace.studio"` 与 `animationId: "workspace-selector"` 绘制共享选择条。renderer 的 `selected` 过渡只改变 `active.frame.x` 和 `active.frame.width`，两个按钮保持固定几何；再次切换时从当前插值位置转向，Reduce Motion 直接采用目标位置。

应用 0.8.0 起，`row`、`column`、`grid` 和 `stack` 容器支持可选 `pointerEvents: "none" | "block"`，默认 `none`。`block` 让容器矩形内的空白区域阻挡指向下层内容的鼠标与滚轮输入，子控件仍正常接收输入；它不增加点击动作、键盘焦点或模态行为。阻挡区域受祖先裁剪约束，隐藏或完全透明的容器不阻挡输入，`clip` 的子节点裁剪语义保持不变。`visual` 仍只允许 `none`，`component` 和 `scroll` 保持各自原生输入行为。

length 支持：

- JSON number：逻辑像素。
- 百分数字符串，例如 "36%"。
- fr 字符串，仅 grid tracks，例如 "1fr"。
- "auto"。

### 9.3 Row 和 Column

~~~json
{
  "id": "main",
  "type": "row",
  "gap": 12,
  "padding": 16,
  "align": "stretch",
  "justify": "start",
  "children": []
}
~~~

align：start、center、end、stretch。

justify：start、center、end、spaceBetween、spaceAround。

### 9.4 Grid

~~~json
{
  "id": "settings-grid",
  "type": "grid",
  "columns": ["1fr", "1fr"],
  "rows": ["auto", "1fr"],
  "columnGap": 16,
  "rowGap": 12,
  "children": [
    {
      "id": "audio-card",
      "type": "column",
      "column": 1,
      "row": 1,
      "rowSpan": 2,
      "children": []
    }
  ]
}
~~~

column 与 row 从 1 开始。跨越轨道不得超出已声明网格。

### 9.5 Stack

~~~json
{
  "id": "artwork-stack",
  "type": "stack",
  "children": [
    {
      "id": "artwork",
      "type": "component",
      "component": "artwork.cover",
      "anchors": {
        "top": 0,
        "right": 0,
        "bottom": 0,
        "left": 0
      }
    },
    {
      "id": "badge",
      "type": "visual",
      "style": "surface.badge",
      "width": 80,
      "height": 24,
      "anchors": {
        "right": 12,
        "bottom": 12
      },
      "zIndex": 2
    }
  ]
}
~~~

anchors 允许 top、right、bottom、left、centerX 和 centerY。相对边同时存在时优先由边界确定尺寸；不能同时声明 left、right 和固定 width。

### 9.6 Scroll

scroll 必须恰好包含一个 child：

~~~json
{
  "id": "settings-scroll",
  "type": "scroll",
  "direction": "vertical",
  "child": {
    "id": "settings-content",
    "type": "column",
    "children": []
  }
}
~~~

direction 为 vertical 或 horizontal。Skin API 1 不支持双向滚动容器。滚动轴上的内容最小尺寸不会强迫视口扩张；内容保留自身尺寸，并通过滚动访问。键盘焦点进入视口外的子控件时，宿主自动滚动使其可见，包括同一容器内连续 Tab 和嵌套滚动区域。

容器的空白区域也接收滚轮输入。内嵌列表优先滚动自身内容；沿输入方向已到边界时，后续滚轮输入传递给仍可滚动的外层容器。一次输入使内层列表到达边界时，不会同时移动外层页面。列表支持像素级滚动，不要求视口高度是行高的整数倍。

### 9.7 Component Node

~~~json
{
  "id": "play",
  "type": "component",
  "component": "transport.playPause",
  "style": "textButton.primary",
  "width": 64,
  "height": 42,
  "focusOrder": 40
}
~~~

字段：

- component：公开 Component ID。
- style：与组件 renderer target 相容的 style。
- focusOrder：正整数；交互组件在同一布局入口内不得重复。
- presentation：仅在组件描述符允许时使用。

### 9.8 Visual Node

~~~json
{
  "id": "background",
  "type": "visual",
  "style": "surface.card",
  "pointerEvents": "none"
}
~~~

visual 的 pointerEvents 在 Skin API 1 只能是 none。装饰节点不能截获点击或键盘焦点。

### 9.9 规范布局算法

盒模型：

- width、height、min/max 和 aspectRatio 描述 border box。
- margin 位于 border box 外，padding 位于 border box 内。
- 子节点可用区域是父节点 content box。
- 百分比 width、left、right 相对父 content width；百分比 height、top、bottom 相对父 content height。
- margin、padding、gap 与所有数值长度必须非负。

auto 与固有尺寸：

- component 的 auto 尺寸来自 PlayerComponentCatalog 的稳定 preferred size，不从当前文本测量，因此曲名、语言和动态状态不会改变布局。
- visual 的 auto preferred size 为 0 × 0。
- row、column、grid、stack 的 auto size 是子节点最小贡献、margin、padding 与 gap 的确定性合计。
- scroll 的 viewport 由父布局确定；滚动轴 content extent 取 child 的测量尺寸。主轴溢出时，运行时在交叉轴内部预留滚动条空间，并将 child 约束到剩余可视区域。预留宽度来自当前布局解析出的 scrollBar 样式的 `controlStyle.thickness`，与原生滚动条使用同一逻辑像素值；未映射时使用 `scrollBar.default`，内置默认值为 12。单轴滚动不会自动启用第二个滚动方向。

Component Catalog 的 Skin API 1 默认尺寸：

| renderer target | minimum | preferred |
|---|---:|---:|
| label | 0 × 16 | 80 × 20 |
| textButton | 28 × 28 | 84 × 34 |
| toggleButton | 28 × 28 | 104 × 30 |
| comboBox | 60 × 28 | 132 × 32 |
| textEditor | 60 × 28 | 160 × 32 |
| linearSlider | 60 × 24 | 140 × 28 |
| rotarySlider | 48 × 48 | 72 × 72 |
| progressBar | 40 × 4 | 140 × 6 |
| table | 180 × 100 | 360 × 220 |
| playlistGrid | 120 × 160 | 600 × 400 |
| lyrics | 80 × 28 | 360 × 300 |
| artwork | 120 × 120 | 300 × 300 |
| effectChain | 220 × 120 | 360 × 300 |
| outputStage | 180 × 140 | 300 × 420 |
| outputCalibration | 180 × 160 | 340 × 400 |
| channelMap、channelMixer、pluginList、skinList | 180 × 100 | 360 × 240 |

Flex row/column：

1. 扣除 padding、child margin 和 gap。
2. fixed/percent 使用声明尺寸；auto 使用固有尺寸。
3. 应用 min/max 与 aspectRatio。
4. 正剩余空间按 grow 权重分配，达到 max 的节点冻结后重新分配。
5. 负剩余空间按 shrink × baseSize 分配，达到 min 的节点冻结后重新分配。
6. 剩余空间再按 justify 放置；交叉轴按 align/alignSelf 放置。

Grid：

1. 解析 fixed 与 percent tracks。
2. auto track 取所有单轨 child 的最大最小贡献。
3. 跨轨 child 的最小尺寸缺口先平均分配给覆盖的 auto tracks，再按 fr 权重分配给覆盖的 fr tracks。
4. 剩余空间按 fr 数值分配；空间不足时 fr 可以缩到 0，但 child 自身仍受 min 约束并使布局验证失败而不是静默重叠。

Stack：

- anchors 相对 stack content box。
- 同一轴声明两条相对边时由边界确定尺寸，禁止再声明该轴固定尺寸。
- 单边加固定尺寸合法；centerX/centerY 表示相对 content center 的逻辑像素偏移。
- zIndex 从小到大绘制，相同 zIndex 保持 JSON 顺序。

舍入：

- Engine 内部使用有限 float。
- 每组 sibling 在提交 JUCE 整数边界时使用累计余数分配，使最后一个 child 精确落在父 content edge。
- 不允许每个 child 独立 round 后留下裂缝。

Style 查找：

1. 当前皮肤的精确 target.variant。
2. 父皮肤的同名 target.variant。
3. 当前皮肤的 target.default。
4. 父皮肤的 target.default。
5. builtin.foundation 的 target.default。

component 省略 style 时从第 3 步开始。container 或 visual 的 style 必须是 surface target。style target 与 Component Descriptor 或 presentation 不匹配时导入失败。

### 9.10 播放器视图与窗口状态（0.12.0）

`visibleWhen` 与 `breakpoints[].when.state` 共用受限的布尔表达式。应用提供以下只读状态，皮肤通过公开组件请求状态变化。表达式可组合 `and`、`or`、`not` 与相等比较，业务动作、播放控制器和窗口生命周期继续由应用管理。

| 上下文 | 类型与值 | 默认值 |
|---|---|---|
| view.queueOpen | boolean，播放队列开关 | false |
| view.lyricsOpen | boolean，既有歌词面板开关 | false |
| view.listeningView | string：deck、artwork、lyrics、visualizer | deck |
| view.consoleInspectorExpanded | boolean，0.14.0 起。Studio 通道检查器当前展开状态 | true |
| view.consoleMixing | boolean，0.14.0 起。Studio 当前显示 Mixer，控制通道预设、机架和电平工具栏的可见性 | true |
| view.consoleSpatial | boolean，0.14.0 起。Studio 当前打开 Spatial 页面 | false |
| view.artworkStyle | string，0.13.0：cover、vinyl、tapeMachine；用户选择的 Artwork 呈现方式 | cover |
| view.navigationCanGoBack | boolean，0.13.0。存在可返回的浏览页面；历史覆盖 Now Playing、Library、Online 与集合页面 | false |
| view.settingsTaskActive | boolean，0.13.0。当前设置分区正在扫描目录、扫描插件、分析响度或预览皮肤 | false |
| view.customAccent | boolean，0.13.0。外观分区使用自选强调色 | false |
| view.skinError | boolean，0.13.0。皮肤操作有待处理的错误 | false |
| view.releaseNotesAvailable | boolean，0.13.0。更新检查结果包含非空白发布说明 | false |
| view.settingsSection | string：audio、calibration、loudness、music、plugins、appearance，0.13.0 起增加 sources、playback、lyrics、menuBar、shortcuts、about | audio |
| view.settingsGroup | string：当前分类所属导航组；calibration、loudness 对应 audio，lyrics、menuBar 对应 appearance，music 对应 sources，其余与 settingsSection 相同；0.13.0 起提供 | audio |
| view.effectsBrowserOpen | boolean，插件选择面板 | false |
| view.miniExpanded | boolean，mini 封面展开状态 | false |
| window.fullscreen | boolean，原生全屏内容区 | false |
| view.controlsVisible | boolean，沉浸视图的操作区域 | true |
| view.liveInput | boolean，当前选择实时输入；与实际处理运行状态独立 | false |
| view.systemPlaybackActive | boolean，当前音乐使用系统播放路径 | false |
| view.systemAudio | boolean，当前选择 System audio；为 true 时 view.liveInput 同时为 true | false |
| view.systemMediaAvailable | boolean，System audio 已识别到有效媒体会话；暂停时保持 true | false |
| view.librarySearch | boolean，0.14.0 起。online 入口显示全局搜索页 | false |
| view.libraryHome | boolean，0.14.0 起。在 Library 布局内选择首页和集合总览 | false |
| view.compactCollection | boolean，0.14.0 起。Library 详情使用紧凑标题栏 | false |
| view.darkAppearance | boolean，独立于工作区的深色外观偏好 | false |

`when.state` 与尺寸、缩放和 `workspace` 条件取交集。首个匹配的 breakpoint 提供完整 root；相同尺寸的视图分支可并列。编译器按引用维度枚举合法状态并验证可达性、必需组件与实际几何。全屏入口的 `window.fullscreen` 为 true。控件隐藏状态仅用于 Listening 封面或歌词全屏，队列及插件选择面板关闭时可进入。本节的基础视图能力要求 `minAppVersion: "0.12.0"`；标注为 0.13.0 的字段、枚举值和组件要求 `0.13.0` 或更高。各项要求以对应说明为准，版本不足报告 `COMPAT005`。Skin API 主版本保持 1。内置皮肤注册版本来自随包 manifest；保存的旧内置版本选择映射到当前随包版本，第三方皮肤继续按安装版本精确选择。

面向 0.12 的旧布局继续使用六个 Settings 状态（audio、calibration、loudness、music、plugins、appearance）。宿主返回这些布局时，将后续新增分类投影为 audio；编译验证与运行时使用同一状态域。新布局按声明的应用版本验证全部可达分类。

`view.artworkStyle` 表示持久保存的 Artwork 选择：`cover` 为封面，`vinyl` 为黑胶，`tapeMachine` 为 Tape Machine。切换 Listening 子视图、工作区或外观时保留该选择；布局可用 `view.listeningView == 'artwork' and view.artworkStyle == 'tapeMachine'` 选择整页磁带场景，并继续绑定 `artwork.cover` 与既有传输组件。应用负责播放与场景状态，皮肤负责场景区域和控制布局。引用此上下文的包须声明 `minAppVersion: "0.13.0"` 或更高，版本不足报告 `COMPAT005`。编译器仅在条件引用该字段时扩展三种样式采样，并与已引用的视图、队列、输入等合法状态组合校验；旧布局保持默认采样规模。状态投影保留 Artwork 选择。

在 Listening 和全屏的 Artwork 页面，Tape Machine 可直接控制播放。播放曲目或系统媒体时，布局同时显示 `artwork.cover` 与 `artwork.actions`，即可用 `"visibleWhen": "view.artworkStyle != 'tapeMachine'"` 收起独立的播放栏。布局仍需声明传输组件。机身提供播放、切歌、定位、音量、随机、循环和 0 VU 参考电平调节。第三个辅助键在普通播放时打开队列，在系统媒体模式下控制音频处理。菜单 `artwork.actions` 也提供播放模式和队列入口。硬件输入监听保留独立的启动、停止和电平控件。

`view.darkAppearance` 与 `workspace` 独立。皮肤可按外观状态选择完整布局及配色，Studio 与 Listening 沿用同一个外观偏好。省略外观组件和条件的既有皮肤保持原有配色。

版本检查依据包自身声明的能力执行。`transport.time` 的 `split` 呈现、效果槽上下文 `slot.byline` 与 `popupMenu.controlStyle.padding` 同样要求 `minAppVersion: "0.12.0"`，版本不足报告 `COMPAT005`。该检查覆盖布局根节点与 breakpoint，以及 renderer 的直接上下文和表达式；菜单 padding 的数值、token 与常量表达式遵循相同门槛。既有皮肤省略菜单 controlStyle 时，可继续继承当前 Foundation 的默认边距；歌词 renderer 的 padding 保持原有版本契约。

以下是 breakpoint 条件对象：

```json
{
  "workspace": "listening",
  "state": "view.listeningView == 'lyrics'",
  "minWidth": 1040
}
```

Listening 与 immersive 布局可声明 `listeningViews` 数组，支持值为 `deck`、`artwork`、`lyrics`、`visualizer`，其中 `deck` 必需。省略时仅提供 Deck；应用在切换到旧皮肤时回到其支持的视图。Deck 须提供其他声明视图对应的 `player.view.*` 入口；当前 Deck 的 `player.view.deck` 入口可选。封面、歌词与音频分析 root 须提供 `player.view.deck`、上一首、播放/暂停、下一首、`app.status` 和对应的 `artwork.cover`、`lyrics.view` 或 `visualizer.view`；immersive 还须提供 `player.restore`。全屏闲置时，操作组件可使用 `visibleWhen: "view.controlsVisible"`，内容与错误提示保持可用。指针移动、按键或退出全屏会恢复操作区。

mini 布局可声明 `expandedSize`，格式与 `preferredSize` 一致，数值须满足根节点最小尺寸及显式声明的最大尺寸，冲突报告 `LAYOUT019`。`player.mini.expand` 切换该尺寸与 `preferredSize`，布局通过 `view.miniExpanded` 选择对应 root。进入 mini 时保留工作区、页面、Listening 视图、队列与播放状态；恢复动作返回进入前的普通窗口或全屏形态。普通窗口的外边界单独保存。Esc 顺序为关闭当前覆盖面板、恢复 mini、退出全屏、返回 Deck；可见的模态编辑器先处理自身退出。

Settings 布局可声明 `settingsSections` 数组，至少包含 audio、plugins、appearance，并保留可达的 Settings 退出入口。顶级分类的 `settings.section.*` 按钮在所有分类状态中保持可见。`calibration`、`loudness` 属于 `audio` 组，`lyrics`、`menuBar` 属于 `appearance` 组，`music` 属于 `sources` 组；声明父组时，子项入口在父组页面及该组的所有子页面中保持可见，其他组中可以收起。父组未声明时，该子项按顶级入口验证。始终显示所有入口的扁平导航同样有效。既有 Audio、Plugins、Appearance 必需组件按选中分类验证；calibration 要求 `output.calibration`，loudness 要求 `settings.loudness.mode` 与 `settings.loudness.target`，music 要求 `settings.music.directories` 与 `settings.music.add`。省略字段的旧 Settings 布局继续采用整页必需组件规则。

分组条件可使用 `"visibleWhen": "view.settingsGroup == 'appearance'"`，并通过 `"margin": { "left": 12 }` 为 `settings.section.lyrics` 和 `settings.section.menuBar` 入口设置缩进。Appearance 页面管理皮肤、主题和强调色；Lyrics 子页面集中管理 Player Lyrics 与 Desktop Lyrics，Menu Bar 子页面配置菜单栏。子页面中的 Appearance 父入口持续可达。分组由应用计算，`view.settingsSection` 保留实际子页面值，表单状态与配置存储沿用对应分类。

内置皮肤将本地目录管理归入 Sources 的 Folders 标签，使用既有目录配置与扫描任务。`musicSources` 的可选 `folders` slot 指向 `directoryList` renderer；省略时使用默认目录 renderer。添加、扫描、取消和移除操作沿用 Sources 的 action 样式与控件尺寸。旧 `music` 分类及 `settings.music.*` 组件仍供第三方布局使用。


绑定 `effects.browser.open` 后，选择器关闭时保留该入口。展开时提供 `effects.browser.close`、`effects.filter`、`effects.add`，并从 `effects.catalog` 与 `effects.browser.list` 中选择一个插件目录。效果链与原生插件编辑器的生命周期独立于选择器显隐。

新增公开组件均使用既有 kind 与 renderer，状态可通过 `state.selected`、`state.enabled`、`state.focused` 等标准上下文绘制：

| Component ID | kind | 应用行为或内容 |
|---|---|---|
| player.view.deck | textButton | 返回 Deck，选中态表示当前视图 |
| player.view.artwork | textButton | 聚焦专辑封面 |
| player.view.lyrics | textButton | 聚焦真实歌词文档 |
| player.view.visualizer | textButton | 进入音频分析视图，应用 0.13.0 起 |
| visualizer.view | visualizer | 显示声谱历史、实时频谱、波形和声像，应用 0.13.0 起 |
| player.mini.expand | textButton | 展开或收起 mini 封面，选中态表示展开 |
| player.mini.options | textButton | 打开封面、置顶、外观与歌词菜单 |
| player.appearance | textButton | 切换亮暗外观，选中态表示深色；偏好独立保存，切换工作区和窗口形态时保持 |
| effects.browser.open | textButton | 打开插件选择器 |
| effects.browser.close | textButton | 关闭插件选择器 |
| settings.section.audio | textButton | 音频设备与路由 |
| settings.section.calibration | textButton | 输出校准 |
| settings.section.loudness | textButton | 响度均衡与分析 |
| settings.section.music | textButton | 音乐目录 |
| settings.section.plugins | textButton | 插件发现与扫描 |
| settings.section.appearance | textButton | 皮肤安装、预览与应用 |
| settings.appearance.languageLabel | label | 可选。界面语言标题，最小 80 × 16，0.14.0 起 |
| settings.appearance.language | comboBox | 可选。跟随系统或选择界面语言，语言名称由应用提供，最小 128 × 28，焦点顺序位于曲库布局之后。切换时保留播放器状态，0.14.0 起 |
| settings.appearance.accentLabel | label | 主题色标题 |
| settings.appearance.accent | comboBox | 中性灰、蓝、青绿、紫、玫红、琥珀和自定义主题色 |
| settings.appearance.accentCustom | textButton | 打开颜色选择器，支持十六进制 RGB 输入 |
| transport.title | label | 播放底栏的当前曲名，与 nowPlaying.title 共享曲目状态 |
| transport.artist | label | 播放底栏的艺术家 |
| transport.artwork | artwork | 播放底栏的真实封面缩略图，复用 artwork renderer |
| nowPlaying.album | label | 当前专辑 |
| nowPlaying.format | label | 源音频格式、可用的码率（kbps）、位深、采样率与声道数。≈ 表示按大小和时长估算的平均码率。点击查看 Signal Path |
| nowPlaying.position | label | 本地曲目的序号与总数；System audio 模式下显示系统媒体会话的只读已播时间与总时长 |
| nowPlaying.favourite | toggleButton | 收藏当前曲目，缺少曲库关联时 disabled |
| library.breadcrumb | label | 一级入口显示名称，详情页显示 Library / 集合名称 |

按钮与 toggle 最小命中区域为 28 × 28；label 最小高度为 16。主题色 comboBox 建议最小 120 × 28，自定义按钮最小 104 × 28；焦点顺序为亮暗外观、主题色预设、自定义颜色、皮肤列表。三个主题色组件均为可选组件，使用标准 enabled、focused、hover、pressed 状态。交互组件在每个完整 root 使用唯一正数 `focusOrder`，建议顺序为导航、视图切换、内容操作、播放控制。切换页面后，键盘焦点交给可见控件；mini 返回时优先恢复进入前仍可见的焦点。完整范例覆盖所有视图、设置分类和展开 mini，见 `examples/CompleteThirdParty/layouts/`。

## 10. Component Catalog

### 10.1 稳定性承诺

Component ID 是 Skin API 的公共 ABI：

- Skin API 1 生命周期内不重命名。
- 行为语义不改变。
- C++ 实现、类名和成员名可以改变。
- 新增可选 Component ID 不提升 Skin API。
- 修改已发布入口的必需组件集合须先判断 Skin API 主版本；新增可选入口可定义自身的必需组件，不改变旧入口要求。
- Skin API 1 的所有 Component ID 在每个最终布局中都是 singleton；独立必需 ID 恰好出现一次；可选 ID 及必需替代组中的每个 ID 最多出现一次。替代组至少提供一个可用组件。

### 10.2 应用框架

| ID | 类型 | 必需位置 | 行为或数据 |
|---|---|---|---|
| app.brand.eyebrow | label | 可选 | 应用副标题 |
| app.brand.title | label | 可选 | 应用名称 |
| app.deviceStatus | label | 可选 | Signal Path 入口，建议为设备名、采样率和输出布局预留两行高度 |
| app.status | label | Studio、Listening、Library、Collection、Immersive、Mini 必需 | `text.primary` 提供可见消息正文，`text.secondary` 为 `Success` 或 `Error`。滚动阅读长消息，点击正文复制全文 |
| app.statusActions | textButton | 可选；0.13.0 起 | Close notification，使用 `icon.close`，最小 28×28，焦点排在通知所在组末尾 |
| workspace.studio | textButton | Studio、Listening 必需；其余页面可选 | 切换到 Studio，保留当前页面 |
| workspace.listening | textButton | Studio、Listening 必需；其余页面可选 | 切换到 Listening，保留当前页面 |
| settings.open | textButton | Studio、Listening、Library、Collection 必需 | 打开 Settings |

workspace.studio 与 workspace.listening 由应用保持互斥 selected 状态。Effects 和 Settings 的关闭按钮为可选组件。提供 `player.open` 的页面式布局通过侧栏切换页面，重复点击当前入口保持当前页；旧版抽屉式布局仍可通过入口按钮切换开关。Esc 返回之前的主页面。Listening Room 皮肤仅在 Now Playing 展示工作区切换，子页面使用页面标题或面包屑。

### 10.3 曲库与队列

| ID | 类型 | 必需位置 | 行为或数据 |
|---|---|---|---|
| library.add | textButton | Studio、Listening 必需 | 打开本地音频文件或文件夹选择器；导入期间变为取消操作，图标上下文从 add 切换为 close；导入目标在开始时确定 |
| library.home | textButton | 可选，0.14.0 起 | 打开首页，最小 68 × 28，前置 home 图标 |
| library.globalSearch.panel | onlineCatalog | 搜索页分支必需，0.14.0 起 | 全局搜索内容，最小 440 × 248 |
| library.quickSearch.panel | onlineCatalog | 运行时组件，0.14.0 起 | 快捷搜索浮窗，复用全局搜索页面板样式，最小 540 × 78，由应用管理布局与焦点 |
| library.globalSearch | textButton | 可选，0.14.0 起 | 打开全局搜索，最小 68 × 28，前置 search 图标 |
| listeningProfile.open | textButton | 可选，0.14.0 起 | 打开听音方案菜单，最小 68 × 28，前置 headphones 图标 |
| library.home.panel | onlineCatalog | 首页分支必需，0.14.0 起 | 首页内容，最小 720 × 390 |
| library.open | textButton | Library、Collection 必需；0.7.0 起 | 打开曲库总览 |
| player.open | textButton | Library、Collection 必需；0.7.0 起 | 返回播放器或工作区会话 |
| library.back | textButton | Collection／Online 的 view.navigationCanGoBack 为 true 时必需；0.7.0 起 | 返回上次访问页面；无历史时可隐藏 |
| library.forward | textButton | 0.14.0 起可选，最小 32 × 32 | 前进至刚刚后退离开的页面，焦点顺序紧随 library.back，历史为空时禁用 |
| library.browsePlaylists / library.browseAlbums / library.browseArtists | textButton | 可选；0.7.0 起 | 切换总览中的歌单、专辑或艺术家集合 |
| library.browseFolders | textButton | 可选；最小 68×28 | 浏览受管理根目录及子目录；复用本地曲库投影，支持 normal、focused、selected、disabled 状态；焦点顺序接在艺术家入口之后，可访问名称为 Folders |
| library.browseSongs / library.browseFavourites / library.browseQueue | textButton | 可选；0.7.0 起 | 打开全部歌曲、收藏歌单；browseQueue 是展开当前布局共享队列的兼容入口，不改变浏览页面，须遵守下述队列目标与开关约束 |
| library.gridSearch | textEditor | 可选；0.7.0 起 | 筛选当前总览中的集合卡片 |
| library.overview.history / library.search.history | textButton | 可选；0.13.0 起 | Recent searches，history 图标，32×32；分别紧邻总览与集合搜索框，焦点紧随相应输入框，恢复查询及集合上下文 |
| library.grid | playlistGrid | Library 总览必需；0.7.0 起 | 具有封面、名称和摘要的集合卡片网格 |
| library.detailCover | artwork | 可选；0.7.0 起 | 当前集合封面，支持与 artwork.cover 相同的 presentation 和 frame slots |
| library.description | label | 可选；0.7.0 起 | 当前集合描述 |
| library.play / library.shufflePlay | textButton | 可选；0.7.0 起 | 从当前集合启动顺序或随机播放 |
| library.search | textEditor | 可选 | 按作品名、艺术家、专辑、格式或声道数筛选当前浏览集合；仅使用队列表格的旧皮肤继续筛选队列；应用 0.2.0 新增 |
| library.collections | comboBox | 可选；0.7.0 起 | 分组选择全部歌曲、专辑、艺术家、收藏和命名歌单；命名歌单可通过可编辑文字重命名 |
| library.newPlaylist | textButton | 可选；0.7.0 起 | 打开新建歌单菜单，提供普通歌单与智能歌单；图标为 playlistAdd |
| library.actions | textButton | 可选；0.7.0 起 | 集合级操作菜单，包含播放集合、队列追加、歌单编辑、撤销及本地 M3U/M3U8 交换；曲目操作放在条目右键或 Shift+F10 菜单，可用操作由应用决定 |
| library.title | label | 可选；0.7.0 起 | 当前浏览集合名称 |
| library.count | label | 可选；0.7.0 起 | 当前集合的曲目数量，右对齐 |
| library.empty | label | 可选；0.7.0 起 | 当前集合或搜索结果的空态提示 |
| library.emptyAction | textButton | 可选；0.13.0 起 | 空态恢复操作，最小 128×32；根据当前页面清除筛选、浏览歌曲或编辑智能歌单规则，可访问名称随操作更新，焦点位于结果列表后 |
| library.tracks | table | Collection 必需；Studio、Listening 可替代 queue.table；0.7.0 起 | 当前浏览集合的有序条目 |
| queue.title | label | 可选 | 播放队列标题 |
| queue.count | label | 可选 | 播放队列曲目数量 |
| library.changeArtwork | textButton | 可选；0.7.0 起 | 选择命名歌单封面；其他集合禁用；支持 PNG/JPEG，应用缓存并保存 |
| queue.toggle | textButton | 可选；0.7.0 起 | 展开／收起共享队列；`state.selected` 表示展开；具有 `icon.queue` surface slot |
| queue.radio | toggleButton | 可选，0.14.0 起 | 智能续播开关，默认皮肤通过 `queue.actions` 菜单提供，最小 72 × 26，`state.selected` 表示已开启 |
| queue.actions | textButton | 可选；0.7.0 起 | 当前队列的另存歌单、导出和清空菜单；右键条目还提供可用的上下移动 |
| queue.table | table | Studio、Listening 与 library.tracks 至少提供一个 | 当前播放条目及已发布的后续播放顺序，包含随机播放计划 |
| queue.empty | label | 可选 | 空队列提示；不能替代 library.add |
| queue.browseLibrary | textButton | 可选；0.13.0 起 | Browse library，最小 128×30；仅实际空队列且有曲库入口时显示，焦点位于队列后 |
| queue.remove | textButton | 可选 | 删除队列选区 |
| queue.clear | textButton | 可选 | 清空播放队列 |
| queue.moveUp | textButton | 可选 | 上移队列选区 |
| queue.moveDown | textButton | 可选 | 下移队列选区 |

收藏以 `favourites` 集合身份常驻歌单网格首位，空收藏也保留。命名歌单的自定义封面优先于自动拼贴；歌单卡片、详情封面和详情标题的右键菜单提供更换／恢复自动封面、重命名、复制和删除；Actions 保留可聚焦的操作入口。内置皮肤与完整示例不单独摆放更换封面按钮，第三方皮肤仍可按需要使用可选的 `library.changeArtwork` 组件。曲目、收藏关系、封面文件缓存与播放行为由应用维护，皮肤通过组件和 slot 决定布局、字体、封面形状及各状态的绘制。

宿主布局过渡读取可选时长 token：`durations.pageChange` 用于内容区切换（缺省 180ms），`durations.panelEnter` 用于右侧面板进入及机架展开（缺省 220ms），`durations.panelExit` 用于面板退出及机架收起（缺省 140ms）。设为 0 时直接完成对应过渡。退出面板的视觉层保留到过渡结束，其覆盖区域继续拦截鼠标；重复操作从当前呈现位置转向新目标。侧栏与播放条保持位置，原生插件通过裁切揭示，macOS 全屏继续使用系统窗口动画。Reduce Motion 直接完成布局；普通窗口缩放与皮肤替换结束当前过渡并应用最终几何。0.12.0 起。

下拉框、操作菜单与子菜单共用宿主的透明度过渡：展开 120ms，关闭 80ms；几何尺寸保持稳定。选择回调和模态结束立即执行，关闭后的视觉副本忽略鼠标与键盘。快速重开同一位置的菜单从当前透明度继续，切换菜单清理旧副本。Reduce Motion 直接显示或关闭菜单，旧皮肤沿用相同宿主行为。第三方插件自绘菜单与操作系统对话框保留各自的交互。

`queue.toggle` 不导航到新页面。应用公开只读布局状态 `view.queueOpen`，皮肤可以将 `visibleWhen: "view.queueOpen"` 声明在队列容器上，也可通过 `not view.queueOpen` 切换其他装饰区域。条件在测量前求值；flex 的空隙、margin 和尺寸一并回收，grid 的显式轨道保持声明尺寸。0.10.0 起还支持独立的 `view.lyricsOpen` 状态；未知上下文、token 和非布尔结果均被拒绝。编译器保留队列与歌词开关的全部四种组合检查，并按表达式实际引用的状态维度扩展验证，数值运算错误报告 `LAYOUT018`。音乐库模式下，`queue.toggle` 必须在两个状态中可达。声明 `queue.toggle` 或兼容入口 `library.browseQueue` 的每个完整 root 都必须在展开状态提供可见的 `queue.table`；`library.tracks` 不能替代此目标。使用 `library.browseQueue` 打开可折叠队列时，还必须声明可达的 `queue.toggle` 以供收起；队列表格始终可见时可省略开关。Live 模式的本地队列保持关闭，采样状态排除 `view.liveInput and view.queueOpen`；Live root 可省略本地队列和队列入口。上述队列可达性约束适用于音乐库模式。这些可达性错误报告 `LAYOUT011`，交互节点继续使用唯一正数 `focusOrder`。布局引擎参数缺省为关闭。完整示例的 Library 与 Collection 入口演示覆盖式队列。

应用启动时队列默认收起；通过队列入口显式展开后，跨页面保留该选择。进入 Now Playing 或切换工作区沿用当前开关状态。Library、Collection 与 Now Playing 复用同一个队列表格和播放计划；皮肤决定浮层、侧栏或上下布局。Default 皮肤将队列放在根 stack 中，通过锚点和 zIndex 覆盖正文，展开与收起不改变其他组件的尺寸和位置；容器声明 pointerEvents: "block" 防止空白区域点穿。点击队列按钮打开后，键盘焦点进入队列；再次点击按钮或由队列处理 Escape 时收起，队列中取得的键盘焦点回到开关按钮。当前编辑控件、状态提示及上层界面优先处理 Escape。内嵌队列继续遵循所在 flex 或 grid 的空间分配。顺序播放时，队列按原顺序保留当前歌曲前后的可播放条目。打开队列会滚动到当前条目，`row.playing` 标记其位置。随机播放时，队列按音频引擎已接收的待播顺序排列，手动 Next 与自然换曲均遵循该顺序。循环播放时，同一条目的下一轮副本合并显示。移除操作以队列条目为单位，当前播放条目固定；移动仅在可保留实际待播顺序的相邻非当前条目间启用。

`queue.table` 与 `library.tracks` 共用 table renderer target、核心行槽和最小尺寸。曲库缩略图和弹层的专用槽见[表格指南](TABLES.md)，可设置 `presentation: "table"` 或 `presentation: "list"`。table 展示标题、位置和时长列；list 使用无表头的较高行，展示标题和时长。省略 presentation 等同于 `table`，行高、表头高度和列几何继续使用解析出的 Skin rowLayout。布局切换和窗口缩放保留表格中的用户列调整；组件从皮肤布局卸载时恢复宿主原始列宽、顺序、可见性、行高和表头高度。`queue.table` 的 presentation 选项自应用 `0.3.0` 起提供；新增 `library.*` 组件要求 `minAppVersion` 为 `0.7.0` 或更高。

新组件沿用所属 kind 的目录最小尺寸：comboBox 为 60 × 28，textButton 为 28 × 28，label 为 0 × 16，table 为 180 × 100。建议焦点顺序为集合选择 100、导入 110、搜索 115、新建歌单 116、集合操作 117、曲目表格 120；同一入口内的其他交互组件须使用不同的正数。

集合详情提供 `library.newPlaylist` 或 `library.actions` 的歌单重命名操作时，应同时放置 `library.collections`。可将 `library.title` 与 `library.collections` 放在同一个高 48 像素的 stack 中，两者锚定四边，并在该详情页放置 `library.detailCover`。应用在普通状态显示只读标题，重命名期间显示可编辑的集合控件；renderer 无需模拟输入框或改变业务可访问性名称。完整示例的 `layouts/collection.json` 演示这组配对。

在 `library` 入口使用 `visibleWhen: "view.libraryHome"` 显示 `library.home.panel`，在 `not view.libraryHome` 分支放置 `library.grid`、搜索和分类栏。两个分支都沿用页面导航和底部播放控件。首页使用 `onlineCatalog` 样式，基础槽位为 `action`、`status`、`results`，可覆盖 `entity.heading`、`heading`、`action.primary`、`action.secondary`、`section.link` 和 `thumbnail.placeholder`。布局通过唯一的正整数 `focusOrder` 安排导航、首页和队列按钮的键盘顺序。

在 `online` 入口中，`view.librarySearch` 分支放置 `library.globalSearch.panel` 和页面标题 `library.breadcrumb`，`not view.librarySearch` 分支放置 `library.online.panel` 和目录工具栏。搜索和目录各自保留查询、选中项与导航状态。搜索页面板使用 `onlineCatalog` 样式，搜索框、结果、操作和状态分别使用 `query`、`results`、`action` 和 `status` 槽位。搜索页与目录页共用侧栏、前进后退和播放控制。快捷搜索通过 `library.quickSearch.panel` 在当前页面上方显示，查询与选择状态独立。首页和两种搜索面板的 `action.icon` 槽位支持紧凑操作，搜索结果栏依次使用 `play`、`playNext`、`queue`、`favourite` 和 `playlistAdd` 图标。缺少图标槽位的皮肤使用 `action` 文字按钮。缺少搜索分支时，应用使用 Foundation 的搜索页。

`library.grid` 的目录最小尺寸为 120 × 160。它的 `playlistGrid` renderer 使用 `controlStyle.minItemWidth` 和 `controlStyle.itemGap` 决定列数与间距；两个值均为逻辑像素。`rowLayout` 在每张卡片的宽度下解析，`bounds.width` 和 `contentBounds.width` 表示单张卡片宽度。正方形封面可以直接使用这个值作为高度，`rowHeight` 可以声明为 `{"$expr":"bounds.width + 72"}`，为封面下方的文字留下 72 像素。卡片高度与五个 slot 的几何由同一份解析结果决定。

| slot | renderer target | 内容 |
|---|---|---|
| card.surface | surface | 整张卡片的背景及 hover、pressed、selected、focused、disabled 状态 |
| card.cover | artwork | 单张封面或应用合成的拼贴；缺少封面时由 renderer 绘制占位图形 |
| card.title | label | 集合名称 |
| card.summary | label | 曲目数量与总时长摘要 |
| card.date | label | 集合说明与已知创建日期；智能歌单包含类型说明，未知日期不显示 |

五个 slot 均须在 `rowLayout.slots` 中声明。卡片是应用拥有的可访问按钮，键盘和点击行为由应用实现；slot 可以读取通用 `state.*`。这些 slot 还提供 `collection.id`、`collection.name`（string），`collection.trackCount`、`collection.durationSeconds`、`collection.createdAtMs`（number）和 `collection.hasArtwork`（boolean）。`createdAtMs` 使用 Unix 毫秒，0 表示日期未知，renderer 应省略日期或显示未知状态。`card.cover` 同时保留标准 `artwork.*` context。集合字段仅在网格卡片 slot 中可用，不属于独立 label、artwork 或网格背景的上下文。

卡片的键盘焦点由 `card.surface` 表现，该 slot 的 renderer 必须通过可见焦点验证。网格本体不接收键盘焦点，`playlistGrid` renderer 无需声明 focused 状态。

完整声明见示例包中的 `components/playlist-grid.json`、`components/collection-card.json` 和 `layouts/library.json`。新入口、组件和 renderer 均要求 `minAppVersion: "0.7.0"`。

两个表格的 `row.surface` 和 `cell.*` slots 提供以下上下文；表格主体和表头不提供逐行数据：

- row.index：整数。
- row.selected：布尔，当前浏览选区。
- row.playing：布尔，当前加载的播放条目标记；与 row.selected 独立，暂停时仍可保留标记；0.7.0 起。
- row.animating：布尔，当前行对应正在播放的曲目，且系统允许动态效果；暂停、停止或 Reduce Motion 时为 false；0.11.0 起。
- row.playbackSeconds：number，当前行对应的播放位置，单位为秒；其他行为 0。可结合 row.animating 绘制播放状态提示，皮肤决定节奏和几何；此值为播放位置，不表示音频电平；0.11.0 起。
- value.normalized：在行与单元格 slot 中，`row.animating` 为 true 时为 1，否则为 0；可使用 `value` transition 平滑衔接播放与暂停。0.12.0 起。
- row.favourite：布尔，对应曲库记录是否收藏；0.7.0 起。
- row.dropEdge：number，-1 表示在该行前插入，0 表示无插入标记，1 表示在该行后插入；0.7.0 起。
- row.available：布尔，曲目是否可播放。内置标题 renderer 在行首状态位显示缺失警示，与播放标记共用位置；tooltip 与读屏行名称包含 Missing。
- row.title：字符串，曲名原文；可用状态由 row.available 单独提供。
- row.location：字符串。
- row.artist：字符串；没有艺术家元数据时为空。
- row.album：字符串；没有专辑元数据时为空。
- row.duration：字符串。
- column.id：title、location、duration、artist、album 或 index，仅在 cell.* slots 中提供。

引用 `row.playing`、`row.favourite` 或 `row.dropEdge` 的皮肤须将 `minAppVersion` 设为 `0.7.0` 或更高；引用 `row.animating` 或 `row.playbackSeconds` 时须为 `0.11.0` 或更高。播放期间应用仅刷新可见的当前播放行。播放状态改变后，声明的 `value` transition 可继续绘制至结束；结束后停止动画刷新。隐藏列表停止刷新，Reduce Motion 跳过受其控制的过渡。内置皮肤与完整示例以四根竖条标记当前曲目，使用播放位置生成不同节奏和相位的高度变化。竖条占用 16 × 16 的区域，高度保持在 5–14 像素；暂停和减少动态效果时显示静态频谱形状。

表格不向皮肤暴露文件对象；`row.location` 保持 Skin API 1 的原始绝对路径语义。`cell.location` 的 `text.primary` 与 `row.location` 始终是同一个绝对路径，`column.id` 仍为 `location`。Default 内置皮肤的专用 location label renderer 显式读取 `row.artist` 与 `row.album`，二者都为空时回退到 `text.primary`。第三方皮肤可以选择元数据字段，但不能把 `row.location` 或 `text.primary` 重新解释为艺术家/专辑。字符串内容及是否脱敏由应用决定，皮肤只决定是否以及如何绘制。

Library 的 `collection` 布局可用 `when.state` 条件 `view.compactCollection` 在常规分支前声明紧凑分支。默认值对应大封面。两个分支使用相同的 `library.tracks`、搜索框和播放控件，切换时保留列表状态。引用该字段或曲库布局设置组件时，清单的 `minAppVersion` 至少为 `0.14.0`。使用 `MoonwakeSkinTool layout` 或 `snapshot` 检查时可添加 `--compact-collection`。

在 `library.tracks` 的 table 呈现中，若 rowLayout 同时声明 `cell.artist`、`cell.album` 与 `cell.index`，请绑定同名的 label 渲染器。索引列位于最左侧，默认宽度 40，显示过滤和排序后从 1 起算的行号。标题列会为曲目封面预留一个行高的宽度，专辑详情只绘制顶部专辑封面。

Online 的歌曲表格显示页内序号、歌名、歌手、专辑与时长。可选 `cell.index` slot 的 `text.primary` 为从 1 开始的本页序号，`column.id` 为 `index`；`row.index` 仍从 0 开始，`row.duration` 保持实际时长。`cell.artist`、`cell.album` 分别接收对应元数据。省略任一单元格 slot 时使用当前皮肤的 `label.default`。这些单元格沿用完整的 `row.*` 上下文与统一的可见键盘焦点状态。

`library.tracks` 与 `queue.table` 的 table presentation 支持可选的 `cell.artist` 与 `cell.album` 独立列（0.7.0 起）。rowLayout 同时声明这两个 slot 时，应用用 Artist、Album 两列替代合并元数据列；各自的 `text.primary` 是对应字段。省略时保留 `cell.location` 的原有行为。list presentation 仍使用紧凑布局。列宽、行高和字体由皮肤决定，列排序由应用实现。

单击只改变浏览选择；双击或显式播放动作启动播放。Cmd/Shift 多选、菜单操作和拖拽使用条目身份，因此同一曲目的重复引用可分别选择和编辑。搜索、排序和切换集合不改变当前播放、音频设备或效果链。撤销恢复列表内容并保留当前播放位置；移除歌单条目不删除本地音乐文件。搜索投影无法确定完整列表插入位置时，应用禁用重排拖拽。皮肤通过 row.selected 与 row.playing 分别呈现选择和播放状态，通过 row.dropEdge 绘制插入线，业务动作和命中语义由应用拥有。

### 10.4 当前播放与封面

| ID | 类型 | 必需位置 | 行为或数据 |
|---|---|---|---|
| artwork.cover | artwork | 可选 | 应用生成或读取的封面 |
| artwork.ambience | artwork | 0.13.0 起，可选 | 当前封面的柔化背景，presentation 为 `ambience` |
| artwork.sourceStatus | textButton | 0.14.0 起，可选 | 设备页隐藏底栏速率时，页头显示实际播放倍率并提供快捷调节。最小 80 × 28，建议 92 × 28 |
| artwork.sourceBypass | textButton | 0.14.0 起，可选 | 隐藏底栏时启用、旁路或恢复播放源处理，最小 28 × 28 |
| artwork.actions | textButton | 0.13.0 起，可选 | Focused Artwork 的设备、2D / 3D 和 Show Cover 菜单；icon.more；最小尺寸 28 × 28，建议 32 × 32，焦点顺序在视图切换之后 |
| artwork.metadata | label | 可选 | 源音频格式、可用的码率、位深、采样率和声道摘要，点击查看 Signal Path |
| nowPlaying.eyebrow | label | 可选 | NOW PLAYING 等提示 |
| nowPlaying.title | label | 可选 | 当前曲目标题 |
| nowPlaying.metadata | label | 可选 | 当前曲目来源或状态 |
| nowPlaying.artist | label | 可选；0.10.0 起 | 当前曲目艺术家 |

artwork renderer 可装饰 frame、background 和 overlay，但实际封面内容由组件提供，皮肤不能替换当前曲目的业务数据。`presentation: "contain"` 保留完整图片，`presentation: "cover"` 填满目标矩形并允许裁切。先绘制 frame.background 与可选氛围，最后绘制 frame.overlay。平面封面的主体依次绘制 artwork renderer 和实际图片。立体封套、黑胶与磁带机使用各自的[设备场景和材质槽](ARTWORK.md)。

应用分别保存 Cover、Vinyl、Tape Machine 的 2D / 3D 选择，并为后两种设备分别保存 Show Cover 开关。Tape Machine 在面板中显示当前封面、曲名、艺术家和时间。单击封面可在机身缩略图和独立大封套之间切换。2D 使用正面图形，3D 使用带透视和材质的封套或设备。实体光影由离线素材提供。播放位置驱动唱臂、唱片与磁带卷盘，暂停、隐藏与系统减少动态效果时停止持续旋转。曲库缩略图和歌词配图始终使用原封面。菜单 `artwork.actions` 继承当前布局的 popupMenu 样式。

设备、封套与纸标在 `artwork.cover` 内共同构图。Vinyl 和 Tape Machine 可分别打开 Show Cover。皮肤按 `view.artworkStyle` 选择布局，2D / 3D 与 Show Cover 由应用在既有图片区域内处理。默认皮肤在 Vinyl 页使用底栏，在 Tape Machine 页使用机身播放键和页头速率控件。快捷调速和旁路均作用于当前音频模块。画面设备的独立设置位于 `artwork.actions` 菜单。

若要声明实际图片的目标矩形和圆角裁切，artwork renderer 可提供一个顶层 `roundedRect` layer，ID 固定为 `image-clip`：

```json
{
  "id": "image-clip",
  "type": "roundedRect",
  "frame": { "anchor": "bounds", "inset": 8 },
  "radius": { "$ref": "metrics.panelRadius" },
  "fill": "#00000000",
  "clip": true
}
```

- `frame` 是实际封面图片的目标矩形；contain/cover 在该矩形内计算。
- `radius` 是图片的 corner radius；`clip: true` 才会把同一个 roundedRect 路径应用到实际图片。
- `frame` 与 `radius` 可使用该 artwork renderer 原本允许的 token、bounds 表达式和 artwork 上下文；编译器继续按标准 roundedRect Schema 校验类型、引用和表达式。
- 该层仍属于 artwork renderer，因此 `fill` 通常应为透明色。overlay 仍只用于图片之后的视觉装饰。
- 既有 Skin API 1 皮肤若没有 `image-clip`，继续使用完整组件 bounds 且不额外裁切；Foundation 与 Default 均使用该层定义圆角。

artwork renderer 还可声明一个顶层 `roundedRect` layer，ID 为 `image-ambience`，把当前封面的低分辨率模糊图作为背景：

```json
{
  "id": "image-ambience",
  "type": "roundedRect",
  "frame": { "anchor": "bounds", "inset": 8 },
  "radius": { "$ref": "metrics.panelRadius" },
  "fill": "#00000000",
  "opacity": 0.18,
  "visible": { "$expr": "artwork.hasImage" }
}
```

`frame` 指定氛围图片的目标矩形，图片按 cover 填充并始终按 `radius` 裁切；`opacity` 与 `visible` 控制强度和显示。它们支持既有 token、bounds/artwork 上下文表达式及状态 variants。应用仅在封面改变时生成模糊缓存；标题等文本更新不触发重新生成。皮肤不提供封面路径，不读取用户文件。缺少此层或没有有效封面时不绘制氛围图，既有第三方皮肤与 Foundation 保持原行为。该层的 shadow 仍由标准 renderer 绘制，不改变 `image-clip` 的实际图片裁切契约。完整配置见 `examples/CompleteThirdParty/components/artwork.json`。

`artwork.ambienceBrightness` 是 0.13.0 起的只读数值，范围 0–1，表示已准备氛围图的最大感知亮度上界。宿主在后台以 RGB 的 2.2 次幂和 0.2126／0.7152／0.0722 权重计算亮度，再取 1/2.2 次幂并乘透明度；换曲时连续插值两端上界。尚无缓存数据时为 1。皮肤可用 `min(1, 0.20 / max(0.20, artwork.ambienceBrightness))` 限制整张图的强度，搭配统一底色协调前景对比度。该字段提供统计值，皮肤仍无法读取封面像素。使用时声明 `minAppVersion: "0.13.0"` 或更高。

### 10.4.1 歌词与播放器呈现

应用 0.10.0 新增以下组件与可选入口；使用它们的皮肤声明 `minAppVersion: "0.10.0"`。未使用这些能力的 Skin API 1 包保持有效。

| ID | kind / target | 行为与状态 |
|---|---|---|
| lyrics.view | lyrics | 歌词正文；presentation 为 `document`（默认）或 `line` |
| lyrics.toggle | textButton | 展开／收起普通窗口的歌词；selected 表示展开；icon.lyrics |
| lyrics.actions | textButton | 应用提供的来源、导入、在线匹配、重试和时间偏移菜单；icon.more |
| lyrics.follow | textButton | 恢复播放位置跟随；selected 表示正在跟随 |
| player.fullscreen | textButton | 进入全屏呈现；icon.fullscreen |
| player.mini | textButton | 进入迷你窗口；icon.mini |
| player.restore | textButton | 恢复进入替代呈现前的窗口；Immersive、Mini 必需；icon.restore |
| player.pin | textButton | 迷你窗口置顶；selected 表示置顶；icon.pin |

全部按钮沿用 textButton 的最小尺寸 28 × 28、键盘焦点和状态上下文。普通 Listening 的焦点顺序宜为歌词开关、全屏、迷你、歌词操作、正文、播放控制；Mini 宜为置顶、恢复、正文、上一首、播放／暂停、下一首、音量。皮肤为每个交互 Component Node 提供唯一正数 `focusOrder`。`lyrics.view` 最小为 80 × 28；正文建议至少 300 × 260。业务文字、可访问性名称、歌词来源和时间戳由应用拥有。

`lyrics` renderer 必须提供 `controlStyle`：`padding` 为正文左右内边距，`lineGap` 为歌词段落之间的逻辑像素间距，`followAnchor` 为当前歌词顶边在视口高度中的比例，`followDurationMs` 为跟随滚动时间；0 表示立即定位。应用的减少动态效果设置会关闭跟随动画。超出单次 renderer 的 maxLines 时，应用分段绘制完整正文并保留原时间戳。当前行变化不重新压缩字体，换行按对应 label slot 的字体、字号与宽度计算；行高预留普通和 selected 样式中的较大值，避免逐行跳动。

应用 0.12.0 起可声明 `edgeFadeHeight`，表示正文视口上下边缘的透明渐隐高度，单位为逻辑像素，范围为 0–256。宿主按解析后的原文字号相对皮肤字号的比例缩放渐隐高度，并将实际高度限制为视口高度的四分之一。上下两端使用平滑的透明度曲线，在完全透明和完全不透明处均以零斜率衔接；只有对应方向仍有正文内容时才渐隐该边缘。渐隐作用于歌词文字，透出其后的皮肤背景；空态与 `line` 呈现保持完整显示。省略或设为 0 时保留直接裁切行为，兼容既有 Skin API 1 包。使用该字段的包需声明 `minAppVersion: "0.12.0"` 或更高，越界沿用 `RENDER004`，类型错误沿用 `RENDER005`／`RENDER006`。

应用 0.13.0 起可声明 `inactiveBlurRadius`，指定正文非当前歌词的最大高斯虚化半径，单位为逻辑像素。用户可在歌词菜单中选择 Off、Subtle、Standard 或 Deep。Standard 为默认选项。自动跟随时，当前行保持清晰，邻近行向视口边缘逐渐变淡、虚化。Deep 会缩短从清晰到完全虚化的距离。鼠标指向、键盘浏览和手动滚动时提供清晰文字。宿主缓存可见段落的虚化图像，并在段落离开视口后释放。省略或设为 0 时保持清晰正文。

歌词字体可由用户在 Settings → Appearance → Lyrics 中选择本机已安装的字族。用户选择覆盖原文、译文、读音、迷你歌词以及空态标题和说明的字族；字重、字距和后备字族继续来自对应 label slot。用户指定的绝对 pt 字号应用于原文，译文、读音与空态文字按其相对原文的皮肤字号比例缩放；绝对 pt 行间距应用于歌词段落及空态标题和说明之间的间隔。旧偏好继续使用原有字号与行距倍率，编辑相应尺寸后改用绝对值。空态文本框随字号等比缩放，保留皮肤指定的相对位置。宿主使用同一字体解析结果进行测量、换行、清晰绘制与虚化缓存，恢复 Follow Skin 后使用完整的皮肤字体配置。

内置歌词使用稳定的字体、字号与换行尺寸，通过平滑滚动、亮度和虚化过渡标识当前行。首句在原位置渐显，后续切行沿正文方向移动；减少动态效果时直接定位到当前行。

增强 LRC 的逐词时间标记和 LX 的相对起始时间、持续时长由应用保存。宿主按字形排版后的实际宽度从左到右填色，边界可以穿过单个字形。带逐词时间的原文按词推进并轻微上浮。只有逐行时间时，整句在行时间戳处同时高亮，直到下一行、空白标记或播放结束。减少动态效果会关闭上浮，保留填色。译文与读音保持静态。原文与独立逐词流按时间和完整文字匹配后共享字词时间。鼠标保持静止时，滚动与重新排版会更新悬停行，移出鼠标位置的歌词重新参与距离虚化。

| slot | target | 内容 |
|---|---|---|
| line.text | label | 原文段；`text.primary` 为完整文本，可包含换行 |
| line.romanization | label | 可选读音段；省略时使用 line.text |
| line.translation | label | 可选译文段；省略时使用 line.text |
| empty.title | label | `text.primary` 为加载、无歌词、纯音乐或错误状态标题 |
| empty.detail | label | `text.secondary` 为状态说明与可用恢复动作提示 |

`line.text` 与已声明的辅助文字 slot 的字体测量使用其根层 ID 为 `label` 的 Text layer（缺失时报告 `RENDER004`）；该 layer 的 frame 定义文本宽度，字号不会因长文本而缩小。正文样式宜使用 `maxLines: 32`、`overflow: "clip"`，单行呈现宜使用 `maxLines: 1`、`overflow: "ellipsis"`。正文组件使用应用计算的行 bounds 绘制每个 slot，皮肤决定字体、颜色、对齐与状态；空态 slot 接收整个内容区域，可自行安排标题和说明的 frame。

主体和 slots 均可访问 `lyrics.synced`、`lyrics.following`、`lyrics.hasText`（boolean），以及 `lyrics.presentation`（`document` / `line` / `desktop`）。桌面窗口从当前皮肤的 `lyrics.desktop` 读取可选的 `desktop.content` 映射，省略时沿用 `lyrics.desktop`，按可用高度优先显示当前原文，长句随播放位置横移。`lyrics.showTranslation` 与 `lyrics.showRomanization` 表示两类辅助文字的显示偏好。行 slot 提供 `line.index`、`line.timeSeconds`（number），`line.active`、`line.past`、`line.synced`（boolean），以及 `line.role`（`original` / `romanization` / `translation`）。主体与空态中的 line.index 为 -1、timeSeconds 为 0、active/past/synced 为 false，role 为 original。

同步歌词按原文、读音、译文排列在同一个时间组内。可选的 `line.romanization`、`line.translation` label slot 分别绘制读音与译文；省略时沿用 `line.text`。各 slot 的 `text.primary` 始终是当前段的完整文本，`line.index` 和 `line.timeSeconds` 仍指向同一组。组内间距取 `controlStyle.lineGap` 乘 `metrics.lyrics.annotationGapRatio`（默认 0.25），组间使用完整 lineGap；每一段独立换行，并预留普通与 selected 样式中的较大高度。原文为空的辅助时间组按实际内容显示。混合流中的无轴原文，以及没有时间轴的完整辅助文本，在同步正文之后分段呈现，line.synced 为 false、timeSeconds 为 0，支持阅读与显示开关。

行的 `state.selected` 表示当前播放组，hover 表示可跳转的鼠标指向组，focused 表示键盘浏览组；尚未浏览时对应当前播放组或首组。同组各段同时高亮，并使用同一跳转时间；键盘焦点只赋给首个可见段，避免多重焦点标记。正文焦点由行文字呈现，空态由 `empty.title` 呈现。主体不绘制焦点框或整块背景高亮，文字字形度量在获得焦点时保持稳定。

同步正文跟随当前时间；滚轮、上下方向键与 Page Up / Page Down 暂停跟随，连续 5 秒没有新的浏览操作后自动恢复。Home 或 `lyrics.follow` 可立即恢复跟随。默认皮肤使用自动恢复行为；第三方皮肤可继续绑定 `lyrics.follow`。点击同步行或在键盘浏览后按 Enter 请求跳到原始时间戳，应用统一处理用户保存的时间偏移。请求被接受后立即高亮目标行并恢复跟随；请求失败时保留浏览位置。纯文本提供滚动阅读，时间跳转要求同步歌词与可跳转的播放来源。System audio 使用当前外部播放器的歌曲信息、时间和跳转能力；来源改变或等待媒体信息时清除旧歌词，硬件输入显示对应空态。暂停状态下跳转保持暂停。`line` 呈现只显示当前同步行；纯文本显示首段，尚未到第一条时间戳时不伪造活动行。

布局状态 `view.lyricsOpen` 默认关闭，与 `view.queueOpen` 独立。可将 `visibleWhen: "view.lyricsOpen"` 放在歌词列容器上以回收隐藏后的空间。每个声明 lyrics.toggle 的完整 root 都必须让该按钮在所有状态可达，并在歌词展开时提供可见的 lyrics.view；违反时报 `LAYOUT011`。

`entrypoints.layouts.immersive` 用于全屏，`entrypoints.layouts.mini` 用于紧凑窗口。两个入口都必须包含 `app.status`、`player.restore`、`transport.previous`、`transport.playPause`、`transport.next`。音量、封面、标题、歌词、操作菜单可按布局需要组合。它们复用当前播放、队列、音量和效果链，切换窗口呈现时保留音频设备。Foundation 为两个入口提供完整回退。

`app.status` 承载来源导入、搜索和保存失败等应用通知，必须有正面积且保持在可见区域内。可将通知放入 stack 中作为浮层，保持播放与歌词布局的尺寸。Mini 使用独立的紧凑区域。可选的 `app.statusActions` 随各类通知一起显示，点击即可关闭当前提示。将按钮放在通知右侧，或叠放在通知右端。叠放时，应用从 `contentBounds` 右侧扣除按钮占用的空间。正文应锚定 `contentBounds`，背景可覆盖整个 `bounds`。

正文使用名为 `label` 的文字图层时，应用依据该层的字体、内边距和 `maxLines` 排版。主窗口右上角的浮层可向左、向下展开，关闭按钮随通知垂直居中。内置皮肤最多同时显示六行。Mini 和行内通知保持原尺寸，超出可见范围的内容可滚动阅读。悬停时通知保持可见。

普通提示显示 3 秒，警告和错误优先显示 6 秒。指针停在正文或关闭按钮上时，提示保留到移开。所有布局均可点击正文复制完整内容，按 Esc 关闭当前提示。应用按当前皮肤的 `durations.pageChange` 淡入和淡出通知，启用减少动态效果时即时切换。

布局文件可声明顶层 `preferredSize: { "width": 480, "height": 200 }`，表示窗口内容区的建议逻辑像素尺寸。数值必须大于 0，且不得小于 root 的 minWidth/minHeight；冲突报告 `LAYOUT019`。Mini 的窗口约束来自 root 的 minWidth、minHeight、maxWidth、maxHeight，建议尺寸来自 preferredSize；应用保存并恢复进入前的普通窗口边界。全屏使用实际屏幕内容区尺寸。完整示例的 Mini 最小为 380 × 170，紧凑建议尺寸为 480 × 192，展开建议尺寸为 480 × 560。

### 10.5 播放控制

| ID | 类型 | 必需位置 | 行为或数据 |
|---|---|---|---|
| transport.previous | textButton | Studio、Listening、Library、Collection 必需 | 上一曲或回到曲首 |
| transport.playPause | textButton | Studio、Listening、Library、Collection 必需 | 播放或暂停 |
| transport.next | textButton | Studio、Listening、Library、Collection 必需 | 下一曲 |
| transport.systemPrevious | textButton | 可选，0.12.0 起 | 系统媒体会话上一曲 |
| transport.systemPlayPause | textButton | 可选，0.12.0 起 | 系统媒体会话播放或暂停 |
| transport.systemNext | textButton | 可选，0.12.0 起 | 系统媒体会话下一曲 |
| transport.systemSeek | linearSlider | 可选，0.12.0 起 | 系统媒体播放位置；沿用 linearHorizontal 呈现 |
| transport.systemTime | label | 可选，0.12.0 起 | 系统媒体当前时间与总时长，支持 split 呈现，点击查看 Signal Path |
| transport.systemShuffle | toggleButton | 可选，0.12.0 起 | 系统媒体随机播放 |
| transport.systemRepeat | textButton | 可选，0.12.0 起 | 系统媒体循环播放模式切换 |
| transport.seek | linearSlider | Studio、Listening、Library、Collection 必需 | 播放位置 |
| transport.time | label | Studio、Listening、Library、Collection 必需 | 当前时间与总时长，点击查看 Signal Path |
| transport.shuffle | toggleButton | 可选 | 随机播放 |
| transport.repeat | comboBox | 可选 | Repeat Off、All、One；保留既有下拉框接口 |
| transport.repeatCycle | textButton | 可选 | 点击循环切换 Off → All → One；0.6.1 起，图标 slots 为 icon.repeat / icon.repeatOne |
| transport.sourceStatus | textButton | 可选，0.14.0 起 | 当前播放源模块与速率，点击打开参数菜单。最小 80 × 28 |
| transport.sourceBypass | textButton | 可选，0.14.0 起 | 旁路或恢复当前播放源模块，保留参数。最小 28 × 28 |
| transport.volumeLabel | label | 可选 | VOLUME |
| transport.volumeValue | label | 可选 | 格式化音量 |
| transport.volume | slider | Studio、Listening、Library、Collection 必需 | 主输出音量 |

默认皮肤在音量前依次排列 `transport.sourceBypass` 和 `transport.sourceStatus`，焦点顺序与画面一致。图标版旁路键通过 `icon.name` 读取 `power`，文字版使用 `text.primary`，`state.selected` 表示旁路。设备页提供快捷调速。首次启用 Vinyl 或 Tape 后，其他视图的底栏也保留这两个按钮。旁路时速率为 1×，按电源键恢复原有设置。系统接管播放和实时输入期间隐藏这两个按钮。

transport.volume 允许 presentation：

- linearHorizontal
- rotary

transport.seek 仅允许 linearHorizontal。皮肤不能改变值域或步进。

滑条省略 `presentation` 时采用公开组件目录列出的首个呈现：`transport.volume`、`transport.seek` 与 `transport.systemSeek` 为 `linearHorizontal`，`output.vuReference` 为 `linearVertical`。切换布局会重新应用该默认值。

应用 0.12.0 起，`transport.time` 支持可选 `presentation: "split"`，renderer 目标仍为 `label`。该呈现的 `text.primary` 是已播放时间，`text.secondary` 是曲目总时长；两个值由应用格式化，右侧表示总时长。省略 presentation 时，`text.primary` 保持既有的“当前时间 / 总时长”，旧皮肤继续兼容。使用 split 的皮肤应声明 `minAppVersion: 0.12.0` 或更高，未知或空曲目时间显示 `0:00`，可访问性文本保持完整组合时间。

可将时间标签与 `transport.seek` 放在同一个 stack：时间标签铺满，左右各绘制一个时间；滑块左右各留 48 px，保证时间与拖动区域分离。完整示例的 Listening 布局与 `label.timeSplit` 展示该组合。该标签为只读信息，焦点顺序和拖动行为继续由滑块承担。非法 presentation 沿用 `LAYOUT014`。

### 10.6 效果链

| ID | 类型 | 必需位置 | 行为或数据 |
|---|---|---|---|
| effects.open | textButton | 可选 | 打开 Effects 工作面板 |
| effects.close | textButton | 可选 | 关闭 Effects，恢复展开前的页面和工作区，保留曲库浏览历史 |
| effects.summary | label | 可选 | 当前效果链摘要 |
| effects.title | label | 可选 | 面板标题 |
| effects.preset.select | comboBox | 可选 | 效果链预设选择与命名草稿；0.9.0 起 |
| effects.preset.actions | textButton | 可选 | 效果链预设保存、管理与导入导出；0.9.0 起 |
| effects.filterLabel | label | 可选 | 筛选标签 |
| effects.filter | textEditor | Effects 必需 | 名称、厂商、类型和格式的文字搜索 |
| effects.typeFilter | comboBox | 可选 | 按插件上报类型筛选，0.6.0 起 |
| effects.manufacturerFilter | comboBox | 可选 | 按厂商筛选，0.6.0 起 |
| effects.formatFilter | comboBox | 可选 | 按 AU/VST3 格式筛选，0.6.0 起 |
| effects.scope | comboBox | 可选 | 为新增效果器选择完整总线、单声道或声道对；0.4.0 起 |
| effects.scopeLabel | label | 可选 | 效果器作用范围标题；0.4.0 起 |
| effects.catalog | comboBox | Effects 与 effects.browser.list 二选一 | 可插入插件目录 |
| effects.browser.list | pluginList | Effects 与 effects.catalog 二选一 | 列表式插件目录，支持可选的 `popover` 呈现 |
| effects.add | textButton | Effects 必需 | 插入所选插件 |
| effects.clearTails | textButton | 可选 | 清除所有已加载插件的尾音与宿主延迟缓冲，保留参数、作用声道和单插件旁路状态；0.6.1 起 |
| effects.bypassAll | textButton | 可选 | 切换所有活动通道的插入效果旁路，保留各通道 EQ、发送、推子、静音、独奏与房间校准；0.6.1 起 |
| effects.compare.original | textButton | 可选 | 试听仅旁路插入效果的延迟对齐混音；selected/toggled 表示原声路径；0.11.0 起 |
| effects.compare.processed | textButton | 可选 | 试听当前效果链；selected/toggled 表示处理后路径；0.11.0 起 |
| effects.compare.match | textButton | 可选 | 开关等响度测量和试听补偿；toggled 表示启用；0.11.0 起 |
| effects.compare.reset | textButton | 可选 | 重新测量当前片段的响度差；0.11.0 起 |
| effects.compare.status | label | 可选 | 测量进度、固定补偿值与中断状态；0.11.0 起 |
| effects.chain | effectChain | Effects 必需 | 动态效果槽列表 |
| effects.empty | label | 可选 | 空效果链提示 |
| effects.outputLayout | comboBox | 可选 | 选择混音与效果总线的声道布局 |

Default 的 Effects 顶栏使用 `console.mixLabel`、`effects.outputLayout`、`console.monitorLabel` 和 `console.monitoring` 展示混音布局与监听路径。`effects.bypassAll` 切换所有通道的插入效果。机架上方的通道选择器显示通道名和声道格式，效果链预设作用于当前通道。`effects.compare.match` 和 `effects.compare.reset` 控制响度匹配与重新测量。`effects.compare.status` 在匹配关闭时显示当前通道的插入数量。皮肤也可用 `effects.compare.original` 与 `effects.compare.processed` 直接选择同一组旁路和处理状态。

`effects.clearTails` 是一次性操作；没有已加载插件时禁用。播放中的音乐仍继续送入效果链，因此清除后可产生新的尾音。插件自身生成的持续声音不属于缓存尾音。

`effects.bypassAll` 通过 `state.selected` 表示旁路已开启，输出在原声与效果信号之间短暂淡变；效果器继续处理，以免恢复时释放冻结的旧缓存。该开关是会话内的监听状态，不写入插件预设或应用存档，切换工作区保持不变。空效果链且未开启旁路时禁用。两个按钮使用标准 `textButton` 状态和最小尺寸 28 × 28；建议宽度至少 104，并将焦点顺序安排在效果筛选控件之前。完整示例在 Effects 标题行放置这两个控件。

### 模拟调音台与通道检查器

从应用 0.14.0 起，Studio 和 immersive 的 Studio 工作区可以使用下列 Skin API 1 组件。引用这些组件或布局条件 `view.consoleInspectorExpanded`、`view.consoleSpatial` 时，将 manifest 的 `minAppVersion` 设为 `0.14.0` 或更高。

| 组件 | 渲染目标 | 最小尺寸（逻辑像素） | 用途 |
|---|---|---|---|
| `console.mixLabel` | `label` | 26 × 24 | 混音布局选择器的只读标题，双行导航显示 Layout，单行显示 Mix |
| `console.monitorLabel` | `label` | 68 × 24 | 当前监听去向 Speakers 或 Headphones，建议为较长的名称预留至少 88 个逻辑像素 |
| `console.monitoring` | `comboBox` | 152 × 26 | 选择音箱直出，或在混音前、Master 后进行耳机渲染 |
| `console.views` | `surface` | 260 × 28 | 容纳 Source、Input、Spatial 和 Mixer 标签及信号链导航 |
| `console.mixer` | `channelMixer` | 260 × 180 | 承载当前视图，Mixer 页显示混音声道、虚拟总线和固定的 Master |
| `console.inspector` | `surface` | 260 × 32 | 当前通道的前级、极性、八段均衡和插入效果 |
| `console.addChannel` | `textButton` | 64 × 26 | 选择 Group 或 Aux、指定声道宽度并创建通道 |
| `console.racksMenu` | `textButton` | 52 × 26 | 选择通道条上显示的前级、EQ、插入、发送与输出路由 |
| `effects.channelSelect` | `comboBox` | 96 × 26 | 切换当前通道及 Effects 页停靠的原生插件编辑器 |

Studio 的全局工具栏在四个视图中保持可见。按顺序放置 `console.mixLabel`、`effects.outputLayout`、`console.monitorLabel` 和 `console.monitoring`。布局选择器决定混音声道数。Speakers 选择 Direct 时，设备按混音布局输出。Before Mix 在进入立体声混音台前进行双耳渲染，After Mix 将 Master 渲染为双声道耳机信号。可选项由应用根据设备和平台能力提供。

默认皮肤的 Studio 与 Listening 共用侧栏、页面标题栏和底部播放栏。Studio 将 `console.views` 放在标题栏下方的信号链工具栏中，通道条和检查器沿用当前主题的画布背景。高度达到 38 个逻辑像素时，每个信号链按钮分两行显示视图名称和信号状态，两行共用点击区域和键盘焦点。单行布局的标签按钮使用 `console.mixer` 的 `view.tab` 样式槽，缺省时回退到 `strip.action`。信号链按钮使用 `strip.route`，回退到 `view.tab`。默认皮肤将新增通道和 View 放在混音台工具栏左侧，效果器和仪表控件放在右侧。通道概览使用工具栏中最长的连续空白区域。左右箭头切换可见通道，Master 与检查器保持原位。

单行布局可在工具栏下方用一个 `row` 放置 `console.views`、`console.addChannel` 和 `console.racksMenu`。为 `console.views` 设置 `grow: 1`，建议高度为 28 个逻辑像素。空间不足时优先保留混音与监听顺序，最窄时收成一个 Signal Path 入口。省略 `console.views` 时，应用将标签放在 `console.mixer` 顶部。

内置布局在标签行下方用一个 `row` 依次放置 `console.mixer` 和 `console.inspector`，间距为 8 px。调音台设置 `grow: 1`，检查器设置 `presentation: "rightDock"`、`shrink: 0` 并使用自动宽度。按工具栏、标签行、调音台、检查器的顺序分配 `focusOrder`。只读标题跳过键盘焦点。

`rightDock` 将通道检查器固定在右侧，自动宽度取可用宽度的 31.9%，限制在 340–456 px。收起时仅保留 36 px 的展开入口。布局为抽屉预留空间后，若剩余宽度小于 700 px，检查器暂时收起，抽屉关闭后恢复。浮层选择器覆盖内容区，调音台和检查器保留原有宽度。声道数变化时，通道条在固定的 Master 左侧横向滚动。完整示例见 `layouts/studio.json` 与 `layouts/immersive.json`。

检查器的 Channel 页按信号顺序排列 Pre、Inserts 和 EQ，各模块独立折叠。点击插件名可调整前四个可自动化的控制参数。Rack 页允许同时展开多个插件，列表可单独滚动。插件参数、编辑器实例和焦点由应用管理。

既有布局可继续在 `column` 中使用 `autoDock`。通道数较少且空间充足时检查器停靠在左侧，其余情况位于底部。省略 `presentation` 可保留皮肤定义的排列。

Source 页在播放控制区上方显示可用音轨和解码方式。存在多条可播放音轨时，音轨按钮使用 `strip.action`，菜单列出轨名、语言、编码和声道数。单条音轨显示封面、标题和只读的 `strip.peak` 格式摘要。带对象的音轨可选择解码方式。Auto 优先解码对象，Objects 要求当前音轨提供对象场景，Channels 使用声道混音。三个按钮使用 `strip.action`，`state.selected` 标记选定的模式，`strip.peak` 显示实际解码状态。键盘焦点依次经过音轨、解码方式和播放控制。

Playback mode 默认展开，展开按钮使用 `view.icon`，文字回退使用 `strip.route`。视频 Sync 独立控制画面同步设置。收起控件时保留状态和旁路操作。播放控制区复用 `strip.surface`、`strip.name`、`strip.gain`、`strip.peak`、`strip.route` 和 `strip.action`。Vinyl 提供转速、锁速和音高微调，Tape 提供带速微调。两组参数独立保存，每次只启用一组。锁速时使用选定的转速，解锁后恢复先前的微调值。旁路时实际播放倍率回到 1×。设备图示和倍率为只读信息。

Input 页在对象解码时按 Channels、Bed、Objects 的顺序显示三个带数量的 `strip.action` 按钮。普通声道播放只显示声道表。切换视图只改变电平表的显示内容。Channels 显示混音前的源声道，Bed 显示固定扬声器信号，Objects 显示带源坐标和峰值的动态对象列表。应用根据当前帧提供的独立信号启用 Bed 和 Objects。每路电平表复用 `strip.surface`、`strip.name`、`strip.meter` 和 `strip.gain`，峰值单位为 dBFS。表头和读数均跳过键盘焦点。

通道条依次处理前级增益与极性、插入效果、均衡器和推子。总览中的 Inserts 和 Sends 独立排列，列表末尾各有一个添加槽。两者各自最多显示三行，超出时在对应区域内纵向滚动。Inserts 可显示插件名称或紧凑图标，图标模式按行计算可见高度。每个通道最多支持八条发送，达到上限后隐藏发送添加槽。每条发送的 Pre／Post 按钮只切换这条发送的取样点。通道间按各机架的最大可见高度对齐，峰值（dBFS）与增益（dB）并排显示在推子下方。

通过 `View` 选择通道条显示的行、插入槽表示方式和通道宽度。右侧 `Channel` 编辑单个通道，`Rack` 可展开多个插件。Sends 行直接提供目标、Pre/Post 和电平控制。双击 Studio 的插入槽可打开浮动编辑器，Effects 页由 `effects.channelSelect` 选择通道，`effects.chain` 停靠插件编辑器。扬声器延时、房间 EQ 与声学校准由 Settings 的 `output.calibration` 编辑。

| 所属组件 | 样式槽 | 渲染目标 |
|---|---|---|
| `console.mixer` | `strip.surface`、`master.surface` | `surface` |
| | `strip.name`、`strip.gain`、`strip.peak` | `label` |
| | `strip.fader`、`strip.meter` | `linearSlider`、`progressBar` |
| | `strip.vu`（可选） | `progressBar` |
| | `strip.mute`、`strip.solo` | `toggleButton` |
| | `strip.action`、`strip.route`、`strip.insertSlot`、`strip.sendSlot` | `textButton` |
| | `master.vu`、`master.levels`、`master.surround` | `outputStage` |
| | `master.map`、`master.groups` | `textButton` |
| | `view.tab`、`master.speakers`、`master.objects`、`master.combined` | `textButton` |
| | `master.resetView` | `textButton` |
| `console.inspector` | `inspector.surface`、`inspector.plot` | `surface` |
| | `inspector.knob`、`inspector.field` | `rotarySlider`、`textEditor` |
| | `inspector.button`、`inspector.label` | `textButton`、`label` |

在组件索引的 `slots` 中为上述子控件选择样式。生成的 `component-index.schema.json` 通过 `x-slotTargetsByComponent` 提供逐组件的槽位名称和目标类型，供编辑器补全样式引用。推子和竖向电平条的 `value.normalized` 共用 −60 至 +6 dB 的刻度，−12 dB 位于行程中点。推帽的交互区域高 34 px，轨道上下各留 17 px。皮肤可在交互区域内居中绘制更薄的推帽。电平表的边界与推帽中心的行程一致。`progressBar.consoleLed` 按 −6 和 0 dBFS 区分正常、警示和过载，应用绘制分段线、保持峰值和削波提示。输入和 EQ 旋钮的精确数值通过可编辑字段输入，曲线和控制点由应用根据八段均衡参数生成。Foundation 提供 `colors.console.glass`、`grid`、`ink`、`ledWell`、`ledNominal`、`ledUpper`、`ledWarn`、`ledClip`、`ledHold` 及 `eqLowShelf`、`eqPeak1`、`eqPeak2`、`eqPeak3`、`eqPeak4`、`eqPeak5`、`eqPeak6`、`eqHighShelf`；浅色面板通过 `eqLightLowShelf`、`eqLightPeak1`、`eqLightPeak2`、`eqLightPeak3`、`eqLightPeak4`、`eqLightPeak5`、`eqLightPeak6`、`eqLightHighShelf` 调整各频段的对比度，旋钮指针和刻度使用 `dialPointer` 和 `dialTick`。这些颜色名称共用 `colors.console.` 前缀。既有皮肤可继续绑定 `output.mixer`、`output.stage` 与 `output.calibration`。

在 Mixer 的 **VU** 模式下，再次打开电平表菜单（`output.mode`），可统一设置通道条、总线和 Master 的取样位置。Pre-FX 位于前级之后、插入效果之前，Pre-Fader 位于 EQ 之后、推子之前，默认 Post-Fader 包含推子增益与静音。竖向电平条始终使用推子后的样本峰值。每个多声道总线显示各路 VU 读数的最大值。立体声 Master 并排显示 L、R 两个表盘，环绕声 Master 用 MAX 显示各输出中最大的 VU 读数，分声道电平条仍然独立。同一菜单的 **0 VU reference** 用于统一校准全部表盘。三档设置仅影响指针偏转。

可选槽 `strip.vu` 从 0.14.0 起提供，每个表盘调用一次。`strip.part` 为 `vu`，`value.display` 为 `VU`、`L`、`R` 或 `MAX`。`value.normalized` 为相对 +3 VU 满偏的线性幅度，静音为 0，0 VU 约为 0.708，+3 VU 及以上为 1。省略该槽时通道条使用当前皮肤的字体、刻度、指针和过载配色绘制表盘。完整示例使用 `progressBar.exampleVu`。

绑定 `master.levels` 后，Mixer 在通道区宽度至少 370 px、高度至少 460 px 时显示对齐的通道行，Master 推子旁按输出声道绘制竖向电平条。每条复用 `strip.meter` 与推子刻度。单声道和双声道的条宽为 10 px，中心距 14 px，下方标注声道名。多声道布局按实际声道数分配宽度，最多显示 16 路。Peak 和 Loudness 模式显示样本峰值。TP/RMS 模式用正弦校准 RMS 驱动条身，短横线标记真峰值。

`master.levels` 使用 `outputStage` 渲染器。内置样式 `outputStage.consoleLevels` 在单声道和双声道电平条上方显示 VU 参考电平指示和过载提示。条身上下各留 17 px。Loudness 模式在 Master 的 Sends 行横向显示 M、S、I 响度，紧凑布局在电平条左侧纵向显示。皮肤可根据 `bounds.height` 区分紧凑读数区和纵向叠加层。省略该槽时，单声道和双声道 Master 使用 `master.vu` 横向表盘。

多声道 Master（0.14.0 起）可绑定 `master.surround`。在 Master 菜单选择 **Speaker map** 或 **Grouped speaker levels** 可在 Master 内查看扬声器分布或分组电平，选择 **Channel levels** 恢复。表头提供 `master.map` 和 `master.groups` 两个互斥按钮，`state.selected` 表示当前视图。两者使用 `strip.action` 作为样式回退。切换输出布局和工作区时保留当前窗口的选择。

默认皮肤通过 `metrics.console.panelRadius`（7）和 `metrics.console.panelGap`（8）统一面板圆角和间距。`view.consoleMixing` 控制混音专用操作。切换信号链阶段时，布局和监听选择器保留位置。

Studio B 的四个标签按 **Source / Input / Spatial / Mixer** 排列。标签按可用宽度分配空间。`text.primary` 为应用提供的名称，`state.selected` 标记当前视图。Source 选择音轨、解码方式和播放速度，Input 展示混音前的源电平，Spatial 展开声场和参数，Mixer 提供轨道与 Master。Source 和 Input 使用完整面板宽度，只有 Mixer 为 Master 通道条预留空间。混音专用工具行可设置 `"visibleWhen": "view.consoleMixing"`。`console.inspector` 随 Mixer 一起显示。

Spatial 的可选样式见[声场与检查器](SPATIAL.md)。省略时沿用调音台配色。侧栏标题使用 `strip.name`，分组标题和旋钮说明使用 `inspector.label`。场景标签沿用 `master.speakers` 的字体，角度和峰值读数分别使用 `strip.gain` 和 `strip.peak`。侧栏的模式选择使用 `master.speakers`，操作按钮使用 `strip.action`。

播放对象音频时，Spatial 的三个观察模式显示在声场上方。Scene、Monitor、Placement 复用 `view.tab`，回退样式为 `master.speakers`。侧栏开关使用紧凑图标按钮，回退样式为 `strip.action`。

| 样式槽 | 快捷键 | 功能 |
|---|---|---|
| `master.speakers` | 1 | Speakers，显示扬声器与输出电平 |
| `master.objects` | 2 | Objects，按播放时间显示动态对象位置 |
| `master.combined` | 3 | Combined，叠加扬声器、电平和动态对象 |
| `strip.action` | 4 | 收起或恢复右侧参数栏，声场在工作区内自动缩放 |
| `master.objects` | 5 | 查看对象列表和逐对象编辑 |
| `view.tab` | 6 | Physical speakers 分配声卡端口与房间摆位，Virtual speakers 设置耳机模拟音箱和声道分配 |
| `view.tab` | 7 | Monitor，打开监听设置 |
| `master.resetView` | Home | 复位视角 |

Upmixer 根据源与目标声道显示相应旋钮，复用 `inspector.knob`、`inspector.field` 和 `inspector.label`。Master mix 折叠时保留电平入口。

在场景中拖动或按方向键旋转视角，滚轮缩放，双击复位。Esc 先恢复收起的参数栏，再退出对象或扬声器编辑，最后返回上一次选中的视图。位置、轨迹和播放时间由应用提供，皮肤负责按钮样式。视图切换与视角调整只影响显示。旧版 `master.expand` 和 `master.closeView` 仅保留解析兼容性。

effects.chain 内部动态槽使用固定 style slots：

- slot.surface
- slot.name
- slot.bypass
- slot.editor：在独立窗口中显示插件编辑器。
- slot.expand：展开或收起内嵌插件编辑器，kind 为 textButton；可绑定 `slot.expanded`。该槽位可选，旧布局继续支持双击槽位展开。
- slot.remove
- slot.dragIndicator

皮肤不能直接实例化、删除或重排动态槽；这些行为仍由 effects.chain 组件处理。

应用 0.4.0 增加可选 `slot.scope`（textButton）绘制槽，显示并编辑该效果器作用范围。空声道集合表示完整输出总线，显式单声道或声道对按扬声器身份保存；未选声道透传。插件不支持所选总线或切换后扬声器缺失时，变更失败并保留原处理链。

等响度试听复用全链旁路。原声与效果路径使用相同的插件延迟对齐，两条路径同步测量至少 3 秒有效音频后，仅衰减较响的一条路径，随后固定补偿。暂停保留尾音与已匹配结果；跳转、换曲、修改效果或均衡设置后重新测量。测量中断或静音会保留未匹配状态。测量取自均衡增益之后、试听补偿之前的原声与效果信号，并应用相同的输出 Mixer 声道增益、Mute/Solo 与校准 Trim 权重，并排除断开的输出路由。修改输出 Mixer 或校准 Trim 会重新测量。皮肤可将 `effects.compare.original`、`effects.compare.processed` 作为一组选择控件，替代同一布局中的 `effects.bypassAll`。

新增控件为 Skin API 1 的可选组件，使用它们的皮肤包须声明 `minAppVersion: "0.11.0"`。按钮最小命中区域为 28 × 28，建议高度 32；推荐键盘顺序为 Original、Effects、Match loudness、Re-measure。状态标签使用独立的一行，保持测量状态变化时布局稳定。

### 10.7 输出显示

| ID | 类型 | 必需位置 | 行为或数据 |
|---|---|---|---|
| output.stage | outputStage | 可选 | 当前多声道电平、响度和扬声器标签 |
| output.mixer | channelMixer | 可选 | 逐声道增益、静音、独奏、峰值与 Channel Strip 详情入口 |
| output.calibration | outputCalibration | Settings 可选 | 逐扬声器增益、延时、极性、参数均衡与测试信号 |
| output.mode | comboBox | 可选 | 选择 Peak、True Peak + RMS、VU、Loudness 或 Mixer。VU 模式下提供取样位置和参考电平设置 |
| output.vuReference | linearSlider | 可选 | 0.13.0 起，三档 VU 参考拨杆；`linearVertical` 呈现，最小 36 × 100，建议 36 × 140；支持点击、拖动、键盘与辅助功能调整 |
| output.reset | textButton | 可选 | 仪表模式下开始新测量；Mixer 模式下重置所有声道增益、静音和独奏；Settings 校准卡片内停止测试并重置校准；0.4.0 起，校准行为自 0.9.0 起 |

outputStage 提供：

- text.primary：当前曲目标题；没有曲目时为空。
- text.secondary：当前 CoreAudio 输出设备名称。
- `output.formatText` 提供设备实际采样率和输出布局，例如 `48 kHz · Stereo`。空间渲染生效时追加处理方式，例如 `48 kHz · Stereo · 7.1.4 HRTF` 中的 7.1.4 表示虚拟扬声器布局。设备不可用时返回空字符串。使用该字段需要 `minAppVersion` 至少为 `0.14.0`，版本不足报告 `COMPAT005`。
- meter.channelCount。
- meter.channels[n].index。
- meter.channels[n].label。
- meter.channels[n].peak：线性采样峰值，0 为静音，1 为 0 dBFS；超出满刻度时可大于 1。
- meter.channels[n].peakDb：同一采样峰值的 dBFS 值（20 × log10(peak)），显示下限为 -60；大于 0 的读数保留。
- meter.channels[n].isLfe。
- `output.layout` 对应 Master 的混音布局。使用耳机监听时，混音布局仍可为 9.1.6，`output.formatText` 中的设备布局为 Stereo。可用值包括 `mono`、`dual-mono`、`stereo`、`2.1`、`3.0`、`quad`、`5.0`、`5.1`、`6.1`、`7.0`、`7.1`、`5.1.2`、`5.1.4`、`7.1.2`、`7.1.4`、`7.1.6`、`9.1.4`、`9.1.6`。
  - `mono` 对应一个混音声道；`dual-mono` 对应 L/R 两个声道，并在效果链后合成同一单声道节目信号。扬声器增益、校准和物理路由在合成后应用。
- meter.channels[n].rmsSineDb：以满幅正弦为 0 dBFS 的 RMS，数值相当于数学 RMS 乘以 √2 后取 dB；静音与量程下限为 -60 dB。repeat 使用 `item.rmsSineDb`。
- meter.channels[n].rmsDb / truePeakDb：RMS / True Peak 电平，显示下限 -60 dB，保留正值。repeat 对应 `item.rmsDb` / `item.truePeakDb`。
- meter.mode：`peak`、`rms` 或 `loudness`。
- `meter.view` 为 `standard`、`spatial` 或 `grouped`。后两项对应多声道 Master 的空间图和分组表。响度模式下这两个视图的 `contentBounds` 在底部预留 14 个逻辑像素，供显示 M、S、I 读数。
- `meter.channels` 的每个重复项通过 `item.mapX`、`item.mapY` 获取空间图坐标。两者范围均为 0 到 1，原点在左前方，横轴向右，纵轴向后。`item.mapZ` 为高度层坐标，地面声道和 LFE 取 0，高度声道取 1。内置表头将三维坐标投影为斜俯视图。坐标表示相对位置，实际扬声器距离和角度由监听环境决定。
- `meter.bankRows` 表示总排数。第一排按前方、宽、侧环绕、后环绕排列地面声道。有高度声道时增加第二排，按前、中、后排列。LFE 放在最后一排末尾。重复项的 `item.bankRow`、`item.bankIndex` 表示从 0 开始的排号和排内序号，`item.bankCount` 是本排声道数。比如 9.1.6 的两排分别有 9 和 7 个位置。两种视图都保留原始声道索引 `item.index`。
- 这些空间图和分组表字段要求 `minAppVersion` 至少为 `0.14.0`，版本不足报告 `COMPAT005`。
- `meter.vuReferenceDb` 从 0.13.0 起提供 0 VU 的正弦参考电平，选项为 -18、-12、-6 dBFS，默认 -18。切换参考档位只改变 VU 表的显示比例。
- `meter.channels[n].vuDb` 与 `item.vuDb` 表示独立 VU 检波器输出的正弦等效电平，单位为 dBFS，显示下限为 -60 dBFS。分贝刻度表使用 `item.vuDb - meter.vuReferenceDb`。例如 -12 dBFS 的稳态正弦在 -12 档指向 0 VU，在 -18 档对应 +6 VU。
- `meter.channels[n].vuRatio` 与 `item.vuRatio` 表示检波器输出相对于当前参考电平的线性幅度比。静音为 0，0 VU 为 1，+3 VU 约为 1.413。线性偏转的表盘可直接用此值计算指针角度。应用在整流前插值，再用二阶低通模拟表针运动，目标为 300 ms 到达稳态偏转的 99%，过冲约 1.25%。
- meter.available：后台是否已经发布测量结果。
- meter.interrupted：是否因测量队列丢帧重新开始本次测量，应用 0.5.0 起。
- meter.status：测量等待、中断或测量位置的显示文字。
- meter.momentary / shortTerm / integrated：LUFS 数值；无有效结果时表达式值为 -100。
- meter.momentaryText / shortTermText / integratedText：一位小数的 LUFS 字符串，无有效结果时为 `--`。
- meter.truePeakText：本次测量所有输出声道中的最大 dBTP，无有效结果时为 `--`。

基础测量字段、16 声道上限及模式控件要求 `minAppVersion: "0.4.0"`。`rmsSineDb` 要求 `minAppVersion: "0.10.0"`。`vuDb` 和 `vuRatio` 要求 `minAppVersion: "0.14.0"`，版本不足报告 `COMPAT005`。

`output.vuReference` 与 `meter.vuReferenceDb` 要求 `minAppVersion: "0.13.0"`，版本不足报告 `COMPAT005`。默认皮肤从 Tape Machine 的 Artwork 菜单进入 0 VU 子菜单，选择 -18、-12、-6 dBFS。皮肤也可绑定三档拨杆，上、中、下与这三个值依次对应。控件范围为 0–2、步长 1：值 2 在上方，值 1 居中，值 0 在下方；renderer 的 `value.normalized` 分别为 1、0.5、0。`value.display` 提供完整的 `0 VU = … dBFS` 辅助说明，方向键逐档调整。`linearSlider.controlStyle.trackBounds` 定义与三档标记一致的鼠标定位区。完整第三方示例提供该拨杆及使用参考电平的 VU renderer。既有峰值柱、dBFS 刻度与音频路由保持原定义。

`meter.channels` 的 repeat 模板以 `item.peak`、`item.peakDb`、`item.label` 和 `item.isLfe` 访问当前声道。计量点位于效果处理和主推子之后、监听音量和扬声器校准之前。实时采样峰值与真峰值按音频时间以 20 dB/s 回落，`meter.truePeakText` 保留本次测量的最大真峰值。RMS 使用 300 ms 矩形滑窗。响度采用 K 加权，Momentary 和 Short-term 分别使用 400 ms 和 3 s 滑窗，Integrated 采用门限统计。LFE 不计入 LUFS，但保留独立峰值、RMS 与 True Peak。测量在后台工作线程进行，界面模式或 A/B 切换不重置测量。 内置 True Peak + RMS 视图以 `rmsSineDb` 绘制实心柱，以 `truePeakDb` 绘制峰值线；`rmsDb` 保持数学 RMS 定义。状态行显示已累计的测量时长。Reset 清零 Moonwake 的响度与峰值历史，第三方插件通过自己的 Reset / Hold 控制统计周期。宿主在每个音频块起点向插件传递播放状态、秒数和以当前设备采样率计的采样位置，暂停时位置保持，定位后下一块更新。使用 `clamp((item.peakDb + 60) / 60, 0, 1)` 可将 -60 至 0 dBFS 映射为等距 dB 刻度的柱高；静音与低于量程的读数落在柱底。

`output.mixer` 使用 `channelMixer` target，要求应用 `0.5.0` 或更高；`channelMap` 用于设备声道映射，旧 channelMap 组件只读，routing 组件可编辑。Mixer 最小尺寸为 180 × 100，建议至少 300 × 240。它与 `output.stage` 可放在同一个 stack 内，应用根据 `output.mode` 切换可见性，布局尺寸保持不变。Mixer 按实际扬声器顺序显示可滚动行，按行依次遍历 gain、mute、solo；焦点顺序由宿主提供。各行的 slots：

应用 `0.10.0` 起，`channelMixer.controlStyle` 可声明 `minItemWidth` 和 `itemGap`，使声道按扬声器顺序从左至右、从上至下排列为网格。列数由可用宽度、最小单元宽度和列间距决定，垂直间距使用 `rowLayout.rowGap`。省略 `controlStyle` 时沿用 `target.default` 的设置，默认 renderer 也省略时保持单列。`rowLayout` 的宽度和断点作用于单个声道单元，绘制与原生 gain、mute、solo 使用相同矩形。最窄单元须满足交互控件的目录尺寸。内容超出高度时纵向滚动，键盘焦点自动带入可见区。音频总线、路由和焦点保留原有扬声器顺序。错误沿用 `SCHEMA004`（controlStyle 必需字段缺失）、`RENDER004`（范围或几何无效）、`RENDER005` / `RENDER006`（context / token 类型错误）。

应用 `0.14.0` 起，`channelMixer` 支持 `row.meter`、`row.editStrip`、`panel.heading`、`panel.strip` 和 `panel.closeStrip`。组件索引、`rowLayout.slots` 或行布局断点中声明这些槽位时，`minAppVersion` 至少为 `0.14.0`。为 `row.editStrip` 提供位置和尺寸后，Mixer 呈现单排竖直通道条。每条按扬声器顺序排列，宽度与间隔由 `minItemWidth` 和 `itemGap` 控制。超出窗口宽度时横向滚动，焦点进入时带入可见区。完整第三方示例同时提供通道条和兼容排列。

- `row.surface` → surface：行分割线与背景。
- `row.source` → label：L、R、C、LFE 等扬声器简称。
- `row.destination` → label：声道增益的 dB 文本。
- `row.peak` → label：输出端测得的 dBFS 峰值。
- `row.gain` → linearSlider：`value.normalized` 为 -60 至 +6 dB 的位置，最低位置为静音；双击恢复 0 dB。
- `row.mute` / `row.solo` → toggleButton，`state.selected` 表示是否启用。`text.primary` 分别为 M / S，应用提供完整可访问性名称和提示。
- `row.meter` → progressBar，`value.normalized` 对应 −60 到 0 dBFS 的实际输出样本峰值，`value.display` 提供原始读数文本。该槽位无焦点。
- `row.editStrip` → textButton，打开本声道的 Channel Strip。焦点按 gain、mute、solo、editStrip 移动。
- `panel.heading` → label，绘制通道详情标题。
- `panel.strip` → outputCalibration，`panel.closeStrip` → textButton。两者通过组件索引绑定样式，宿主负责详情区域的尺寸和位置。宽布局把详情放在声道条旁边，窄布局用同一区域放大详情。

实时输入通过 `settings.audio.input` 选择，`settings.audio.inputToggle` 与播放键控制启停。切回曲库恢复原歌曲、进度和播放意图。来源选择仅存在于当前会话，启动应用保持曲库模式。实时输入期间本地上一首、下一首、定位和文件歌词操作停用；`transport.time` 显示 Live input，split 呈现的 `elapsed` 为 Live、`total` 为空。输入控件为可选扩展，既有皮肤保持兼容。输入选择器沿用 comboBox 的标准 context 与 60 × 28 最小尺寸；启停按钮沿用 textButton 的标准 context 与 28px 最小高度；标签最小高度 16px。焦点顺序为来源、启停、输出设备。

每声道设置以扬声器身份持久化。Solo 可多选，Mute 优先于 Solo，未出现在当前布局内的 Solo 不参与当前总线选择。增益位于效果链后、主音量与仪表前，使用 20 ms 平滑。只读 `settings.audio.channelMap` 保留旧皮肤接口；可编辑端口使用 `settings.audio.routing`。

### 10.7.1 听音方案与效果链预设

`listeningPreset.select`（comboBox）和 `listeningPreset.actions`（textButton）提供听音方案入口，建议放在 Studio 主区工具行和 Settings Audio 区域的独立行。`effects.preset.select` / `effects.preset.actions` 在 Studio 的内嵌 Effects 卡片和 Effects 页面标题下组成预设行。两组控件均自应用 0.9.0 起提供，Skin API 保持为 1；使用新组件的包须声明 `minAppVersion: "0.9.0"`。

选择器展示已保存名称，未保存时显示占位文本，当前内容有变更时显示 modified。应用方案或效果链期间控件禁用，成功后再显示确认生效的预设。操作菜单包含 Save as、Update current、Revert to saved、Rename、Duplicate、Delete、Import 和 Export；需要现有记录的操作在空集合或没有选择时禁用；Revert to saved 仅当前已有预设且内容有变更时可用，成功应用后恢复保存值。名称输入复用 selector 的可编辑 ComboBox，Return 提交，Escape 取消；空名称或保存失败保留草稿，Actions 提供保存重试、继续编辑和取消。菜单与编辑器继承所在页面的 popupMenu 和 comboBox renderer。

两组选择器遵循 comboBox 的 60 × 28 最小尺寸，操作按钮遵循 textButton 的 28 × 28 最小尺寸；建议一行高 36，按钮宽 92。焦点顺序为选择器、操作按钮，再进入同一面板的其余控件。`state.enabled`、`state.focused`、`state.hover`、`state.pressed` 及 comboBox 的 `combo.hasSelection` / `combo.popupOpen` 沿用既有含义；皮肤不决定预设的持久化或应用行为。

### 10.8 Settings

| ID | 类型 | Settings 必需 | 行为或数据 |
|---|---|---|---|
| settings.title | label | 否 | 设置标题 |
| settings.appearance.collectionLayoutLabel | label | 否 | 曲库布局标题，最小 110 × 16，0.14.0 起 |
| settings.appearance.collectionLayout | comboBox | 否 | Large cover 或 Compact，最小 128 × 28，焦点顺序位于主题色之后，0.14.0 起 |
| settings.appearance.modeLabel | label | 否 | 面板外观字段标签；0.12.0 起 |
| settings.appearance.mode | comboBox | 否 | Silver、Graphite 或跟随系统；外观独立于工作区和播放状态，0.12.0 起 |
| settings.close | textButton | 否 | 关闭 Settings，恢复打开前的页面和工作区 |
| settings.audio.heading | label | 否 | Audio / Core Audio 分区标题 |
| settings.audio.inputLabel | label | 否 | 音频来源字段标签；0.12.0 起 |
| settings.audio.input | comboBox | 否 | 选择曲库、系统音频或可用输入设备；选择后等待播放命令启动；0.12.0 起 |
| settings.audio.inputToggle | textButton | 否 | 启停实时输入，沿用当前效果链与输出；0.12.0 起 |
| settings.audio.inputStatus | label | 否 | 输入格式、就绪状态或捕获错误；0.12.0 起 |
| settings.audio.deviceLabel | label | 否 | 输出设备字段标签；0.12.0 起 |
| settings.audio.sampleRateLabel | label | 否 | 采样率字段标签；0.12.0 起 |
| settings.audio.bufferSizeLabel | label | 否 | 缓冲区字段标签；0.12.0 起 |
| settings.audio.channelLayoutLabel | label | 否 | 扬声器布局字段标签；0.12.0 起 |
| settings.calibration.title | label | 否 | Channel Strip 卡片标题；0.9.0 起 |
| output.calibration | outputCalibration | 否 | Channel Strip 与逐声道测试表单 |
| output.reset | textButton | 否 | 停止测试并重置所有扬声器校准；0.9.0 起 |
| settings.loudness.heading | label | 否 | 响度设置标题；0.11.0 起 |
| settings.loudness.modeLabel | label | 否 | 响度均衡模式标签；0.11.0 起 |
| settings.loudness.mode | comboBox | 否 | 关闭、按曲目、按专辑；0.11.0 起 |
| settings.loudness.targetLabel | label | 否 | 目标响度标签；0.11.0 起 |
| settings.loudness.target | comboBox | 否 | 目标 LUFS；0.11.0 起 |
| settings.loudness.preventClipping | toggleButton | 否 | 按源峰值限制均衡增益；0.11.0 起 |
| settings.loudness.analyze | textButton | 否 | 后台分析曲库的曲目与专辑响度；0.11.0 起 |
| settings.loudness.cancel | textButton | 否 | 取消剩余分析并保留已完成结果；0.11.0 起 |
| settings.loudness.status | label | 否 | 已有数据数量、分析进度和错误摘要；0.11.0 起 |
| settings.audio.device | comboBox | 是 | 选择 CoreAudio 输出设备 |
| settings.audio.deviceConfiguration | textButton | 否 | 打开输出选项，含设备配置、设备预设、高质量重采样及平台支持的独占输出。0.6.1 起 |
| settings.audio.sampleRate | comboBox | 处理播放与实时输入 | 选择系统采样率、固定采样率或匹配音源。系统播放时可隐藏 |
| settings.audio.bufferSize | comboBox | 处理播放与实时输入 | 选择缓冲区；系统播放时可隐藏 |
| settings.audio.channelLayout | comboBox | 处理播放与实时输入 | 选择受支持的扬声器布局，受实际设备输出能力约束；系统播放时可隐藏 |
| settings.audio.channelMap | channelMap | 否 | 只读查看逻辑声道到当前设备实际启用端口的映射；优先使用设备端口名，缺失时显示物理编号 Output N；端口不可在皮肤内重排 |
| settings.audio.routing | channelMap | 否 | 为每个监听声道选择物理输出或 Disconnected，耳机监听时只显示 L 和 R，通过各行的原生 ComboBox 选择；0.6.1 起 |
| settings.plugins.isolation | toggleButton | 否 | macOS 插件独立宿主，0.14.0 起，最小 148 × 28。默认关闭，切换后新加载和恢复的实例使用所选模式 |
| settings.plugins.formats | label | 否 | 插件分区标题 |
| settings.plugins.reconfigurationTransitionLabel | label | 否 | 插件重配置期间的音频过渡设置标签，0.13.0 起 |
| settings.plugins.reconfigurationTransition | comboBox | 否 | 宿主协调 VST3 重配置期间淡出至静音或暂时播放全效果链前的原声，0.13.0 起 |
| settings.plugins.enableVst3 | toggleButton | 否 | 启用 VST3 扫描和新增插件，0.6.0 起 |
| settings.plugins.enableAu | toggleButton | 否 | 启用 Audio Unit 扫描和新增插件，0.6.0 起 |
| settings.plugins.filter | textEditor | 否 | 搜索插件清单，0.6.0 起 |
| settings.plugins.typeFilter | comboBox | 否 | 按插件上报类型筛选，0.6.0 起 |
| settings.plugins.manufacturerFilter | comboBox | 否 | 按厂商筛选，0.6.0 起 |
| settings.plugins.formatFilter | comboBox | 否 | 按 AU/VST3 格式筛选，0.6.0 起 |
| settings.plugins.knownList | pluginList | 否 | 已发现插件 |
| settings.plugins.scanAll | textButton | 是 | 扫描选定格式的默认位置及已保存的 VST3 目录 |
| settings.plugins.scanFolder | textButton | 是 | 添加并保存额外 VST3 文件夹，由 Scan 开始扫描 |
| settings.plugins.cancel | textButton | 是 | 取消扫描 |
| settings.plugins.progress | progressBar | 是 | 扫描进度 |
| settings.plugins.scanScope | comboBox | 否 | 本次扫描范围：已启用格式、仅 VST3、仅 AU；0.6.1 起 |
| settings.plugins.defaultLocations | label | 否 | 默认扫描位置摘要，tooltip 显示完整路径；0.6.1 起 |
| settings.plugins.customDirectories | comboBox | 否 | 已保存的自定义 VST3 目录；0.6.1 起 |
| settings.plugins.removeDirectory | textButton | 否 | 移除所选扫描目录，保留已知插件与已加载实例；0.6.1 起 |
| settings.skins.heading | label | 否 | Appearance / Skins 分区标题 |
| settings.skins.library | skinList | 是 | 已安装与内置皮肤 |
| settings.skins.import | textButton | 是 | 导入 .moonwake-skin |
| settings.skins.remove | textButton | 否 | 删除选中第三方皮肤 |
| settings.skins.preview | textButton | 否 | 预览选中皮肤 |
| settings.skins.apply | textButton | 是 | 应用预览皮肤 |
| settings.skins.cancelPreview | textButton | 是 | 恢复预览前皮肤；未预览时 disabled |
| settings.skins.actions | textButton | 否 | 0.13.0，所选皮肤的开发目录和移除版本菜单，图标 more；失败时提供原操作重试、复制诊断与关闭；独立 remove 控件可见时，菜单保留开发目录操作；省略 remove 时提供移除版本入口 |
| settings.skins.error | label | 否 | 0.13.0，Skin operation error，最小 100×24；位于操作行后，显示故障摘要，tooltip 与可访问性描述提供完整诊断 |
| settings.skins.reload | textButton | 否 | 开发目录 Reload |

音频字段标签由应用提供文字，使用 label 的只读 context 与最小尺寸，顺序跟随对应字段；标签本身不参与键盘焦点。四个标签均为可选组件，已有皮肤保持原有布局。

`settings.plugins.reconfigurationTransition` 是全局音频偏好，默认 `Fade to silence`，另一选项为 `Play unprocessed audio`。此设置用于宿主协调的 VST3 声道或处理模式重配置，分别淡出至静音或暂时播放全效果链前的原声，准备完成后恢复效果。选择值持久保存，应用于下一次重配置；当前批次保持开始时的模式。扫描期间也可修改。应用拥有选项、选择行为、可访问性名称和 tooltip，皮肤复用标准 comboBox 的状态、文字及 `combo.hasSelection` / `combo.popupOpen` context。建议将此行放在格式开关后，标签最小高度 16、建议宽 160；下拉框沿用最小 60 × 28、建议 260 × 32。焦点顺序为格式开关、此下拉框、后续插件操作，标签为只读信息。两个组件均为 0.13.0 起的可选组件。

`settings.audio.routing` 的目标是当前设备的真实物理端口；输出布局决定逻辑扬声器顺序，效果链和 Mixer 保持该逻辑顺序。端口一对一分配，也可断开；其他声道已占用的端口不可重复选择。设置按设备身份和逻辑布局持久化，设备能力变化导致已保存路由不可用时，将输出断开并显示诊断，保留原配置以供设备恢复；没有保存路由的设备采用默认顺序。组件使用 channelMap 的行 slots。`row.output` 为 comboBox 槽位，使用标准 comboBox context（不提供 channel.*），几何由 rowLayout 决定，未声明时沿用 `row.destination` 的矩形；style 未映射时使用 comboBox.default。各行按扬声器顺序遍历，组件需声明正数且唯一的 focusOrder，内置布局将其安排在声卡格式选项之后；推荐最小尺寸为 180×100。焦点反馈由各行 ComboBox 提供，容器无需重复绘制焦点；交互 slot 的可见焦点仍由编译器校验。下拉菜单使用所在 layout 的 popupMenu renderer。旧 `settings.audio.channelMap` 继续提供只读投影。

`transport.repeatCycle` 最小尺寸为 28×28，使用 textButton 的 state.selected 表示循环开启，icon.repeatOne 表示单曲循环。应用提供状态名称与 tooltip；皮肤负责图形、尺寸及位置，推荐 focusOrder 为 235。一个布局选择 repeat 或 repeatCycle 即可。内置布局将 Shuffle、Previous、Play/Pause、Next、Repeat 放在同一播放控制组。

Studio 可将 `effects.chain` 和插件添加控件与 Mixer 放在同一个工作区。Effects 入口提供独立的效果链编辑页。`effects.scope` 决定下一次插入的处理范围，旧布局省略该控件时新增效果使用全逻辑总线。`slot.scope` 决定单个现有效果的范围。All channels 对应逻辑混音总线，物理端口由设备路由单独管理。

插件筛选维度采用交集；文字搜索按空白拆分，所有词均需命中名称、厂商、类型或格式。类型来自插件元数据，VST3 的 `Fx` 显示为 `Effect`；缺失类型显示 `Uncategorised`，缺失厂商显示 `Unknown manufacturer`。Effects 只提供已启用格式的非乐器插件；Settings 保留全部已扫描记录，关闭格式的条目通过 `plugin.enabled: false` 和 `state.enabled: false` 交给皮肤绘制。

格式开关使用 `state.selected` 显示当前偏好，扫描期间 disabled；开关关闭后不再扫描该格式，也不能新增该格式的插件。偏好随会话保存，旧会话默认启用 AU 和 VST3。已加载效果继续处理音频，已保存效果链恢复时仍允许载入原有实例。显示格式筛选只影响列表，本次扫描范围不会修改格式启用偏好。关闭两种格式后扫描入口 disabled；目录管理在空闲时仍可使用，扫描期间禁用。AU 从系统注册表发现，自定义目录只用于 VST3。取消扫描保留已有记录与本次已完成的有效结果。筛选组件采用标准 comboBox/textEditor 的最小尺寸和焦点行为；内置 Effects 筛选焦点顺序为搜索、类型、厂商、格式、插件目录，Settings 为格式开关、筛选、清单和扫描动作。旧布局缺少 scanScope 时，本次扫描使用已启用格式，隐藏的单格式选择不会限制扫描。皮肤预览保留可见筛选控件的值，进入缺少相应控件的旧布局时清除不可操作的条件。

内置可选皮肤为 Moonwake Listening Room（`builtin.default`）。第三方皮肤通过预览、应用和取消流程切换，应用后的选择随会话保存。切换仅替换皮肤会话，音频设备、播放进度、队列和效果链保持连续。内置皮肤的 remove 始终 disabled。Foundation 仅用于继承与运行时故障回退，不出现在可选皮肤列表中；旧会话保存的 Foundation 选择在启动时恢复为默认皮肤。保存的皮肤已不可用时，启动会保留默认皮肤并报告恢复诊断。故障回退后仍可通过皮肤列表预览并应用其他皮肤。`builtin.foundation` 的继承契约保持有效。音频设备选项由 CoreAudio 提供；皮肤不能添加虚假设备或改变设备配置值。

`settings.skins.library` 的 slots 语义固定如下：

- `row.surface`：单个皮肤卡片背景；可读取完整 `skin.*` Context。
- `row.name`、`row.author`、`row.version`：皮肤清单元数据。
- `row.status`：ACTIVE、PREVIEW、BUILT-IN 或 IMPORTED 等由应用提供的状态文字；皮肤只决定呈现。

皮肤库视口是紧凑、可滚动的卡片区域，不提供额外 header 或空白占位 slots。导入包与开发目录入口由相邻的公共按钮 Component IDs 提供，皮肤不应在列表内部复制这些动作。

皮肤不得根据 `skin.*` Context 改写按钮动作，也不得把 `row.status` 画成另一个可点击控制。应用保留选择、键盘滚动、预览、应用与删除行为。

响度均衡控件建议放在 Settings 的独立纵向区块中。模式、目标与峰值保护按组对齐，状态与分析操作放在下一行。键盘顺序为 mode、target、preventClipping、analyze、cancel；交互控件最小为 28 × 28，建议高度 36。模式关闭时禁用目标与峰值保护，分析按钮仍可使用。分析运行时禁用重复启动，取消按钮可用。

均衡优先使用文件的 ReplayGain 标签；后台分析使用 libebur128 计算曲目和专辑响度，结果保存到 Moonwake 状态。默认目标为 −18 LUFS，默认关闭均衡；专辑数据缺失或成员变化时回退到曲目数据，缺少曲目数据时使用原始增益。峰值保护依据源文件峰值限制均衡增益，保留 1 dB 余量；路由与插件带来的增益由输出仪表观察。均衡在效果链之前对全部素材声道使用相同增益，无缝曲目边界各自应用对应数据。

### 10.8.1 Channel Strip

`output.calibration` 使用 `outputCalibration` kind 和 target，显示在 **Settings → Audio → Channel Strip**。Studio 的 **Mixer** 在通道检查器中提供编辑入口。设置页标题绑定 `settings.calibration.title`，Reset 绑定 `output.reset`。最小尺寸为 180 × 160，建议为 340 × 400。内容高度由 `rowLayout.rowHeight` 定义，超出卡片高度时垂直滚动。Tab 导航自动将当前控件带入可见区域，离开设置时停止测试信号。

扬声器选择器按当前输出布局列出最多 16 个具名声道；方向键可选择声道。trim 范围为 -24 至 +12 dB，delay 为 0 至 200 ms，polarity 切换正常或反相。数值通过 Return 或离开输入框提交，非法输入保留为草稿并显示范围错误，不转换为零。扬声器身份及各项数值由应用持有。

每个扬声器有八段参数均衡，默认使用低搁架、六个峰值滤波器和高搁架。频率范围为 20–20000 Hz，增益范围为 −18 至 +18 dB，Q 值范围为 0.1–10。频率按设备采样率限制在可处理范围内。搁架与峰值滤波器在 0 dB 时保持平直。高通和低通提供 6、12、18、24、36、48 dB/oct 六档斜率，默认 12 dB/oct。6 dB/oct 为一阶，Q 控件禁用。EQ Bypass 暂停该扬声器的均衡并保留参数。均衡作用于输出声道和测试信号，参数随听音方案保存。

测试信号为 Pink noise 或 Sine tone，默认电平 -30 dBFS，可设置 -60 至 -12 dBFS；正弦频率范围为 20 至 20000 Hz。选择 LFE 时默认 60 Hz 正弦，其余扬声器默认粉红噪声。Start test / Stop test 显式控制开始和停止，状态文字始终标明测试或待测扬声器。测试信号经过 Channel Strip 后限制在 0 dBFS 样本峰值以内。切换扬声器或离开校准界面停止测试；测试信号不保存到预设。

在组件索引、`rowLayout.slots` 或行布局断点中声明任一 `calibration.eq*` 槽位、`calibration.trimDial` 或 `calibration.delayDial`，须设置 `minAppVersion` 至少为 `0.14.0`。旧版皮肤可沿用原有的声道选择、增益、延时、极性和测试信号布局。

| Slot | Target | 内容 |
|---|---|---|
| calibration.channelLabel / calibration.channel | label / comboBox | 扬声器标题与选择器 |
| calibration.trimLabel / calibration.trim | label / textEditor | Trim (dB) 与增益数值 |
| calibration.delayLabel / calibration.delay | label / textEditor | Delay (ms) 与延时数值 |
| calibration.polarity | textButton | 正常/反相，state.selected 表示反相 |
| calibration.eqResponse | surface | 所选扬声器的 EQ 响应图底板，可聚焦 |
| calibration.eqBandLabel / calibration.eqBand | label / comboBox | 参数均衡标题与八段选择器 |
| calibration.eqBypass | textButton | 所选频段的旁通，state.selected 表示旁通 |
| calibration.eqMasterBypass / calibration.eqType | textButton | 整组 EQ 旁通与滤波类型菜单 |
| calibration.trimDial / calibration.delayDial | rotarySlider | 增益和延时旋钮 |
| calibration.eqFrequencyDial / calibration.eqGainDial / calibration.eqQDial | rotarySlider | 频率、增益或斜率和 Q 旋钮 |
| calibration.eqFrequencyLabel / calibration.eqFrequency | label / textEditor | Frequency (Hz) 与所选频段的频率 |
| calibration.eqGainLabel / calibration.eqGain | label / textEditor | Gain (dB) 或 Slope (dB/oct)，根据滤波类型切换 |
| calibration.eqQLabel / calibration.eqQ | label / textEditor | Q 与所选频段的 Q 值 |
| calibration.signalLabel / calibration.signal | label / comboBox | 测试信号标题与类型 |
| calibration.levelLabel / calibration.level | label / textEditor | Level (dBFS) 与测试电平 |
| calibration.frequencyLabel / calibration.frequency | label / textEditor | Tone (Hz) 与正弦频率；粉红噪声时禁用 |
| calibration.startStop | textButton | 开始或停止测试 |
| calibration.status | label | 当前扬声器、运行状态或可恢复错误；建议支持两行文字 |

原有槽位为必需槽位，均衡槽位可选。缺少必需槽位、交互框过小或越出内容边界时报告 `RENDER004`。包含均衡控件的皮肤应提供整组交互槽位。响应曲线可独立省略。旧皮肤缺少完整均衡槽位时，Channel Strip 设置页采用 Foundation 布局。新增按钮、旋钮的位置、最小尺寸和缺省分配规则见[校准布局](EQ.md)。每个焦点由对应槽位的 renderer 绘制一次。

### 10.9 Label 语义对齐

以下对齐是 Component Catalog 的 Skin API 1 公共约定。使用 `{ "$context": "text.align" }` 的 Label renderer 会收到：

| 对齐 | Component ID |
|---|---|
| right | app.deviceStatus、queue.count、transport.volumeLabel、transport.volumeValue |
| center | artwork.metadata、queue.empty、transport.time、effects.empty |
| left | 其余所有公开 label Component ID |

队列表格另有固定列语义：`header.text` 的 Duration（column 3）为 `right`，Title 与 Location 表头为 `left`；`cell.duration` 为 `right`，`cell.title` 与 `cell.location` 为 `left`。这些值通过同一个 `text.align` 上下文传给 slot label renderer。

公开 Component ID 的 `text.align` 遵循本表；未绑定公开 ID 的原生 Label 则按 JUCE justification 映射到相同九值集合。Renderer 中声明的字面 `align` 优先于上下文。

### 10.10 TextButton 语义图标

语义图标描述动作，不描述素材文件、Unicode 字符或某个内置主题的外观。Skin API 1 的稳定名称与默认呈现为：

| icon.name | Component ID | 默认呈现 |
|---|---|---|
| add | library.add、effects.add | icon-only |
| add | console.addChannel | 0.14.0 起，leading icon + text。加号由 `icon.add` 绘制，`text.primary` 提供 Channel 标签 |
| playlistAdd | library.newPlaylist | icon-only |
| home / search / headphones | library.home / library.globalSearch / listeningProfile.open | 0.14.0 起，前置图标，路径来自 icon.path |
| globe | library.online | 0.13.0 起，leading icon + text。图形路径来自 icon.path，icon.globe slot 使用 surface renderer |
| settings | settings.open、settings.audio.deviceConfiguration | icon-only |
| more / save / retry | listeningPreset.actions、effects.preset.actions | 0.12.0 起，普通菜单、名称编辑、保存失败分别提供这三个语义名；可在按钮主体按 icon.name 选择静态图形 |
| effects | effects.open | icon-only |
| close | effects.close、settings.close | icon-only |
| previous / play / pause / next | transport.previous、transport.playPause、transport.next、transport.systemPrevious、transport.systemPlayPause、transport.systemNext | icon-only；播放中 playPause 从 play 切到 pause |
| remove | queue.remove | icon-only |
| moveUp / moveDown | queue.moveUp、queue.moveDown | icon-only |
| scan | settings.plugins.scanAll、settings.music.scan | icon-only |
| folderAdd | settings.plugins.scanFolder、settings.music.add | icon-only |
| folderSearch | settings.plugins.scanFolder 的历史可选 surface slot | 兼容既有皮肤映射，默认动作使用 folderAdd |
| folderRemove | settings.plugins.removeDirectory、settings.music.remove | icon-only，停止管理目录并保留曲目 |
| stop | settings.plugins.cancel、settings.music.cancel | icon-only，取消正在执行的任务 |
| import / preview / remove | settings.skins.import、settings.skins.preview、settings.skins.remove | icon-only |
| reload | settings.skins.reload | leading icon + text |

`queue.clear`、workspace 模式、Apply 和 Cancel preview 使用文字。内置设置页的图标动作采用 32 × 32 点击区域，tooltip 与可访问性名称完整描述动作；活动任务的取消入口使用 stop 图标。

推荐的第三方实现把 textButton style 写成复合 entry，将它需要支持的 slot 映射到 surface renderer。例如一个 add 按钮 style 可以声明 `"icon.add": "surface.actionIcon"`。`surface.actionIcon` 的 Path layer 可把 `data` 绑定到 `{ "$context": "icon.path" }`，并用以下 transform 把标准 24 × 24 path 放进应用提供的 icon bounds：pivotX/pivotY 为 0，scaleX 为 `bounds.width / 24`，scaleY 为 `bounds.height / 24`，translateX/translateY 分别为 `bounds.x` 与 `bounds.y`。这是 Path `data` 唯一允许的动态来源；任意 `$expr` 或 `text.primary` 动态 path 会被拒绝，避免把业务文本当图形语法解析。

皮肤不必使用 fallback path。它可以在 `icon.<semantic>` slot 使用自己的静态 Path/SVG，也可以在 textButton 主体的 Text layer 将 `icon.name` 交给自带 ligature icon font。无论哪种方式，都不能改变语义名。常规纯图标命中区建议 36 × 36，系统媒体按钮的紧凑布局推荐 32 × 32、最小 28 × 28；常规图形建议 16–20 px；leading 图标左侧建议保留 10 px，文字 frame 左 inset 建议至少 34 px。

是否显示可见文字由 renderer 决定，但按钮的真实 `text.primary`、title、tooltip、VoiceOver role 与动作始终由应用保留。第三方皮肤不得用 visual node 另造一个可点击图标来替代公开 TextButton。

`effectChain` 的 `slot.name` 可使用 `slot.name` 绘制纯插件名，并用 `text.secondary` 绘制插件格式；`text.primary` 保留名称与格式的完整描述。 应用 0.12.0 起增加可选字符串 `slot.byline`，显示“厂商 · 格式”；厂商信息缺失时显示格式。它仅在效果槽上下文中可用，沿用 EXPR003 的作用域检查。引用此字段的皮肤应声明 `minAppVersion: 0.12.0` 或更高。完整示例的 `label.effectSlot` 展示名称与副标题，既有 `text.secondary` 继续提供格式。

### 10.11 效果选择列表与紧凑歌词

`queue.open` 是可选 textButton（应用 0.12.0 起），语义图标为 `queue`，最小尺寸 28 × 28，使用标准按钮状态与唯一正数 `focusOrder`。点击展开队列；`queue.toggle` 保持展开与收起行为。歌曲区与播放条可以分别绑定这两个组件。可折叠队列同时提供可见的 `queue.toggle` 作为收起入口；展开状态提供 `queue.table`，沿用 LAYOUT011 可达性检查。引用 `queue.open` 的包声明 `minAppVersion: 0.12.0` 或更高。完整示例的 Listening 展示此入口。

`effects.chain` 支持可选的 `presentation: "rack"`（应用 0.12.0 起）。该呈现将“添加效果”放在最后一个插件之后，与机架内容一起滚动。展开插件时，`slot.surface` 的绘制范围延伸至编辑器底部，形成连续的机架外壳；标题与操作控件仍使用行布局尺寸。对应 effectChain renderer 的 `rowLayout.slots["chain.add"]` 指定按钮尺寸及其相对末行底部的间距，推荐 `x: 0, y: 14, width: bounds.width, height: 34`；`chain.add` slot 使用 textButton renderer，提供 `chain.slotCount` 及标准按钮 context。它的高度独立于插件行高，横向范围位于机架内容宽度内；`slot.*` context 只用于各插件行。按钮的可访问性名称和点击行为由应用拥有，键盘顺序位于各插件行之后，获得焦点时自动滚动到可见区域。开启此呈现后，布局需提供效果选择器与 `effects.browser.close`，可省略独立的 `effects.browser.open`。省略呈现的既有皮肤继续使用原有独立按钮。


应用 0.12.0 起提供 `effects.browser.list`（`pluginList`）。它复用 `settings.plugins.knownList` 的行槽位和 `plugin.*` 上下文，增加 `state.selected` 及选中行的 `state.focused`。建议最小尺寸 180 × 100，焦点顺序为搜索、列表、声道选择、添加。上下方向键选择项目，Return 添加，Shift+Return 连续添加。过滤后保留仍可见的选择，否则选择首项。加载期间禁用添加操作。

**列表与浮层**　省略 `presentation` 时，列表留在布局指定的位置，单击选中、双击添加。使用 `presentation: "popover"` 时，清单的 `minAppVersion` 至少为 `"0.14.0"`。浮层单击添加，Shift+单击连续添加，替换操作完成后自动关闭。按 Esc、点击关闭按钮或点击浮层外部均可关闭。

在 `stack` 中为选择器设置独立容器，使用 `visibleWhen: "view.effectsBrowserOpen"` 和 `pointerEvents: "block"`。列表最近的阻挡容器决定浮层边界，`effects.filter`、`effects.browser.close` 和 `effects.add` 要在同一容器中可见。使用厂商、类型、格式和声道筛选时，也应放在该容器内。将调音台为播放队列预留的列单独绑定到 `view.queueOpen`。

皮肤定义浮层尺寸、内部排版和预览位置。运行时以触发按钮左下角为起点，右侧空间不足时对齐按钮右边缘，下方放不下且上方有足够空间时向上展开，最后限制在窗口内。`metrics.effectPopover.gap` 和 `metrics.effectPopover.windowInset` 分别设置按钮间距与窗口留边，缺省为 5 和 8 逻辑像素，取值限制为 0–48。窗口较小时优先保留面板尺寸。完整示例的 Studio 和 Immersive 使用浮层，Effects 保留固定列表。

`output.title` 为可选 label，提供应用拥有的 Output 标题。它使用标准 label context 与 16px 最小高度，无键盘焦点。`settings.appearance.modeLabel` 同样为只读标签；`settings.appearance.mode` 使用标准 comboBox context，最小尺寸 60 × 28，位于皮肤包列表之前。`view.darkAppearance` 始终反映解析后的实际明暗状态，系统外观变化仅在选择“跟随系统”时生效。工具栏的 `player.appearance` 将当前外观切换为显式亮色或暗色。

应用 0.13.0 起提供 Appearance → Lyrics 歌词外观设置。字体来自系统已安装字族，原文字号范围为 8–96 pt，歌词行间距范围为 0–80 pt，步长均为 0.5 pt。pt 为界面逻辑点；用户设置的原文字号与行间距同时作用于测量、换行和绘制，各歌词呈现使用同一绝对值。译文和读音保留皮肤定义的字号比例，文档视图的注释间距为歌词行间距的四分之一。默认跟随皮肤，尺寸标签显示解析后的 pt 值。旧偏好的相对倍率继续生效；编辑某个尺寸后，该项保存为绝对 pt。拖动即时预览并在松手时保存，键盘连续调整在停顿 250ms 后合并保存。恢复默认设置时一次保存字族、尺寸和播放器歌词虚化偏好，保存失败恢复上一组偏好。双击尺寸滑块可单独恢复该项。按住 Option 或 Command 单击字体选择器、字号滑块或行间距滑块，将对应单项恢复为 Follow Skin，保留其他外观设置。翻译与读音开关复用主歌词显示偏好，并与歌词菜单同步。

| Component ID | Kind | 最小尺寸 | 状态与用途 |
|---|---|---|---|
| `settings.appearance.lyrics.heading` | label | 0 × 16 | Player Lyrics 分区标题，无键盘焦点 |
| `settings.appearance.lyrics.fontLabel` | label | 0 × 16 | Font 字段标签 |
| `settings.appearance.lyrics.font` | comboBox | 180 × 32 | 收起状态显示当前字体；主动打开应用窗口内的字体选择弹层 |
| `settings.appearance.lyrics.textSizeLabel` / `settings.appearance.lyrics.lineSpacingLabel` | label | 0 × 16 | Text size / Line spacing 字段标签 |
| `settings.appearance.lyrics.textSizeValue` / `settings.appearance.lyrics.lineSpacingValue` | label | 0 × 16 | 当前 pt 值，待解析时显示 Auto，右对齐 |
| `settings.appearance.lyrics.textSize` | linearSlider | 180 × 28 | 8–96 pt，步长 0.5 pt |
| `settings.appearance.lyrics.lineSpacing` | linearSlider | 180 × 28 | 0–80 pt，步长 0.5 pt |
| `settings.appearance.lyrics.reset` | textButton | 28 × 28 | 恢复字族、字号、行间距和虚化默认值，外观均默认时 disabled |
| `settings.appearance.lyrics.translation` / `settings.appearance.lyrics.romanization` | toggleButton | 140 × 28 | 显示翻译 / 读音，与主歌词菜单同步 |
| `settings.appearance.lyrics.preview` | lyrics | 240 × 160 | 预览原文、译文与读音。横向移动鼠标可预览首句填色，滚轮可浏览其他示例 |

字体选择器通过 `font.search`（textEditor）与 `font.list`（table）slots 指定弹层内容样式，背景使用所在 Settings 布局的 popupMenu renderer。弹层高度最高 320px，列表内部滚动；输入搜索不会自动选择第一项。Down / Return 从搜索进入列表，方向键浏览，Return 或单击确认，Escape 或外部点击关闭。页面入口定位到 Player Lyrics 或桌面显示开关，用户主动打开字体弹层时才聚焦搜索。

弹层中的搜索与列表由字体选择器管理。列表使用标准 table context 和 `row.surface` / `cell.title` slots，无匹配状态沿用 `cell.title`。预览复用完整的 `line.text` / `line.translation` / `line.romanization` / `empty.title` / `empty.detail` slots；内置样式关闭非当前行模糊。两处歌词设置使用同一份样例与文档呈现。样例含两条不同歌词，每条包含原文、译文与读音；显示开关直接控制对应注释。macOS 语言选择来自系统偏好，同一语言的地区变体去重，中文保留简繁差异。原文优先采用偏好中带读音样例的语言，译文采用另一项支持的偏好语言；缺省使用中文原文与英文译文。默认布局的焦点顺序为恢复按钮、字体选择器、字号、行距、翻译、读音、预览，每项声明唯一正数 `focusOrder`。Foundation 与完整第三方示例提供相同设置入口。

`player.mini.options` 为可选 textButton（应用 0.12.0 起），语义图标为 `more`，最小点击区域为 28 × 28，支持标准按钮状态和唯一正数 `focusOrder`。应用提供封面展开、置顶、明暗及打开完整歌词的菜单，菜单使用当前布局的 popupMenu renderer。内置 Mini 将次要操作收进此菜单；既有 `player.pin`、`player.appearance`、`player.mini.expand` 和歌词控件保持可用。完整示例的 Mini 展示此入口。

Mini 中的 `lyrics.view` 使用 `presentation: "line"` 显示当前歌词。单击或 Return 打开完整歌词视图；暂无歌词时也提供同一入口。普通文档视图保留点击同步歌词定位播放的行为。

## 11. Required Component Rules

Studio 和 Listening 每个最终布局必须且只能包含一次以下独立必需组件：

~~~text
library.add
transport.previous
transport.playPause
transport.next
transport.seek
transport.time
transport.volume
settings.open
workspace.studio
workspace.listening
app.status
~~~

每个 Studio 和 Listening 最终布局还必须包含 `queue.table` 或 `library.tracks`，也可以同时包含两者。至少一个表格须可见、具有非零尺寸且透明度大于 0；使用 `queue.toggle` 的布局允许队列表格在关闭状态按条件折叠，但按钮必须可见，展开状态必须显示表格；祖先容器的隐藏或透明同样参与检查。`queue.table` 的 descriptor 通过 `requiredAlternatives` 声明 `library.tracks`；替代关系只满足工作区内容要求，不改变两个组件的数据归属，也不能满足 `queue.toggle` 或 `library.browseQueue` 对队列目标的要求。仅提供原有 `queue.table` 的皮肤继续有效。

可选的 Library 和 Collection 入口各自必须包含 `library.open`、`player.open`、`settings.open`、`app.status`，以及 `transport.previous`、`transport.playPause`、`transport.next`、`transport.seek`、`transport.time`、`transport.volume`。Library 的总览分支必须包含 `library.grid`，启用首页时另一个分支必须包含 `library.home.panel`。Collection 还必须包含 `library.tracks`，并在 `view.navigationCanGoBack` 为 true 时提供 `library.back`。各主页面可固定并排放置 `library.back` 和 `library.forward`，由应用根据历史启用各方向。单独使用返回按钮时可通过该状态控制显隐。这些组件在基础 root 和每个完整 breakpoint root 中都必须可用。`library.add`、`workspace.studio`、`workspace.listening` 在这两个入口中可选；既有皮肤可继续使用这些组件。

Settings 最终布局必须包含前一节标记为“是”的全部组件。

Effects 最终布局包含以下组件，`effects.catalog` 可由 `effects.browser.list` 替代。可折叠选择器的输入和操作控件在展开时可见。

~~~text
effects.filter
effects.catalog
effects.add
effects.chain
~~~

如果皮肤 extends builtin.foundation，编译器可以从基础入口继承完整布局。但一旦皮肤提供某个布局入口，该入口必须独立满足 required rules，不会自动把缺少的组件隐式插入到任意位置。

Skin API 1 不允许在同一布局中重复同一个 Component ID。应将唯一的 `library.add` 放在空队列和非空队列状态下都可访问的位置，例如 Queue 标题区。

## 12. 完整 Listening 布局示例

<!-- skin-doc-test: schema=layout route=listening semantics=complete -->
~~~json
{
  "apiVersion": 1,
  "root": {
    "id": "root",
    "type": "column",
    "children": [
      {
        "id": "header",
        "type": "row",
        "height": 60,
        "padding": { "top": 8, "right": 20, "bottom": 8, "left": 20 },
        "gap": 8,
        "align": "center",
        "children": [
          {
            "id": "brand",
            "type": "component",
            "component": "app.brand.title",
            "grow": 1
          },
          {
            "id": "studio-mode",
            "type": "component",
            "component": "workspace.studio",
            "style": "textButton.neutral",
            "width": 112,
            "focusOrder": 10
          },
          {
            "id": "listening-mode",
            "type": "component",
            "component": "workspace.listening",
            "style": "textButton.primary",
            "width": 112,
            "focusOrder": 20
          },
          {
            "id": "settings",
            "type": "component",
            "component": "settings.open",
            "style": "textButton.neutral",
            "width": 86,
            "focusOrder": 30
          }
        ]
      },
      {
        "id": "content",
        "type": "row",
        "grow": 1,
        "gap": 12,
        "padding": 8,
        "children": [
          {
            "id": "artwork-card",
            "type": "stack",
            "width": "36%",
            "minWidth": 300,
            "style": "surface.card",
            "children": [
              {
                "id": "artwork",
                "type": "component",
                "component": "artwork.cover",
                "anchors": {
                  "top": 18,
                  "right": 18,
                  "bottom": 50,
                  "left": 18
                }
              },
              {
                "id": "artwork-meta",
                "type": "component",
                "component": "artwork.metadata",
                "height": 24,
                "anchors": {
                  "right": 18,
                  "bottom": 14,
                  "left": 18
                }
              }
            ]
          },
          {
            "id": "right",
            "type": "column",
            "grow": 1,
            "gap": 10,
            "children": [
              {
                "id": "now-playing-card",
                "type": "column",
                "height": 142,
                "padding": 18,
                "gap": 4,
                "style": "surface.card",
                "children": [
                  {
                    "id": "now-title",
                    "type": "component",
                    "component": "nowPlaying.title",
                    "height": 46
                  },
                  {
                    "id": "now-meta",
                    "type": "component",
                    "component": "nowPlaying.metadata",
                    "height": 22
                  },
                  {
                    "id": "seek",
                    "type": "component",
                    "component": "transport.seek",
                    "style": "linearSlider.seek",
                    "height": 28,
                    "minHeight": 28,
                    "focusOrder": 50
                  },
                  {
                    "id": "time",
                    "type": "component",
                    "component": "transport.time",
                    "height": 18
                  }
                ]
              },
              {
                "id": "queue-card",
                "type": "column",
                "grow": 1,
                "padding": 12,
                "style": "surface.card",
                "children": [
                  {
                    "id": "queue-header",
                    "type": "row",
                    "height": 34,
                    "gap": 6,
                    "children": [
                      {
                        "id": "queue-title",
                        "type": "component",
                        "component": "queue.title",
                        "grow": 1
                      },
                      {
                        "id": "add-music",
                        "type": "component",
                        "component": "library.add",
                        "style": "textButton.primary",
                        "width": 104,
                        "focusOrder": 40
                      },
                      {
                        "id": "remove",
                        "type": "component",
                        "component": "queue.remove",
                        "style": "textButton.neutral",
                        "width": 70,
                        "focusOrder": 90
                      }
                    ]
                  },
                  {
                    "id": "queue",
                    "type": "component",
                    "component": "queue.table",
                    "style": "table.queue",
                    "grow": 1,
                    "focusOrder": 100
                  }
                ]
              },
              {
                "id": "transport-card",
                "type": "row",
                "height": 104,
                "padding": 14,
                "gap": 8,
                "align": "center",
                "style": "surface.card",
                "children": [
                  {
                    "id": "previous",
                    "type": "component",
                    "component": "transport.previous",
                    "style": "textButton.neutral",
                    "width": 64,
                    "height": 44,
                    "focusOrder": 60
                  },
                  {
                    "id": "play",
                    "type": "component",
                    "component": "transport.playPause",
                    "style": "textButton.primary",
                    "width": 72,
                    "height": 48,
                    "focusOrder": 70
                  },
                  {
                    "id": "next",
                    "type": "component",
                    "component": "transport.next",
                    "style": "textButton.neutral",
                    "width": 64,
                    "height": 44,
                    "focusOrder": 80
                  },
                  {
                    "id": "transport-spacer",
                    "type": "visual",
                    "style": "surface.transparent",
                    "grow": 1
                  },
                  {
                    "id": "volume",
                    "type": "component",
                    "component": "transport.volume",
                    "style": "rotarySlider.default",
                    "presentation": "rotary",
                    "width": 90,
                    "height": 90,
                    "focusOrder": 110
                  }
                ]
              }
            ]
          }
        ]
      },
      {
        "id": "status",
        "type": "component",
        "component": "app.status",
        "height": 28
      }
    ]
  }
}
~~~

该示例包含全部 required component，并将 Add Music 放在主队列区域。

## 13. 状态、交互和事件

皮肤不能声明 onClick、onChange 或业务事件。Component Node 绑定后，应用自动连接原有行为。

皮肤只读取视觉状态：

- enabled
- hover
- pressed
- focused
- selected
- dragging

应用保证：

- transport.playPause 的文本和 icon 随播放状态变化。
- workspace 按钮的 selected 状态互斥。
- queue 操作在没有有效选择时 disabled。
- 插件扫描期间按钮与 progress 状态正确。
- 不可用曲目通过 row.available 暴露。
- Settings 中内置皮肤删除按钮 disabled。

皮肤不得通过隐藏、透明度为 0 或零尺寸规避 required component；必需替代组至少保留一个可用组件。编译器会检查最终尺寸约束、祖先可见性和透明度。

## 14. 动画

### 14.1 支持的触发器

- hover
- pressed
- selected
- focused
- disabled
- value
- workspaceEnter
- previewEnter

hover、pressed、selected、focused、disabled 和 value 使用 computed transition：旧状态已计算属性是起点，新状态已计算属性是终点。动画尚未完成时再次变化，以当前屏幕上的插值结果为新起点。

切入页面时每个渲染实例首次绘制触发一次 workspaceEnter。预览会话首个页面还会触发 previewEnter。两者同时发生时独立属性并行动画，重合属性由 previewEnter 控制。缩放和重绘保留进度。详见[动效](MOTION.md)。两个触发器均需提供 from patch。

~~~json
{
  "workspaceEnter": {
    "durationMs": 180,
    "easing": "easeOut",
    "properties": ["body.opacity", "body.transform.translateY"],
    "from": {
      "body.opacity": 0,
      "body.transform.translateY": 8
    },
    "respectReduceMotion": true
  }
}
~~~

from 的每个 key 必须同时出现在 properties 中。终点是 renderer 在进入后的正常 computed value。

### 14.2 Easing

- linear
- easeIn
- easeOut
- easeInOut
- springGentle

number、color、opacity 和 transform 数值支持插值；color 使用预乘 alpha linear-sRGB。boolean、string、path、font、image 和 gradient 不插值，在进度达到 1 时切换。image/source 与 font 离散切换期间会同时保留其 binding 的资源包命名空间；父子皮肤即使使用相同 `assets/...` 路径也不会串包。springGentle 只允许 number 和 transform。

### 14.3 Reduce Motion

respectReduceMotion 默认 true。macOS 的 Reduce Motion 与 Windows 的动画效果偏好在启动时读取，运行期间随系统设置更新。系统开启 Reduce Motion 时：

- durationMs 大于 0 的状态过渡缩短到 0。
- value 驱动的仪表仍更新，但不增加补间。
- 皮肤不能将 respectReduceMotion 设为 false 用于 workspaceEnter 或 previewEnter。

## 15. 可访问性

第三方皮肤必须：

- 保留 required component。
- 为所有交互组件提供唯一正整数 focusOrder。
- focused 状态必须有可见变化。
- 不使用仅靠颜色区分的 enabled、selected 或错误状态。
- 文本不可通过 visual layer 替代真实组件文本；纯图标 TextButton 可以不绘制可见文字，但必须保留同一个真实按钮组件及其应用提供的可访问名称。
- interactive component 的最小点击区域为 28 × 28；推荐 36 × 36。
- 正文文本与背景对比度推荐至少 4.5:1。
- 大文字推荐至少 3:1。
- disabled 状态应保留可辨认的文字或图标。

应用保留鼠标操作后的真实键盘焦点及快捷键行为，但只在键盘导航时向 renderer 提供 `state.focused`。焦点视觉、选中态和旁通态互相独立。

真实组件的 VoiceOver 名称、角色和值由应用提供，皮肤不能覆盖。Visual Node 默认且必须对辅助技术隐藏。

导入时会在 160 × 48 与 320 × 160 两个规范探针尺寸分别离屏绘制 unfocused/focused 状态，并比较最终像素；两个尺寸都必须产生变化。只改变被 `opacity: 0`、全透明填充、零宽描边或无效阴影遮蔽的属性不算可见焦点；仅在特殊尺寸成立的 focused 表达式也不能通过该检查。第三方作者应让焦点指示在两种探针尺寸及实际最小控件尺寸上都清晰可见。

## 16. Settings 信息架构

Settings 的功能分区：

| 分区 | 功能 |
|---|---|
| Audio | CoreAudio 设备、采样率、缓冲区、输出布局及可选的端口映射 |
| Music library | 音乐目录登记、手动扫描、取消扫描、停止管理及自动扫描开关 |
| Plug-ins | AU/VST3 格式开关、插件搜索和筛选、已扫描清单、标准位置与额外 VST3 文件夹扫描、取消及进度 |
| Appearance | 皮肤库、导入、预览、应用、删除，以及开发目录加载和重载 |

library.add 不得出现在 Settings 布局。它必须出现在 Studio 与 Listening 主工作区。

## 17. 版本和兼容

### 17.1 Skin API

skinApi 只在破坏性变化时增加。同一 Skin API 内：

- Skin API 1 是封闭协议；未知字段、Component ID、renderer target 或 capability 都会拒绝导入。
- 新播放器继续接受符合 Skin API 1 的旧皮肤。
- 新增字段、可选 Component ID、token 类型或 capability 时，使用新的 minAppVersion；旧播放器明确拒绝该皮肤。
- 已有 ID 的行为不能改变。
- 新增必需 Component ID 或改变既有语义必须提升 skinApi。
- 未知 capability 使用稳定错误码 COMPAT003。

### 17.2 皮肤版本

manifest version 使用 SemVer：

- patch：不改变设计接口的资源或错误修复。
- minor：向后兼容的新样式或布局。
- major：皮肤作者自己的不兼容视觉变化。

同一 skin id 可以安装多个版本。每次安装最多保留两个版本：新导入版本，以及受保护的当前版本或最近的可回滚版本；其余版本通过可恢复事务清理。相同 id/version 的不同内容会被拒绝，因此发布任何内容变化都必须提升皮肤版本。

### 17.3 App 版本

minAppVersion 高于当前播放器时拒绝导入。皮肤不应根据 app version 编写表达式分支。

## 18. 导入、预览和失败行为

某页回退到 Foundation 时，Settings → Appearance → Skin actions → Page fallbacks 列出实际应用过的回退页面和原因。使用 Copy page details 可复制诊断。每个页面和子页保留最近一次回退原因，切换皮肤会话时清空。仅用于试算尺寸的布局请求保持现有记录。

导入阶段：

1. Capture immutable private snapshot
2. Package security and SHA-256 manifest
3. Manifest compatibility
4. JSON Schema
5. Token resolution
6. Render compilation
7. Layout compilation
8. Component requirements
9. Assets
10. Minimum-size dry layout
11. Recheck snapshot digest
12. Atomic install from snapshot

Import skin 成功不代表立即应用。Preview 创建临时 Skin Session，Apply 持久化，Cancel preview 恢复此前皮肤。预览期间播放器同时保护预览版本和此前已确认版本，不允许删除它们；为避免版本保留清理破坏 Cancel，预览期间也拒绝导入这两个 skin id 的另一版本。先 Apply 或 Cancel preview 再导入即可。

导入开始后应用不再读取用户选择的原文件或目录。即使原路径在验证期间被替换，编译与安装仍只使用同一份私有不可变快照。Reload folder 每次都重新捕获快照，且始终是只预览；开发目录中的版本不能直接 Apply，作者必须先通过 Import skin 正式导入。

播放器会用安装时记录的 SHA-256 发现意外的安装后内容变化，并拒绝链接、超长或畸形完整性记录。这个检查面向不受信任的声明式皮肤输入和意外文件损坏，不是本机账户入侵防护：拥有同一 macOS 用户文件系统写权限的恶意进程能够同时改写包和应用本地元数据，皮肤格式不承诺抵御该攻击者。

运行时错误：

- 单个可选 visual renderer 失败：隐藏该 visual，Skin Session 进入 degraded，并按 code/path 只记录一次 warning。
- required component renderer 失败：Skin Session 进入 fatal；SkinManager 在下一次消息线程调度中终止预览或回退 builtin.foundation。
- layout 产生非有限边界：终止当前 Skin Session。
- 资源在安装后丢失：回退继承资源；仍失败则 safe-default。

发生 fatal 回退时，SkinManager 在切换到 `builtin.foundation` 之前复制失败 Skin Session 的 selection、health 与完整 runtime report，作为 last failed session record 保留到下一次失败或宿主清除。该记录目前作为宿主内部诊断接口保留；回退后的 active session 不会覆盖失败证据。

每个 Preview 或 active skin 都有独立 Skin Session，拥有自己的资源缓存、动画、运行时报告和 health。Renderer 通过 fault sink 报告，不能在 paint 内直接替换 session。切换与回退保持音频播放和应用状态。

meter 数据是 UI 读取的最多 16 个声道测量快照。皮肤只看到 SkinRenderContext 中的副本，不能访问 AudioEngine、callback buffer、锁或实时线程；复杂 renderer 只可能影响 UI 帧率，不会进入音频处理路径。

## 19. 诊断格式

GUI 和 Skin Tool 使用相同报告：

~~~text
ERROR COMPONENT004 layouts/listening.json#/root/children/1
Required component "library.add" is missing.
Suggestion: add one visible component node with component "library.add".
~~~

稳定错误类别：

| 前缀 | 类别 |
|---|---|
| PKG | 包与路径 |
| MANIFEST | 清单 |
| COMPAT | 版本与 capability |
| SCHEMA | JSON Schema |
| TOKEN | token 与引用 |
| EXPR | 表达式 |
| LAYOUT | 布局 |
| COMPONENT | 组件契约 |
| RENDER | 绘制 |
| ASSET | 资源 |
| RUNTIME | 预览、激活与回退 |

错误码在同一 Skin API 内保持含义稳定。

完整稳定注册表见同目录 [ERROR_CODES.md](ERROR_CODES.md)。新增 code 只能追加；不能复用、重编号或改变既有机器含义。

## 20. Skin Tool

布局与截图预览支持 `--library-home`（Library 首页）、`--library-search`（online 入口的全局搜索页）、`--listening-view deck|artwork|lyrics|visualizer`、`--artwork-style cover|vinyl|tapeMachine`、`--settings-section audio|calibration|loudness|music|plugins|appearance|sources|playback|lyrics|menuBar|shortcuts|about`、`--effects-browser-open`、`--inspector-collapsed`、`--inspector-side`（预览少量通道的停靠布局）、`--mini-expanded`、`--fullscreen`、`--controls-hidden` 、`--dark-appearance` 和 `--live-input`。既有 `--queue-open` 与 `--lyrics-open` 保持独立。immersive 预览自动设置全屏状态。

`snapshot --explain` 在生成 PNG 的同时向标准输出写入 JSON。预览使用合成数据和声明式图层，标记为 `preview = declarative`、`data = synthetic` 和 `nativeControls = false`。`draws` 按绘制顺序列出节点、组件或槽、请求的样式、实际 renderer、来源皮肤、边界与状态。`resolution` 的 `explicit` 表示命中指定样式，`targetDefault` 表示省略样式，`unavailable` 表示请求不可用。`runtimeAlternatives` 标出需在运行时切换的互斥控件。原生子控件、焦点和输入行为需在应用内验收。

    ./build/MoonwakeSkinTool snapshot docs/skin-api/examples/CompleteThirdParty --workspace studio --size 1240x800 --output studio.png --explain

`--artwork-style` 为 `layout` 与 `snapshot` 设置 `view.artworkStyle`，默认值为 `cover`。搭配 `--listening-view artwork` 可预览对应的 Artwork 页面，`tapeMachine` 选择 Tape Machine 的布局状态。

    ./build/MoonwakeSkinTool snapshot Resources/Skins/Default --workspace listening --listening-view lyrics --size 1240x800 --output lyrics.png
    ./build/MoonwakeSkinTool snapshot Resources/Skins/Default --workspace listening --listening-view artwork --artwork-style tapeMachine --size 1240x800 --output tape-machine.png
    ./build/MoonwakeSkinTool layout Resources/Skins/Default --workspace mini --mini-expanded --size 480x560


仓库提供独立命令行工具 `MoonwakeSkinTool`。以下命令假设当前目录为仓库根目录，并已完成默认 `build/` 构建。

验证开发目录：

    ./build/MoonwakeSkinTool validate MyFirstSkin/

打包：

    ./build/MoonwakeSkinTool pack MyFirstSkin/ --output MyFirstSkin.moonwake-skin [--force]

验证发布包：

    ./build/MoonwakeSkinTool validate MyFirstSkin.moonwake-skin

生成布局报告：

    ./build/MoonwakeSkinTool layout MyFirstSkin/ --workspace listening --size 1240x800

生成快照：

    ./build/MoonwakeSkinTool snapshot MyFirstSkin/ --workspace listening --size 1240x800 --output preview.png [--theme studio|listening] [--state representative|normal|hover|pressed|selected|focused|disabled] [--force]
    ./build/MoonwakeSkinTool layout MyFirstSkin/ --workspace effects --size 1240x800 --theme studio
    ./build/MoonwakeSkinTool snapshot MyFirstSkin/ --workspace settings --size 1240x800 --theme listening --output settings-listening.png

`layout` 与 `snapshot` 可传入 `--queue-open` 和 `--lyrics-open` 预览队列与歌词展开状态，两者独立，省略时为关闭。`--workspace` 同时支持 `immersive` 和 `mini`。其他命令或重复使用上述开关报告 `TOOL001`。

`layout` 与 `snapshot` 的 `--workspace` 接受 `studio|listening|effects|settings|library|collection|immersive|mini|online`，`--theme studio|listening` 选择断点匹配的当前工作区。可选页面必须由皮肤声明。`--theme` 可省略，默认按入口推导；也可在两个主入口上显式覆盖，便于检查条件分支。未知值、重复参数或其他命令使用此参数均报 `TOOL001`，缺少参数值报 `TOOL002`。

导出当前应用的规范 Schema：

    ./build/MoonwakeSkinTool schema --output-dir SkinAPI1Schema/ [--force]

验证开发者指南全部 JSON fenced block，并编译完整示例：

    ./build/MoonwakeSkinTool verify-docs --guide docs/skin-api/SKIN_DEVELOPER_GUIDE.md --example docs/skin-api/examples/CompleteThirdParty/

所有命令非零退出表示失败。validate 在仅有 warning 时退出 0，可使用 --warnings-as-errors。

## 21. 发布前检查清单

- manifest 的 id、version、license 和 minAppVersion 正确。
- 四个基础布局入口，以及声明的 Library／Collection 入口，均可通过验证。
- Studio 与 Listening 包含全部 required component。
- Settings 没有 library.add。
- Add Music 在主队列中清晰可见；若采用 library.search，搜索框与队列宽度和焦点顺序一致。
- 1040 × 700 下无裁切、重叠或零尺寸控件。
- 所有交互组件有唯一 focusOrder。
- focused、selected、disabled 状态可辨认。
- 浅色布局的控件配色与背景协调。
- Reduce Motion 下没有强制进入动画。
- 包中没有未引用的大型资源。
- 字体和图片具有分发许可。
- validate 无 error。
- Preview 可以通过 Settings → Appearance → Cancel preview 取消；fatal renderer 会自动回退随应用内置的 `builtin.foundation`。

## 22. Skin API 1 的兼容承诺

第三方可以长期依赖：

- 本文列出的 Component ID。
- manifest、tokens、layout 和 renderer 的字段语义。
- 状态合并顺序。
- required component 规则。
- 资源限制。
- 诊断类别。
- 不执行任意代码的安全模型。

实现可以从 JUCE Component 重构为其他内部结构，但只要 Skin API 仍为 1，以上契约不会因内部 C++ 类名或布局实现变化而改变。


## 23. 目录、编辑器与实时输入

目录与智能歌单组件要求 `minAppVersion: "0.8.0"`；本节其他组件的版本要求见各小节。应用负责目录扫描、规则验证、预览和保存，皮肤负责布局、文字绘制、交互状态与焦点反馈。

### Settings 音乐目录

| Component ID | kind / renderer target | 行为 |
|---|---|---|
| settings.music.heading | label | Music library 分区标题 |
| settings.music.directories | directoryList | 已注册文件夹的可滚动、可键盘选择列表 |
| settings.music.add | textButton | 选择并注册文件夹 |
| settings.music.scan | textButton | 扫描已注册文件夹，包含暂停自动扫描的目录 |
| settings.music.cancel | textButton | 请求取消正在运行的扫描 |
| settings.music.remove | textButton | 停止管理选中目录，保留曲库曲目与歌单 |
| settings.music.automatic | toggleButton | 切换选中目录的自动扫描 |
| settings.music.exclusions | textEditor | 最小 100×30；编辑选中目录的排除规则，Enter 保存；位于目录操作之后，支持 normal、focused、disabled 状态，可访问名称为 Scan exclusions。来源面板内复用 field renderer |
| settings.music.status | label | 扫描进度、完成状态或可恢复错误 |

`directoryList` 最小尺寸为 180 × 100，建议为 360 × 160。必须提供 `rowLayout`；行高、间距以及 `row.surface`（surface）、`row.name`、`row.path`、`row.status`、`empty.message`（label）均由皮肤定义。行 slots 提供 `directory.index`（number）、`directory.id`、`directory.name`、`directory.path`（string）和 `directory.automatic`（boolean）。列表主体不提供行上下文；`state.selected` 指向当前选中行。`contentClip` 支持与其他原生列表相同的形状裁切。

建议按目录列表 → Add folder → Scan now → Cancel scan → Stop managing → Automatic scanning 安排唯一且正数的 `focusOrder`。同一页面的各分区沿视觉顺序递增编号，目录分区位于 Audio 与 Plug-ins 之间。扫描期间取消按钮启用，目录配置操作禁用；空列表禁用扫描和选中项操作。`status` 为只读信息。分区放入 Settings 的垂直滚动容器，目录列表内部独立滚动。

### 智能歌单编辑器

`library.smartPlaylistEditor` 的 kind 和 renderer target 为 `smartPlaylistEditor`；`library.smartPlaylistRules` 为 `smartPlaylistRuleList`。两者仅由应用在智能歌单操作中创建。Layout Schema 的 `x-runtimeComponents` 列出此类 ID 和配置入口。将它们放进布局会触发 `LAYOUT020`。当前页面通过 `ancillaryStyles.smartPlaylistEditor` 选择编辑器样式，例如 `smartPlaylistEditor.studio` 或 `smartPlaylistEditor.listening`；未声明时使用 `smartPlaylistEditor.default`。编辑器中 ComboBox 的菜单仍使用页面的 `popupMenu` 样式。Foundation 提供三个新增 target 的完整默认实现。

编辑器覆盖宿主窗口；renderer layers 绘制遮罩和面板。其 `rowLayout` 接收宿主窗口尺寸；将 `rowHeight` 设为 `container.height` 时，slots 的 `bounds` 与宿主窗口边界相同。面板尺寸、位置和各控件几何完全由该 renderer 定义。推荐编辑区为 840 × 530 并在视口缩小时收缩；组件目录最小尺寸为 560 × 360，推荐尺寸为 760 × 480。

| smartPlaylistEditor slot | target | 内容 |
|---|---|---|
| editor.heading | label | Smart playlist 标题 |
| editor.nameLabel | label | Name 标签 |
| editor.name | textEditor | 歌单名称 |
| editor.match | comboBox | Match all rules / Match any rule |
| editor.rules | smartPlaylistRuleList | 滚动规则列表 |
| editor.add | textButton | 添加规则，达到 16 条时禁用 |
| editor.preview | label | 匹配曲目数、规则错误或保存失败原因 |
| editor.save | textButton | 保存有效草稿 |
| editor.cancel | textButton | 放弃草稿并关闭 |

`smartPlaylistRuleList` 最小尺寸为 512 × 100，推荐为 700 × 240。其 `rowLayout` 在每条规则的可用宽度下解析，行高与间距共同决定滚动范围。`rule.field`、`rule.operator`、`rule.boolean` 使用 comboBox；`rule.value` 使用 textEditor；`rule.remove` 使用 textButton。`rule.value` 和 `rule.boolean` 共享一个值区域，应用根据字段类型只显示其中一个。字段和运算符来自应用支持的规则集合，皮肤不能添加运算符或执行表达式来改变规则业务。

两个智能歌单 target 必须声明 `rowLayout` 并放置全部公开 slots；交互槽位使用对应 primitive 控件的最小尺寸且须处于原生行边界内。槽位使用标准 `state.*`、`text.*` 和控件上下文，不公开曲库对象。焦点顺序为 Name → Match → 按行 Field / Operator / Value / Remove → Add rule → Save → Cancel。焦点由当前 primitive 控件绘制，列表与面板不叠加第二层焦点框。

编辑器展示草稿的实时匹配数。名称为空或模型校验失败时禁用 Save；保存失败保留草稿并显示原因，成功保存后关闭；Cancel 和 Escape 不改变已保存歌单。规则结果显示在现有歌单详情中，不能手工添加、移除或重排曲目。播放、排队和收藏操作保持可用。

### 插件 Rack 编辑器

`slot.expand` 使用所在效果链的 textButton renderer，最小交互尺寸为组件目录的 textButton 下限。推荐焦点顺序为展开、声道范围、旁路、弹窗、移除。展开体由应用托管插件原生编辑器；尺寸来自插件，宽度溢出时提供横向滚动。关闭弹窗会将同一编辑器归位到 Rack，参数与音频实例保持。第三方皮肤控制槽位标题和操作的布局与绘制，插件界面由插件负责。

### 系统播放

应用 0.13.0 支持两个可选的 Settings Audio 组件。将开关与说明组合放在音频来源后、输出设备前，使用 `visibleWhen: "not view.liveInput"` 随 Music player 来源显示，按页面顺序分配 `focusOrder`。说明使用独立的只读标签。Music player 包含本地文件、在线音乐与 WebDAV 音乐；实时输入显示启停与监听状态。

| Component ID | Kind | 最小尺寸 | 用途 |
| --- | --- | --- | --- |
| `settings.audio.systemPlayback` | toggleButton | 144 × 28 | 保存文件和网络音乐的系统播放偏好，`state.selected` 表示偏好开启；实时输入期间禁用并保留偏好 |
| `settings.audio.systemPlaybackDescription` | label | 0 × 16 | 说明系统管理的音频格式、旁路的处理功能与平台可用性 |
| `effects.systemPlaybackNotice` | label | 0 × 16 | 在效果架原位说明效果已旁路 |
| `output.unavailable` | label | 0 × 16 | 在电平表、混音器或校准视图原位说明当前不可用 |
| `visualizer.unavailable` | label | 0 × 16 | 在分析图表原位说明当前不可用 |

Audio 的输出设备选择适用于全部来源和播放路径。设备配置、采样率、缓冲、扬声器布局与输出路由可组合使用 `visibleWhen: "not view.systemPlaybackActive"`，隐藏时由容器自动收起空间。输入启停与监听状态使用 `visibleWhen: "view.liveInput"`；来源容器按可见内容计算高度。

使用 `stack` 让效果、校准与分析区域的只读状态标签和所替换的控件共享同一区域。标签用 `visibleWhen: "view.systemPlaybackActive"`，应用根据播放路径切换实际控件的可见性。Skin Tool 的 `--system-playback` 可预览这个状态。实时输入沿用 Moonwake 的处理路径，保持效果架、输出控制与分析视图可用。切回 Music player 后恢复保存的系统播放偏好。

### Live 监听条

`view.systemAudio` 表示当前来源为 System audio，并蕴含 `view.liveInput`。硬件输入的 `view.liveInput` 为 true、`view.systemAudio` 为 false。该字段描述所选来源，媒体会话与处理运行状态由应用分别提供。

可选的 `transport.systemPrevious`、`transport.systemPlayPause`、`transport.systemNext` 使用标准 textButton context，最小尺寸 28 × 28，推荐尺寸 32 × 32，支持版本为 0.12.0。完整播放条的焦点顺序依次为随机播放、上一曲、播放/暂停、下一曲、循环播放、定位，之后是独立的处理启停与输出操作。图标 slots 分别为 `icon.previous`、`icon.play` / `icon.pause`、`icon.next`，沿用应用提供的媒体图形和可访问性名称。`transport.systemPlayPause` 根据系统会话播放状态切换图标；缺少有效系统媒体会话、来源能力不足或平台暂未提供命令时，应用将相应按钮设为 disabled。

`transport.systemSeek` 沿用 linearSlider 的标准 context、60 × 24 最小尺寸与 `linearHorizontal` 呈现。`transport.systemTime` 沿用 label 的标准 context、0 × 16 最小尺寸和 `transport.time` 的时间契约；`presentation: "split"` 将已播放时间与总时长分别放入 `text.primary`、`text.secondary`。`transport.systemShuffle` 沿用 toggleButton 的标准 context，`state.selected` 表示随机播放开启。`transport.systemRepeat` 沿用 textButton 的标准 context与 `icon.repeat` / `icon.repeatOne` 槽，应用根据会话报告的模式切换状态与图标。这四个可选组件均从 0.12.0 起支持。应用按当前媒体会话提供的定位、随机播放与循环播放能力分别设置 enabled；会话切换后刷新所有状态。

皮肤用 `visibleWhen: "view.systemMediaAvailable"` 放置完整系统媒体控制，处理启动/停止继续绑定 `transport.playPause`。Live 布局省略本地 `queue.toggle`、`queue.open`、`library.browseQueue` 与 Up Next 队列区域；音乐库布局保留本地队列操作。编译器只采样 `view.systemAudio` 蕴含 `view.liveInput` 的有效状态，继续验证音乐库歌曲控制和本地队列可达性。

`view.liveInput` 表示当前来源为实时输入。处理是否运行由应用实际输入状态决定。皮肤可通过 `visibleWhen: "not view.liveInput"` 隐藏 previous、next、seek、time、shuffle 和 repeat；音乐库分支仍需提供必需的歌曲控制。`transport.playPause` 在实时输入下执行启动或停止处理，停止系统音频处理后恢复原始系统声音。

`transport.liveSignal` 显示输入名称，`transport.liveStatus` 显示 Effects 实际处理状态及流向，`transport.liveOutput` 显示输出设备。三者均为可选只读 label，使用标准 label context，最小尺寸 0 × 16，无键盘焦点，支持版本为 0.12.0。可选 `transport.liveLevel` 为只读 outputStage，显示真实输出峰值，最小尺寸 60 × 16，无焦点、无交互，支持版本为 0.12.0；它复用 outputStage renderer 与 meter context，沿用 UI tick 平滑电平，停止处理后平滑归零，减少动态效果时静止。输入标签 tooltip 提供完整信号路径、输出峰值及输入错误。既有 Skin API 1 包可省略这些组件，原字段语义保持。

组件目录可为具有专门用途的组件提供可选尺寸覆盖；布局测量优先读取目录尺寸，省略时沿用 renderer target 的通用尺寸。`transport.liveLevel` 使用 60 × 16 最小尺寸和 72 × 20 推荐尺寸，常规 `output.stage` 继续沿用 outputStage 的 180 × 140 最小尺寸。该差异由目录声明，第三方布局沿用同一契约。

#### Live 字段与布局预览

系统音频播放条沿用音乐库的封面、标题、歌手、居中媒体控制与时间进度布局；右侧显示独立的处理启停、处理状态、输出设备和音量。硬件输入使用来源、处理状态与电平、输出设备的监听条。mini 使用封面/标题歌手与处理/音量、媒体控制与状态/设备、时间进度与窗口操作三行紧凑布局。

`transport.playPause` 提供 `icon.stop` 槽。省略该槽的 Skin API 1 包继续使用 `icon.pause`，再回落到 `icon.play` 的材质，并绘制应用提供的 stop 图形。文字按钮使用 Start/Stop，完整操作含义由tooltip和可访问性标题提供。

`MoonwakeSkinTool layout` 和 `snapshot` 可传入 `--live-input` 预览硬件输入，或 `--system-media` 预览完整系统媒体控制（同时设置实时输入状态），与 `--dark-appearance` 等布尔状态组合使用。快照的输入、处理状态与设备使用代表性示例文本，电平使用预览context；该快照用于离线布局验收。

`view.systemMediaAvailable` 蕴含 `view.systemAudio` 与 `view.liveInput`，从应用 0.12.0 起支持。系统媒体可用性由后台读取结果确认。等待结果期间，布局保留上一次已确认的来源与媒体状态，曲名和封面保持显示，来源相关控制暂时禁用；设备、音量、效果与实际输入切换即时响应。有效媒体会话立即确认，空会话经过 200ms 的连续缺失确认，首帧等待上限为 2 秒。确认缺少会话时，Default 在中间显示处理启停、状态、横向电平条与其下方的输出设备，音量位于右侧；确认媒体可用时，中间显示歌曲控制与进度，右侧显示独立处理控制。电平条仅出现在监听布局，暂停媒体保持歌曲布局。Skin Tool 的 `--system-audio` 预览无媒体会话，`--system-media` 预览已识别媒体。底栏内容切换使用 `durations.transportChange`（默认 240ms），旧位置的控件淡出、新位置的控件淡入；位置保持一致的共有控件继续显示。快速反向切换沿用各位置当前的透明度。底栏按应用提供的功能身份、renderer target 和位置匹配共有控件。未设置功能身份的控件沿用 Component ID；相同功能同时出现在多个位置时保留各自组件身份。歌曲播放控制与实时处理启停使用独立身份，本地和系统媒体的同类控制使用对应身份。

同窗口尺寸下的页面和视图切换统一读取 `durations.pageChange`（默认 180ms）。标题、封面、歌词、列表及其他正文，与页面导航和播放条共同参与一次页面交叉淡化，留白与背景也使用同一进度。快速反向切换从当前画面继续；从 Library 返回播放器时，变更前保存的画面覆盖旧、新两侧的内容区域。同一页面内的控件自动隐藏沿用控件浮层的过渡，底栏来源切换继续使用独立的 `durations.transportChange`。`durations.layoutMorph` 保留供既有皮肤 renderer 引用，宿主页面切换统一由 `durations.pageChange` 控制。原生插件编辑器和独立浮层保持自身的绘制与过渡；减少动态效果时即时切换。

## 24. 在线目录与音乐来源

应用 0.13.0 增加可选的 `online` 布局入口及 Settings 的 `sources` 分类。在包内声明这些入口、分类、组件或对应 renderer 时使用 `minAppVersion: "0.13.0"`。原有页面保持所属皮肤；从 View 菜单访问缺少的页面时使用 Foundation。退出后恢复选定皮肤。

| 组件 | Kind | 最小尺寸 | 页面和行为 |
| --- | --- | --- | --- |
| `library.online` | textButton | 68 × 28 | 从曲库或播放器进入在线目录，支持前置 globe 图标 |
| `library.online.toolbar` | onlineCatalog | 460 × 32 | 0.14.0 起可选，承载目录切换、导航和搜索 |
| `library.online.panel` | onlineCatalog | 440 × 248 | online 必需，显示已启用目录的搜索、歌单及所选曲目操作 |
| `settings.section.sources` | textButton | 104 × 28 | 声明 sources 后在每个 Settings 分类可达 |
| `settings.sources.panel` | musicSources | 380 × 240 | sources 分类必需，包含 WebDAV、Extensions 与 Cache |

`musicSources` 的 Cache 页提供可选 renderer slot：`cache.mode`、`cache.preload`（comboBox，回退到 `selector`）和 `cache.status`（label，回退到 `status`）。内部组件 ID 分别为 `musicSources.cacheMode`、`musicSources.preloadCount`、`musicSources.preloadStatus`，由面板布局管理。下拉框最小交互高度 32，宽度沿用字段网格；焦点顺序为缓存策略、预加载数量、缓存容量、刷新、清理。可绑定状态与 comboBox/label 公共状态一致，业务选项和状态文本由应用提供。

0.13 的 Sources 复合组件支持可选的 `heading`、`section`（label）、`navigation`、`action.primary`、`action.secondary`（textButton）及 `notice`（textEditor）。正常尺寸以 navigation 绘制 Folders、WebDAV、Extensions 与 Cache 互斥按钮，应用提供选中状态。紧凑尺寸或未提供 navigation 的皮肤使用 selector。heading、section 回退到 field.label，操作回退到 action，允许选取和复制更新说明的只读 notice 回退到 field.editor。

从 0.14.0 起，`musicSources` 提供两个可选的 textButton 槽位。`action.disclosure` 控制扩展详情的展开按钮，应用在文字左侧绘制展开或收起箭头，`state.selected` 表示已展开。`action.update` 用于本地更新和检查更新，提供 `icon.reload` 和操作文字。发现新版本时，审阅更新的入口采用 `action.primary`。两个槽位均优先回退到 `action.secondary`，再回退到 `action`。

应用 `0.13.0` 支持 `onlineCatalog` 的 `provider`、`query`、`action`、`action.icon`、`action.primary`、`action.secondary`、`heading`、`results` 和 `status`。在组件索引中声明 `query.integrated`、`toolbar.title`、`play.primary`、`entity.heading`、`view.tab`、`section.link` 或 `album.grid` 时，`minAppVersion` 至少为 `0.14.0`。这项要求同样适用于只提供 `library.online.panel` 的布局。

`onlineCatalog` 的可选 `heading`（label）用于空目录页标题和目录返回的歌单名称，省略时回退到 `status`。歌单标题与加载、数量及错误信息分别排版。操作按钮统一使用 `action.icon`（textButton）。仅提供文字操作样式的皮肤可用 `action.primary` 与 `action.secondary` 表达层级，两者均可回退到 `action`。应用提供按钮名称和提示。综合搜索的艺人、专辑和歌曲标题使用 `section.link`（textButton），点击可打开对应分组。播放全部使用 `play.primary`（textButton）。

`library.online.toolbar` 和 `library.online.panel` 各自从所在布局读取样式。工具栏按导航、来源、搜索框、提交、历史和目录侧栏开关的顺序接受焦点。布局已提供 `library.forward` 时，工具栏沿用页面导航；其余布局保留目录内的前进操作。后退、前进使用成对的左右箭头，侧栏开关位于工具栏右端，紧邻窗口操作区。工具栏使用 `provider`、`query`、`action` 和可选的 `toolbar.title`（label）、`action.icon`、`query.integrated`（textEditor）。集成搜索框两端各预留 32 像素供图标使用。省略 `query.integrated` 时按钮排在输入框旁。缺少工具栏时，目录面板内保留整行导航和搜索控件。

歌手与专辑详情共用 `entity.heading`（label）绘制标题，缺省时依次使用 `heading` 和 `status`。`view.tab`（textButton）用于歌手的歌曲、专辑切换及专辑署名入口，缺省时沿用 `action`。歌手页可在 `album.grid` 绑定 `playlistGrid` 样式，复用曲库的卡片、封面和键盘导航。卡片的 `card.summary` 显示发行年份及曲目数，键盘焦点由 `card.surface` 绘制。省略 `album.grid` 或空间不足时，专辑沿用 `results` 列表。

设置布局中，每个分类在内容区使用独立的页标题。外观页先显示皮肤管理，再显示主题方案和强调色，歌词字体与预览位于 Lyrics 子页面。皮肤管理操作位于标题行，列表紧随其后。预览期间由取消和应用操作替换预览按钮。主列表和预览区随窗口宽度伸展，表单可限制单个字段的宽度。分组内的焦点次序与控件的阅读顺序一致。

| 可选分组标题 | 所属分类与用途 |
| --- | --- |
| `settings.audio.playbackHeading` | Audio 播放来源、预设和系统播放 |
| `settings.audio.outputHeading` | Audio 输出设备、音频格式与路由 |
| `settings.plugins.scanHeading` | Plug-ins 扫描格式、位置与任务 |
| `settings.plugins.inventoryHeading` | Plug-ins 已安装插件列表与筛选 |
| `settings.appearance.themeHeading` | Appearance 全局明暗方案与强调色 |

这五个组件均为 0.13.0 起可用的只读 label，最小尺寸为 0 × 16，沿用 label 的文字上下文，跳过键盘焦点。布局可以分别绑定页标题、分组标题和字段标签的 renderer。Sources 对应的两个样式槽是 `musicSources.heading` 和 `musicSources.section`。

`settings.appearance.heading` 和 `settings.plugins.scanStatus` 是可选的 0.13 label。插件扫描分区采用阶段布局时，空闲阶段可以显示状态文字，运行阶段须提供进度及取消操作。`settings.music.directories` 和 `settings.skins.library` 可用 `presentation: "fitRows"` 按实际列表内容分配高度。布局读取各自 renderer 的行高、行距和当前记录数，空列表预留一行。节点的 `minHeight`、`maxHeight` 限定可见区域。内置皮肤列表每行 56 像素，最多显示四行，更多条目在列表内滚动。省略该呈现时继续使用布局声明的高度。

Settings 的分区布局可以使用 `view.settingsTaskActive` 切换初始与运行阶段。Music、Plug-ins、Loudness 在初始阶段分别提供 Scan now、Scan 和 Analyze library，运行期间提供对应的取消操作。Appearance 在普通阶段提供 Preview，预览阶段同时提供 Apply 和 Cancel preview。分区采用阶段切换时，每个生效的布局根都须提供当前阶段可到达的动作。使用断点分别声明闲置与运行布局时，只需在相应根中放置该阶段的动作。0.12 布局继续按原有的必需动作规则验证。开发目录预览期间由应用禁用 Apply。`view.customAccent` 可用于在当前颜色为自定义值时显示编辑入口。这些条件均适用于 0.13.0 及以上的 Settings 布局。`settings.skins.error` 可使用 `visibleWhen: "view.skinError"`，错误出现时展开，重试成功或关闭错误后收起。`settings.about.notes` 可使用 `visibleWhen: "view.releaseNotesAvailable"`，发布说明有内容时展示。条件为 false 的节点连同对应布局间距一起收起；状态变化后应用重新计算布局。发布说明有内容时，About 分区须提供可见的 `settings.about.notes`。

`musicSources` 和 `onlineCatalog` 可在 `action.icon` 指定 textButton renderer，`visualizer` 使用 `plot.icon`。按钮提供 `icon.name` 和 `icon.path`，皮肤应将图形居中并绘制单层焦点反馈。动作名称由应用提供。未指定图标样式时，面板使用原有 `action` 或 `plot.focus` 文字按钮和文字宽度。来源面板提供 parentFolder、folderAdd、folderOpen、folderRemove、edit、globe、externalLink、import、scan、stop、more 和 reload。连接表单的 Save、Test connection、Browse，安装确认的 Install、Cancel，以及 Clear unused audio、Enable／Enabled 保留文字。在线目录使用 search、history、back、previousPage、nextPage、song、album、play、queue、favourite、playlistAdd、more、import、reload、settings 和 loadMore。

online 布局提供 `player.open`、`settings.open`、`app.status` 以及常规播放条；`view.navigationCanGoBack` 为 true 时提供 `library.back`，返回实际访问的上一页。Live 输入沿用其他播放页的传输控件规则。内置布局将来源入口排列在 Music Folders 后，四个新组件均使用唯一正数 `focusOrder`。每个复合面板内的焦点按表单、结果、分页与动作顺序移动。

| Target | Slot 与 renderer 类型 |
| --- | --- |
| musicSources | field.label → label，field.editor → textEditor，selector → comboBox，action → textButton，enabled → toggleButton，items → table，progress → progressBar，status → label |
| onlineCatalog | provider → comboBox，query → textEditor，action → textButton，results → table，status → label |

`musicSources.enabled` 样式槽用于扩展启用和目录自动扫描开关。`state.selected` 表示该选项已开启，`state.enabled` 表示此刻可以操作。扩展关闭时，启用按钮文字为 `Enable`。启用后文字变为 `Enabled`，按钮使用选中态配色。再次点击即可关闭扩展。

已选扩展的“…”菜单提供可勾选的 `Allow HTTP` 动作，勾选状态来自该扩展保存的权限。菜单使用当前布局的 popupMenu renderer，勾选、焦点和禁用状态沿用菜单样式。扩展操作菜单在后台任务期间禁用，检查待安装包时收起。动作名称和权限语义由应用持有；扩展操作按钮的提示说明 `HTTP traffic is not encrypted. Enable only for a trusted extension.`。此选项适用于该扩展的请求及其返回音频 URL，HTTPS 继续校验证书。

两个 target 的 `controlStyle.padding` 取 0–24 逻辑像素，`itemGap` 取 0–12。菜单、提示与滚动条使用当前布局的 ancillaryStyles。应用持有表单与密码，密码字段只显示掩码；切换此页时直接更新布局。

## 25. 音频分析视图

应用 0.13.0 起，Listening 和 immersive 可在 `listeningViews` 中声明 `visualizer`。声明 `player.view.visualizer`、`visualizer.view` 或 `visualizer` renderer 的包须设置 `minAppVersion: "0.13.0"`。macOS 的 View → Visualizer 菜单打开分析页。当前皮肤缺少该视图时，应用在本页使用 Foundation，返回 Deck 后恢复当前选择。 Default 自带 Artwork、Lyrics 与 Visualizer 页面，三个页面共用 Player 返回入口的箭头、文字及交互样式，位置保持在页头左侧，尺寸为 84×32。Tape Machine 在其深色场景中使用同一返回样式的深色版本。第三方皮肤可按自身视觉设计设置该入口，并保持其可见性与键盘可达性。

`visualizer.view` 最小尺寸为 840 × 440，建议尺寸为 940 × 480。主页面默认包含四种图表，可添加同类实例、复制、删除和改变图种。面板按可用尺寸及坐标文字的实际最小尺寸自动排布，剩余空间不足时使用宽度稳定的滚动区域。每个浮窗独立约束客户区。节点使用唯一正数 `focusOrder`。工具栏的焦点依次经过添加、冻结、清除、窗口操作和观察点切换按钮，跳过已收起的操作。各面板按当前顺序访问设置和展开按钮。Escape 返回面板布局。每个交互 slot 使用所属布局解析出的 renderer 绘制焦点。

可选公共组件 `visualizer.toolbar`（kind 与 renderer 均为 `visualizer`）将图表操作和采集状态置于布局指定位置。最小尺寸 350 × 32，建议 416 × 32，通过正数 `focusOrder` 参与键盘顺序。按钮继承当前工具栏的 toolbar slots 和弹出菜单样式。页面冻结状态来自该页的实例集合。

各面板和独立窗口通过 Options → Signal source 选择观察点，选择随布局保存。工具栏的信号源菜单只切换当前页的面板。按钮显示该页共用的观察点，多种信号并列时显示 `Mixed`。空间不足时，工具栏收起此按钮。

| 按钮与图表标题 | Signal source 菜单项 | 采集位置 |
| --- | --- | --- |
| `Input` | Input before processing | 处理前的源声道 |
| `Master` | Master output（默认） | 混音与效果处理后的主总线，保留混音布局，位于监听处理之前 |
| `Monitor` | Monitor output | 监听渲染后的设备输出声道 |

例如，用耳机监听 7.1.2 混音时，`Master` 可选 10 个声道，`Monitor` 可选 2 个声道。切换观察点时保留本面板的冻结开关和声道设置，其他面板继续显示原有的历史与峰值。

每个面板和浮窗在 Options → Panel channels 中独立选择声道或声道对，应用按索引保存选择。标签跟随当前观察点的声道布局。超出布局的索引会保留，图表提示该声道不可用。声谱图、频谱和波形支持两路原始信号、Mid/Side，以及单独的第一路、第二路、Mid、Side。M=(L+R)/2，S=(L−R)/2。单声道源默认显示一路信号。声像绘制需要两个声道，使用所选声道对的原始信号。

在 `visualizer.view` 上指定 `presentation: "plotsOnly"`，组件的整个高度用于可增删的图表面板。此呈现要求同布局提供 `visualizer.toolbar`；沉浸模式可随导航一起隐藏工具。省略 presentation 时，组件自带操作栏。Default 把工具放入 Listening 和 immersive 的导航，把曲名与歌手放入底部播放条。Foundation 可单独使用原有自含视图。上述组件与呈现适用于最低版本 0.13.0 的包。

| Slot | Target | 用途 |
| --- | --- | --- |
| plot.surface | surface | 图面背景 |
| panel.insertion | surface | 可选的停靠预览与分隔线样式；bounds 为预览区域或分隔线绘制区域，支持 hover、focused、dragging、enabled 状态 |
| plot.title | label | 图面标题，独立窗口同时标注当前观察点 |
| plot.axis | label | 单位、坐标、能量色标和相关系数 |
| plot.focus | textButton | 放大和恢复的文字动作 |
| plot.icon | textButton | 可选的紧凑图标，使用 icon.path 绘制 expandPlot、restorePlot |
| plot.options | textButton | 可选的图表设置图标，使用 more。缺省时使用 plot.focus 文字动作 |
| toolbar.actionIcon | textButton | 可选的工具栏图标，使用 add、reload 和 openWindow。按钮的名称和提示由应用提供 |
| toolbar.window | textButton | 返回窗口或独立工具栏的窗口动作。普通页面的窗口管理入口收纳于添加菜单，缺省时沿用 toolbar.clear |
| toolbar.freezeIcon | textButton | 可选的冻结图标，用 pause 绘制。选中态表示当前页全部面板已冻结 |
| toolbar.freeze | toggleButton | 文字版冻结开关，省略 toolbar.freezeIcon 时使用 |
| toolbar.clear | textButton | 清除历史及切换 Input / Output 的文字按钮样式 |
| toolbar.selector | comboBox | 保留的兼容绘制槽；声道选择由各面板 Options 菜单提供 |
| toolbar.status | label | 当前观察点的声道数、分析采样率、可用性和采集中断状态 |
| toolbar.track | label | 内嵌视图工具栏左侧的单行曲名与歌手。完整文本由 tooltip 提供。旧布局可继续使用外部曲目信息组件；省略本 slot 时，内嵌工具栏只显示操作和状态 |

添加菜单按图种提供“当前页”和“新窗口”两个目的地。拖动面板标题至另一面板的左、右、上、下边缘，可在该区域建立横向或纵向分割；拖至整个画布的边缘，可建立外层分割。半透明预览显示停靠区域。分隔线默认隐藏，悬停、拖动分隔线或拖动面板时显示，键盘聚焦时保留焦点提示。拖动分隔线调整比例，方向键连续微调，双击恢复等分。分隔线具备滑块辅助功能与最小 8 逻辑像素的命中区域；命中区域独立于皮肤的 `itemGap`，面板间距继续按皮肤定义计算。

初始排列由可用空间和图表最小尺寸决定。布局编辑后，窗口缩放保留分割关系和比例；空间不足时提供滚动。布局和比例随会话保存，单图放大后可返回原排列。自定义布局中复制面板会在原面板右侧创建副本，删除面板会合并空分区。拖到窗口外释放时，应用先打开独立窗口，再从原页移除面板，保留图种、显示选项和冻结画面。Escape 取消当前拖动，页边缘拖动会滚动画布。

`controlStyle.padding` 与 `itemGap` 取 0–24 逻辑像素，`traceWidth` 取 0.5–6 逻辑像素。`gridColour`、`leftColour`、`rightColour` 分别设置网格、第一路和第二路信号颜色，`energyLow`、`energyMid`、`energyHigh` 定义声谱图的三级连续渐变。所有颜色接受颜色 token。单位与采样含义由应用定义，皮肤通过只读图形显示分析结果。

频谱与声谱图的 `Frequency limit` 菜单提供 2、10、20 kHz 固定上限及 `Full range (Nyquist)`。全频段模式按实际分析采样率的一半设置上限：48、96、192 kHz 分别显示至 24、48、96 kHz；坐标、频带、历史图像和峰值保持共用该上限。冻结图表继续使用冻结帧的采样率，恢复实时显示后跟随当前采样率。频率范围随面板设置保存。

图表根据面板尺寸和皮肤字体调整刻度间距。线性轴最多显示四个主间隔。对数和 Mel 频率轴使用 1、2、5 系列的主要频点。频率轴优先保留频段端点，时间轴标注秒或毫秒，波形与 XY 绝对标尺使用 FS 幅度单位，频谱及瀑布图使用 dBFS。扇形图按照检测方式标注能量或幅度百分比。Polar Level 按半径标尺显示百分比或 dBFS。三维瀑布的标尺随视角选边，曲面遮挡后方网格和刻度线。标签优先放在曲面外侧，空间不足时省略。

明暗主题切换和页面切换保持采集连续。播放器窗口显示期间，已配置的图表持续采集。切到 Lyrics 等页面时，后台继续保存历史与峰值，隐藏图表暂停绘制和定时快照。返回分析页面后显示期间记录的数据；历史长度仍受各图表的时间范围限制。移除全部工作区图表，或主窗口真正隐藏、最小化后，采集按独立图表窗口的可见性启停。

声谱图的时频图和三维瀑布共用 1024 个频带。History 可选 5、8、15、30 或 60 秒。三维瀑布按频率、时间和电平形成连续曲面，最多展示 512 层。合并相邻时间列时逐频带保留峰值。实测电平决定曲面高度，局部平滑只作用于着色和光照。View angle → Time across 将时间轴转至横向。

频谱的 Linear、Logarithmic 和 Mel 连续曲线均使用 1024 个频带，绘制时按物理像素保留局部极值及其原始位置。切换至 Discrete bands 后，可用 Frequency bands 选择 32、64 或 128 个频带。主分析窗使用 4096 点 FFT，Hann 窗重叠至少 50%。每秒发布 30 行，行内按线性功率平均，峰值保持逐窗更新。Logarithmic 和 Mel 实时曲线在低频区混合 16384 点长窗分析结果。

频谱和声谱图各自保存 Band measurement。Scale default 在 Linear 和 Logarithmic 下选择 Peak，在 Mel 下选择 Energy。Peak 取频带内最大谱峰功率。RMS 对频点功率加权取平均，再以均方根幅度显示。Energy 汇总带内功率，并按 Hann 窗等效噪声带宽归一化。Mel 刻度采用 `2595 log10(1 + f/700)`，RMS 和 Energy 使用等 Mel 间距的三角滤波器。频谱峰值保持使用本实例的频带计算方式。

声谱历史以 2049 个单边 FFT 频点保存，零码表示静音或低于 −160 dBFS 的频点，1–255 码以约 0.630 dB 的间隔覆盖 −160 至 0 dBFS，范围内最大舍入误差约 0.315 dB。超过 0 dBFS 的历史频点按 0 dBFS 保存；实时谱使用原始浮点功率。切换色系、刻度或频率上限时，可重新投影当前冻结帧的历史。

声谱与频谱默认使用 Combined energy，并分别提供 Separate channels 选项。LR 合成在每个频点计算 `(P_L + P_R) / 2`；当 M=(L+R)/2、S=(L−R)/2 时，MS 合成使用 `P_M + P_S`，两者保持相同的物理声道对能量。合成后再按所选方式汇总频带功率；声谱先解码各路历史功率。单路输入显示自身功率。合成频谱的峰值保持先计算每帧合成功率，再记录时间峰值。分声道声谱使用上下分区；分声道频谱使用独立曲线或并列频带柱。排列设置、冻结帧和栅格缓存按实例独立保存。

波形总览在 Clear 后按新采样区间统计峰值与 RMS。清空时跨越边界的区间只保留边界后的数据。频谱和声谱图等待完整的分析窗口。波形总览的 Detection method 可选 Peak 或 RMS。Peak 显示每段采样的最小值和最大值，RMS 以零线为中心显示正负均方根幅度。Sample scope 显示连续原始采样。Overlay channels 在同一区域叠加两路独立波形，Separate channels 分行显示。两种排列均保留各路采样与颜色。

Vectorscope（M/S）在菱形框内绘制采样点，同相信号竖直、反相信号水平，正 Side 指向左侧。XY（L/R）以第一路为横轴、第二路为纵轴，同相与反相分别形成上升与下降对角线。XY 的 Scale → Auto 按观察窗内两路共同的峰值缩放。Absolute 按满量程标注。三维轨迹以两路幅度与时间为轴，近期使用连续采样，更早的轨迹按时间段保留各声道极值和相邻的同步采样，跨空隙时断开。声道轴与方向导线标注所选物理声道的实际名称。

XY 和 Relative level fan 的 Observation window 同时决定当前图表和相关系数的观察时长。其他声像模式用 Correlation window 调整相关系数的观察时长。可选 50、80、100 或 200 ms，默认 80 ms。高采样率下按采样缓存容量限定可选时长。

Relative level fan 取观察窗内的采样，将 Mid/Side 方向按 180° 周期分为 64 个等宽扇区。Energy 将每对采样的 `(L²+R²)/2` 累加到对应扇区，扇区面积与能量成正比。Peak 和 RMS 用半径表示该方向的峰值或均方根幅度。三种方式均以帧内最强方向为 100%。M 对应两路相等，两端标作 Anti 的半扇区共同显示同一个反相方向。

两种 Polar 共用半圆坐标。L 和 R 分别位于中线两侧 45°，两端 Anti 共同表示等幅反相方向。

- M/S 的横坐标为 (R−L)/2，纵坐标为 (L+R)/2。Polar Sample 将下半平面内的向量旋转 180°，沿所得方向以两声道采样绝对值中的较大值作为半径。
- 两种逐点图分别保存 Scale，默认 Auto。Auto 用采样到达时的参考峰值归一化坐标，以百分比显示。两路共用一个参考峰值，随输入峰值立即上升，最高为满量程，按约 0.55 秒的半衰期回落。Absolute 以满量程为边界，M/S 标注 FS，Polar Sample 标注 dBFS。
- 逐点图按物理像素落点，同一像素保留最亮的点。Persistence (half-life) 设置余辉半衰期，可选 100、250、450 或 900 ms。Polar Sample 默认 450 ms，M/S 默认 900 ms。旧点留下微弱轨迹。任一声道采样绝对值超过 1 时，沿采样方向在菱形边界或半圆外沿标记过载。Clear 清除轨迹和标记。切换标尺或调整绘图区大小时，用近期采样重新绘制。
- Polar Level 根据短窗内两路电平的比例和左右采样乘积之和的符号确定方向。Peak 取每路 10 ms 窗内峰值。RMS 取每路约 1/30 秒内全部采样的均方根。Envelope 对每路采样做包络跟踪，再取 10 ms 窗内峰值，起音 10 ms、释放 150 ms。每个完整检测窗更新一次方向。亮线保留各方向的峰值轮廓，填充跟踪近期声像。
- Polar Level 的 Radius scale 默认使用 Relative。每个检测窗根据两路检测值的平方均值更新所有方向共享的参考功率，指数平滑时间常数为 0.72 秒。稳定信号的幅度每提高 20 dB，半径约增至原来的 1.26 倍。当前功率高于近期参考时，轮廓向外扩展，最大半径为 100%。相邻方向平滑过渡。信号移开后，外轮廓半径约每 12 秒减半，填充半径约每 3 秒减半。百分比表示显示半径。选择 Linear (dBFS) 可读取绝对幅度，两路检测值的平方均值开方后作为半径，外轮廓与填充分别按每秒 24 dB 和 48 dB 释放。
- 同一实例的两种 Polar 模式共用其历史与单调计时。Freeze 保持画面；恢复时从当前显示间隔继续。Clear 仅清理该实例；实时实例在通道、采样率或数据连续性变化时重置相应历史。

每幅图可以独立选择 Theme、Monochrome、Ice、Ember、Violet、Inferno、Viridis 或 Phosphor。Inferno 与 Viridis 使用原作者发布的 CC0 色表；声谱图在显示范围最低 8% 内衔接画布底色，浅色画布中的曲线与三维细线使用较深的同色系颜色。

两个三维视图支持拖动旋转、滚轮缩放，设置菜单提供正视、俯视、侧视及复位。每个面板和浮窗分别保存图种、显示选项、相机、冻结帧与 Clear 边界。相同图种可存在多个实例。浮窗的标题与选项使用当前浮窗上下文解析的 plot slots 和菜单样式，置顶只作用于当前窗口。位置、大小、设置与实例身份会保存，应用启动时由用户选择重开浮窗。

分析器采集当前观察点的实际声道并计算 FFT，按声道选择保留最多 60 秒的历史。声道和模式相同的实例共享不可变快照。频谱峰值在分析 worker 内按实例配置投影每个有效分析帧。隐藏图表会暂停其绘制；窗口可见时，主页面已配置的图表仍在后台记录。主窗口隐藏或最小化后，采集取决于独立图表窗口是否可见；删除面板或关闭窗口会释放对应订阅。单实例 Freeze 与 Clear 保持其它实例的显示状态；修改范围或配色会重新投影本实例的有效历史。

## 26. 歌词页的封面背景

`artwork.ambience` 是只读 artwork 组件。声明它的皮肤需设置 `minAppVersion: "0.13.0"` 或更高。它使用 `ambience` 呈现，最小尺寸为 0 × 0，布局通过节点的尺寸或 anchors 分配空间。组件接受鼠标穿透并跳过键盘焦点序列。

在 Listening 和 immersive 的根 stack 中，将背景放在页面内容之前，四个 anchors 设为 0，`visibleWhen` 设为 `view.listeningView == 'lyrics'`。让标题栏与播放条所在的布局容器使用透明 surface，就能让同一张背景贯穿整个页面。Mini 可独立声明紧凑布局。完整第三方示例的两个歌词入口展示了此结构。

`frame.background` 指定无封面时的底色。renderer 的 `image-ambience` 根圆角矩形指定模糊图像的边界、圆角和透明度；`frame.overlay` 可绘制随主题变化的半透明遮罩。应用提供已准备的小图，按 cover 填充并预留少量移动余量，仍裁切在声明的边界内。播放时以约 15 Hz 驱动缓存图像的缓慢平移和旋转；暂停、隐藏或启用减少动态效果后停止位移，恢复时接续原有位置。此运动使用独立的装饰动画时钟，不参与音频或歌词同步。换曲按照 `durations.pageChange` 淡化，减少动态效果时立即切换。皮肤可以复用 Foundation 提供的 `artwork.ambience` 样式。歌词页的清晰封面可使用 `artwork.lyricsCover` 和 `contain` 呈现：封面保留原始比例与四角，比例留白处透出整页背景。歌词行沿用 `line.text` 的选中与普通文字样式，边缘使用透明度遮罩与图像混合。

Default 的 Artwork 与 Lyrics 页面使用封面生成的氛围图铺满窗口，导航、歌词区和播放栏共用该图。macOS 在既有后台任务中使用系统 Core Image 完成封面叠层、形变与模糊，保留独立的原始封面；其他平台及原生渲染失败时使用 JUCE 静态模糊回退。内置 `*LyricsVeil` 与 `*LyricsReaderVeil` 样式保持透明；浅色主题采用固定背景强度，深色主题依据缓存亮度限制整图强度，分别匹配其文字颜色。文字通过同排版的轻微偏移文字层形成贴字阴影，线性图标使用对应路径副本。阴影沿用字体、逐字动画、路径和透明度状态，范围限于字形与图标轮廓附近。第三方皮肤仍可按自身设计使用 `frame.overlay`。

## 27. 桌面聆听与设置

### 桌面聆听入口

macOS 的 View 菜单提供桌面歌词、解锁与分析视图；Playback 菜单提供播放操作与当前歌曲视频，Help 菜单提供更新检查。持久化配置集中在应用 Settings。桌面歌词使用独立 `lyrics.desktop` 样式、可选的 `desktop.content` 和共享歌词文档；窗口尺寸、显示行数、字体与透明度属于显示偏好。歌词选项与 mini 播放器选项提供对应入口。菜单栏和全局快捷键在应用 Settings 的 Appearance → Menu Bar、Shortcuts 分区配置，使用当前皮肤控件。

### 日常聆听设置分区

`settingsSections` 包含 `playback`、`lyrics`、`menuBar`、`shortcuts`、`about`。对应导航组件为 `settings.section.playback`、`settings.section.lyrics`、`settings.section.menuBar`、`settings.section.shortcuts`、`settings.section.about`，kind 为 `textButton`，支持 normal、focused、selected、disabled 状态。内置导航提供 Playback、Audio、Music Sources、Plug-ins、Appearance、Shortcuts、About & Updates 七个顶级组。Audio 展开 Channel Strip 与 Loudness；Appearance 展开 Lyrics 与 Menu Bar。Appearance 页面管理皮肤、主题和强调色。Lyrics 页面依次显示 Player Lyrics 与 Desktop Lyrics；Desktop Lyrics 的 Show desktop lyrics 位于字体和尺寸控件之前，窗口选项位于编辑器之后。Menu Bar 页面提供显示开关、Caption 和固定 Caption width。原生桌面歌词设置入口定位到 Lyrics 页的桌面显示开关，菜单栏设置入口打开 Menu Bar 页。各分区内容进入可滚动区域，分类导航先于表单控件取得焦点。Foundation 提供完整分区。

配置控件属于普通 Skin API 类型，沿用所在布局的 renderer。所有标签与可访问性名称由应用提供。表单支持键盘导航，快捷键录制在失焦、离开快捷键页或按 Esc 时取消。以下控件均为 API 1 的可选组件；交互控件支持 focused 和 disabled，按钮与勾选项还支持 selected，标签表示只读信息。

| 组件 ID | kind | 可访问性名称 | 最小尺寸 |
|---|---|---|---|
| settings.playback.heading | label | Playback | 64×20 |
| settings.lyrics.heading | label | Lyrics | 64×20 |
| settings.shortcuts.heading | label | Shortcuts | 64×20 |
| settings.about.heading | label | About Moonwake | 64×20 |
| settings.playback.modeLabel | label | Song transition | 64×20 |
| settings.playback.mode | comboBox | Song transition | 140×28 |
| settings.playback.overlapLabel | label | Overlap | 64×20 |
| settings.playback.overlap | linearSlider | Overlap | 140×28 |
| settings.playback.tempoLabel | label | Maximum tempo adjustment | 64×20 |
| settings.playback.tempo | linearSlider | Maximum tempo adjustment | 140×28 |
| settings.playback.status | label | 由当前状态提供 | 64×20 |
| settings.desktop.lyricsHeading | label | Desktop Lyrics | 64×20 |
| settings.desktop.visible | toggleButton | Show desktop lyrics | 64×28 |
| settings.desktop.pinned | toggleButton | Keep above other windows | 64×28 |
| settings.desktop.locked | toggleButton | Lock position and size | 64×28 |
| settings.desktop.clickThrough | toggleButton | Pass clicks through to other windows | 64×28 |
| settings.desktop.fontLabel | label | Font | 64×20 |
| settings.desktop.font | comboBox | Font | 140×28 |
| settings.desktop.preview | lyrics | Desktop lyrics preview | 240×160 |
| settings.desktop.sizeLabel | label | Text size | 64×20 |
| settings.desktop.size | linearSlider | Text size | 180×28 |
| settings.desktop.lineSpacingLabel | label | Line spacing | 64×20 |
| settings.desktop.lineSpacing | linearSlider | Line spacing | 180×28 |
| settings.desktop.lineSpacingValue | label | 当前 pt 值，待解析时显示 Auto | 48×20 |
| settings.desktop.reset | textButton | Follow Skin | 28×28 |
| settings.desktop.opacityLabel | label | Opacity | 64×20 |
| settings.desktop.opacity | linearSlider | Opacity | 140×28 |
| settings.desktop.linesLabel | label | Visible lines | 64×20 |
| settings.desktop.lines | comboBox | Visible lines | 140×28 |
| settings.desktop.translation | toggleButton | Show translation | 64×28 |
| settings.desktop.romanization | toggleButton | Show romanization | 64×28 |
| settings.menuBar.heading | label | Menu Bar | 64×20 |
| settings.menuBar.enabled | toggleButton | Show Moonwake in the menu bar | 64×28 |
| settings.menuBar.captionLabel | label | Caption | 64×20 |
| settings.menuBar.caption | comboBox | Caption | 140×28 |
| settings.menuBar.widthLabel | label | Caption width | 64×20 |
| settings.menuBar.width | linearSlider | Caption width | 140×28 |
| settings.menuBar.status | label | 由当前状态提供 | 64×20 |
| settings.shortcuts.playPauseLabel | label | Play / pause | 64×20 |
| settings.shortcuts.playPause | textButton | Play / pause | 28×28 |
| settings.shortcuts.playPauseClear | textButton | Clear | 28×28 |
| settings.shortcuts.previousLabel | label | Previous track | 64×20 |
| settings.shortcuts.previous | textButton | Previous track | 28×28 |
| settings.shortcuts.previousClear | textButton | Clear | 28×28 |
| settings.shortcuts.nextLabel | label | Next track | 64×20 |
| settings.shortcuts.next | textButton | Next track | 28×28 |
| settings.shortcuts.nextClear | textButton | Clear | 28×28 |
| settings.shortcuts.mainLabel | label | Show Moonwake | 64×20 |
| settings.shortcuts.main | textButton | Show Moonwake | 28×28 |
| settings.shortcuts.mainClear | textButton | Clear | 28×28 |
| settings.shortcuts.lyricsLabel | label | Show / hide desktop lyrics | 64×20 |
| settings.shortcuts.lyrics | textButton | Show / hide desktop lyrics | 28×28 |
| settings.shortcuts.lyricsClear | textButton | Clear | 28×28 |
| settings.shortcuts.defaults | textButton | Restore defaults | 28×28 |
| settings.shortcuts.status | label | 由当前状态提供 | 64×20 |
| settings.about.version | label | 由当前状态提供 | 64×20 |
| settings.about.weekly | toggleButton | Check for updates weekly | 64×28 |
| settings.about.check | textButton | Check now | 28×28 |
| settings.about.status | label | 由当前状态提供 | 64×20 |
| settings.about.notes | textEditor | Release notes | 240×64 |
| settings.about.release | textButton | Official releases | 28×28 |
| settings.about.download | textButton | Download update | 28×28 |
| settings.about.privacy | textButton | Privacy Policy，0.14.0 起可选，打开独立的隐私政策窗口。内置布局焦点顺序为 496，紧邻 Licences 之前 | 88×28 |
| settings.about.licences | textButton | Licences，0.14.0 起可选，打开独立的第三方许可列表 | 88×28 |
| settings.playback.overlapValue | label | 对应滑块的当前数值与单位 | 48×20 |
| settings.playback.tempoValue | label | 对应滑块的当前数值与单位 | 48×20 |
| settings.desktop.sizeValue | label | 对应滑块的当前数值与单位 | 48×20 |
| settings.desktop.opacityValue | label | 对应滑块的当前数值与单位 | 48×20 |
| settings.menuBar.widthValue | label | 对应滑块的当前数值与单位 | 48×20 |

设置页中的明确动作采用现有图标：快捷键编辑为 `edit`，清除为 `close`，恢复和检查更新为 `reload`，官方页面为 `externalLink`，下载为 `import`。`iconPresentation` 为 `only`，点击区域最小 28×28，内置布局为 32×32。应用提供完整操作名称与 tooltip。快捷键组合通过以下只读标签显示；录制期间显示输入提示，按钮的 selected 状态对应正在录制。

| 组件 ID | kind | 最小尺寸 |
|---|---|---|
| settings.shortcuts.playPauseValue | label | 96×24 |
| settings.shortcuts.previousValue | label | 96×24 |
| settings.shortcuts.nextValue | label | 96×24 |
| settings.shortcuts.mainValue | label | 96×24 |
| settings.shortcuts.lyricsValue | label | 96×24 |

### 日常操作的状态与布局一致性

页面导航、窗口标题及分组标题使用 Title Case，例如 Player Lyrics、Desktop Lyrics、Menu Bar、Music Sources、About & Updates。说明、错误和复选框句子使用 sentence case；品牌、缩写和用户内容保留原写法。应用拥有可见文案和可访问性名称，组件 ID 与持久化键保持稳定。

新增的历史、空态恢复和通知操作控件保持可选，使用应用拥有的可访问名称；图标按钮提供 tooltip。交互控件沿用 normal、hover、pressed、focused、disabled 状态，单层焦点反馈使用所属布局 renderer。旧包省略新入口时继续使用已有键盘、上下文菜单与导航行为。

`library.overview.history` 与 `library.search.history` 使用现有本地历史；在线目录内部 `online.history` 使用在线历史，恢复来源、目录提供方、查询与搜索分组。历史菜单提供单项删除、清空及记录开关。`online.changeSearch` 仅在当前搜索成功且结果为空时出现，点击后聚焦并选择查询；加载及失败状态沿用状态栏和重试操作。两者复用 `onlineCatalog` 的 `action.icon`、`action.secondary` 与 `action` slots，内部焦点依次经过查询、历史、搜索和结果区。

`settings.desktop.font` 与主歌词设置复用同一编辑器，偏好独立保存。字体、绝对 pt 字号、绝对 pt 行间距、Follow Skin、翻译与读音开关采用相同的排列、保存行为和预览。默认布局依次提供恢复按钮，字体、字号与行距一行，翻译与读音一行，以及整行预览。桌面窗口的显示、置顶、位置锁定、鼠标穿透、透明度和可见行数放在共用编辑器之后，作用于桌面窗口；重置外观保留这些配置与注释开关。可选 slots 为 `font.search: textEditor`、`font.list: table`；省略时使用所在皮肤的同类通用 renderer。`settings.desktop.preview` 与主歌词预览使用相同的文档 renderer，提供可选 label slots：`line.text`、`line.translation`、`line.romanization`、`empty.title`、`empty.detail`。预览响应字体、字号、间距与注释开关，支持滚轮和键盘浏览，定位播放始终关闭。该控件声明唯一正数 `focusOrder`，键盘浏览入口位于注释开关之后。桌面窗口的正文与底板见[阅读样式](READING.md)。

WebDAV 表单标明必填 Name 与 Server，测试、浏览和保存保持文字操作。未保存编辑按连接保留在内存，切换连接恢复对应草稿；保存后进入目录浏览，再选择导入。正在测试或浏览时修改连接参数会取消该请求并清除旧结果。凭据继续使用现有安全存储路径。
