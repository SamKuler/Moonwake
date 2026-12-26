# 在线目录、音乐来源与行内封面

Skin API 1 · Moonwake 0.14.0

使用本页新增槽位时，请在清单中将 `minAppVersion` 设为 `"0.14.0"` 或更高。组件 ID 和通用渲染规则见[开发者指南](SKIN_DEVELOPER_GUIDE.md)。

## 图层顺序

`library.online.panel` 与 `library.online.toolbar` 分别使用布局指定的 `onlineCatalog` 样式。`settings.sources.panel` 使用 `musicSources` 样式。每个组件先绘制一次自己的 `layers`，再绘制当前可见区域的底板、封面或登录码，最后由子控件绘制文字和操作。空目录仍显示页面背景。实体卡片和搜索结果共用已有的 `results` 表格样式，专辑网格继续使用 `album.grid`。

下表均为可选槽，放入对应样式的 `slots`。除 `account.prompt` 使用 `label` 外，绘制区域的槽均使用 `surface`。区域底板按各自的实际边界裁切，省略时透出主体。

| 组件 | 槽 | 生效区域 |
| --- | --- | --- |
| `library.online.panel` | `toolbar.surface` | 内嵌工具栏，窄屏时包含换行后的搜索框。使用独立工具栏时，工具栏的 `layers` 决定背景 |
| | `navigation.surface` | 展开的歌单侧栏，包含分类、刷新和列表 |
| | `navigation.divider` | 可拖动分隔区，支持悬停和拖动态。省略时沿用状态文字颜色派生的细线 |
| | `entity.surface` | 歌单、专辑、艺人详情横幅，或综合搜索的艺人和专辑卡片区 |
| | `results.surface` | 表格、实体列表或网格的外框区域。通过 `online.resultsPadding` 留出可见边缘 |
| | `pagination.surface` | 分页或加载更多操作所在的底栏，紧凑布局中随操作移入标题行 |
| | `account.surface`、`account.qrFrame` | 登录提示区和二维码外框。外框在二维码下方 |
| | `account.prompt` | 登录说明文字，省略时沿用 `status` |
| `settings.sources.panel` | `navigation.surface` | 来源标题和分区导航。紧凑 WebDAV 路径行与表单共用底板 |
| | `form.surface`、`cache.surface`、`folders.surface` | 分别用于 WebDAV 与扩展表单、缓存页、本地文件夹页。底板随内容滚动，在视口边缘裁切 |
| | `feedback.surface` | 视口外的任务提示区，包含 `progress`、`status` 和取消操作 |
| `library.tracks`、`library.online.panel` | `thumbnail.placeholder` | 缺图时替换默认占位图，按缩略图轮廓裁切。在线缩略图从页面读取该槽，本地曲库从曲目表格读取 |

例如，下列映射可合入 `onlineCatalog` 样式的 `slots`。引用的样式需由当前皮肤或父包提供。

```json
{
  "toolbar.surface": "surface.searchBar",
  "navigation.surface": "surface.collections",
  "results.surface": "surface.resultsFrame",
  "account.qrFrame": "surface.codeFrame",
  "thumbnail.placeholder": "surface.missingCover"
}
```

## 布局度量

下列键放在 `tokens.json` 的 `metrics` 组内。长度以逻辑像素计，布局时按可用空间限制并取整。原有 `controlStyle.padding` 和 `controlStyle.itemGap` 继续控制边距和间隔。独立工具栏使用自身样式中的水平边距和间隔。

### 在线目录

| 键 | 缺省值 | 可选范围与布局规则 |
| --- | --- | --- |
| `online.toolbarHeight` | 32 | 32–48，受工具栏分配高度和紧凑页剩余空间限制 |
| `online.providerWidth` | 独立工具栏上限 184，内嵌时跟随侧栏 | 独立时为 106–320 的宽度上限，内嵌时为 106–420 的首选宽度 |
| `online.queryWidth` | 420 | 160–760，搜索区域的最大宽度 |
| `online.searchActionWidth` | 32 | 28–56，独立工具栏内搜索及历史按钮宽度。`query.integrated` 的文字左右内缩应覆盖按钮宽度，按钮使用较窄一侧的可用空间 |
| `online.sectionGap` | 16 与三倍 `itemGap` 取较大值 | 8–48，至少等于 `itemGap`，同时决定侧栏分隔区宽度 |
| `online.sidebarWidth` | 页面可用宽度的四分之一，限制为 174–248 | 174–420，用户拖动后的偏好优先。双击分隔区恢复皮肤宽度 |
| `online.sidebarRowHeight`、`online.categoryHeight` | 普通行 52，紧凑行 40，分类标题 26 | 行高 32–96，标题 20–48 |
| `online.entityHeight`、`online.summaryHeight` | 92、56 | 大横幅 92–176，普通横幅 50–80。空间不足时切换为简洁标题 |
| `online.entityCardHeight`、`online.albumRowHeight` | 卡片 64，堆叠时 54，列表行 52 | 综合搜索卡片 48–96，专辑与实体列表行 40–96 |
| `online.resultsPadding` | 0 | 0–24，优先保留表头和一行结果 |
| `online.paginationHeight`、`online.pageLabelWidth` | 32、52 | 底栏高 28–48，页码提示宽 40–120。紧凑布局沿用标题行高度 |
| `online.account.gap` | 18 与三倍 `itemGap` 取较大值 | 4–48，二维码和文字之间的距离 |
| `online.account.qrSize`、`online.account.qrPadding` | 208，配置外框时额外留白 6，其余为 0 | 图像首选上限 128–420，外侧留白 0–32 |

登录图像由应用生成，含至少四个模块的白色静区。应用按整数倍放大，最后绘制完整黑白图像。空间紧张时先缩减额外留白，容纳原始码图所需的空间仍不足时保留打开登录页的操作。新增底板与外框槽只接收绘制区域和通用状态，二维码数据、登录地址及授权信息由宿主管理。

### 音乐来源

| 键 | 缺省值 | 可选范围与布局规则 |
| --- | --- | --- |
| `sources.controlHeight`、`sources.labelHeight` | 32、16 | 主控件高 32–48，字段标签高 16–32 |
| `sources.groupGap` | 12 与两倍 `itemGap` 取较大值 | `itemGap`–48，决定分组和列间距 |
| `sources.tabsWidth`、`sources.tabsHeight` | 430、292 | 标签导航最小宽度 360–1200，最小视口高度 220–720。浏览 WebDAV 目录时按工具栏和表格需要的实际高度切换 |
| `sources.pairWidth` | 410 | 字段并排最小宽度 320–1200 |
| `sources.splitWidth`、`sources.connectionWidth` | 920、420 | WebDAV 分栏阈值 640–1800，左侧连接表单宽 320–700。右侧文件区保留至少 320，垂直空间须容纳完整表单 |
| `sources.cacheColumnWidth`、`sources.cacheRows` | 240、5 | 缓存列最小宽度 200–800，并排时还需容纳清理按钮。离线列表显示 1–16 行 |
| `sources.folderToolbarHeight`、`sources.scanStatusHeight` | 跟随控件高度、24 | 文件夹工具栏行高 28–48，扫描提示高 18–48。扫描与取消复用相同位置 |
| `sources.folderListHeight` | 96 | 文件夹列表最小高度 64–320。内容较多时列表可扩展至剩余空间 |
| `sources.feedbackHeight`、`sources.progressSize` | 32、18 | 任务栏首选高度 28–72，圆形进度控件边长 12–36。实际高度须容纳按钮、进度和间隔 |

本地文件夹、WebDAV、扩展和缓存沿用应用的导航顺序、任务状态及编辑内容。嵌入式文件夹页复用 `musicSources` 样式和 `folders` 列表槽。旧版独立音乐设置仍通过 `settings.music.*` 布局。

## 缩略图与链接

应用保留原图和缓存。歌曲行从标题列前端划出一个行高的正方形，正文排版与可点击文字共用剩余区域。在线艺人、专辑和歌单行使用相同的裁切规则。配置 `thumbnail.placeholder` 后，缺图时优先绘制该槽。默认占位图使用 `colors.thumbnail.placeholder` 作为底色、`colors.thumbnail.symbol` 作为图标色，两者分别沿用文字色的 12% 和 80% 透明度系数。

| `metrics` 键 | 缺省值与用途 |
| --- | --- |
| `thumbnail.inset`、`thumbnail.entityInset` | 歌曲行内缩 4，在线实体行内缩 6 |
| `thumbnail.radius`、`thumbnail.artistRadius` | 一般图像圆角取短边的 11%，上限 6。艺人像默认圆形。自定义半径最大为短边的一半 |
| `thumbnail.contain` | 0 表示居中裁切铺满，1 表示完整显示并保留宽高比 |
| `thumbnail.symbolInset` | 默认占位图标内缩短边的 26%。所有缩略图内缩均限制在 0 至短边的一半 |
| `online.linkThickness` | 艺人和专辑文字悬停下划线粗细 0–4，缺省为 1。0 隐藏下划线，文字命中区域保持原样 |

下划线默认使用文字颜色，可在 `colors` 组设置 `online.linkUnderline`。以下示例让结果边框留出 8 像素，同时把艺人像改为圆角方形。

```json
{
  "metrics": {
    "online.resultsPadding": 8,
    "online.sidebarWidth": 216,
    "online.account.qrPadding": 10,
    "sources.pairWidth": 500,
    "sources.folderToolbarHeight": 36,
    "thumbnail.artistRadius": 6,
    "online.linkThickness": 2
  },
  "colors": {
    "online.linkUnderline": "#1861A6",
    "thumbnail.symbol": "#637687"
  }
}
```
