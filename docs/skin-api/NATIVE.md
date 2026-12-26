# macOS 登录面板、菜单栏和视频窗口

Skin API 1 · Moonwake 0.14.0

将下列可选项合入 `tokens.json`。依赖这些外观时，将清单中的 `minAppVersion` 设为 `"0.14.0"` 或更高。各组支持同类型的 `$ref` 和父包继承，详见[开发者指南](SKIN_DEVELOPER_GUIDE.md)。

```json
{
  "colors": {
    "website.toolbar": "#F1F3F8",
    "website.dark.toolbar": "#14192C",
    "website.footer": "#202741",
    "website.origin": "#234170",
    "website.dark.origin": "#D0DDFF",
    "website.status": "#F3F6FF",
    "website.primary": "#335AD4",
    "video.background": "#101526"
  },
  "metrics": {
    "website.toolbarHeight": 48,
    "website.footerHeight": 64,
    "website.padding": 20,
    "website.gap": 10,
    "website.textSize": 13,
    "website.buttonSize": 14,
    "menuBar.tracking": 0.4,
    "menuBar.scrollSpeed": 24,
    "menuBar.lyricEnd": 0.8,
    "video.inset": 12
  },
  "fonts": {
    "website.button": { "families": ["system-ui"], "weight": 600 }
  },
  "strings": { "menuBar.symbol": "music.note" },
  "durations": { "menuBar.pause": 1200 }
}
```

颜色先取当前外观的 `colors.website.light.*`、`colors.website.dark.*` 或 `colors.video.light.*`、`colors.video.dark.*`，再取省略明暗名称的通用值。原生底色与文字按不透明颜色使用。尺寸单位为 macOS 点，取值超出下表范围时按最近的端点绘制。

## 网页登录与歌单导入

提供网页歌单导入的版本使用上方导航栏和下方操作栏。两栏之间的区域留给 WebKit。来源地址、会话保留方式、按钮动作与键盘操作由 Moonwake 提供。皮肤只影响两栏的外观，站点页面、登录二维码与会话数据由 WebKit 和网站管理。

| token | 用途 | 缺省值或范围 |
| --- | --- | --- |
| `colors.website.toolbar`、`colors.website.footer` | 导航栏、操作栏底色 | 系统窗口底色 |
| `colors.website.origin`、`colors.website.privacy` | 站点来源、会话提示 | 系统主、次文字色 |
| `colors.website.status` | 导入状态和操作指引 | 系统次文字色 |
| `colors.website.button`、`colors.website.primary` | 普通按钮、完成按钮的原生边框和底色着色 | AppKit 按钮样式、系统强调色 |
| `metrics.website.toolbarHeight` | 导航栏高度 | 42，范围 38–72 |
| `metrics.website.footerHeight` | 操作栏高度 | 58，范围 48–96 |
| `metrics.website.padding`、`metrics.website.gap` | 两侧留白、项目间距 | 14 和 8，范围分别为 8–32 和 4–20 |
| `metrics.website.textSize` | 会话提示与状态字号，站点来源最小 13 | 系统小号，范围 11–15 |
| `metrics.website.buttonSize` | 操作按钮字号 | 系统标准号，范围 12–15 |
| `fonts.website.status`、`fonts.website.button` | 系统字体字重 | 读取 `weight`，缺省 400，范围 400–700 |

登录面板使用 AppKit 系统字体。为文字或其所在栏提供颜色时，Moonwake 将文字向黑色或白色调整，确保其与底色的对比度至少为 4.5∶1。AppKit 按当前系统外观决定按钮着色、焦点、按下和禁用效果。

## 菜单栏

| token | 用途 | 缺省值或范围 |
| --- | --- | --- |
| `strings.menuBar.symbol` | 当前系统提供的 SF Symbols 名称 | `waveform`，名称不可用时沿用该符号 |
| `metrics.menuBar.tracking` | 文字字距 | 0，范围 −0.5–3 点 |
| `metrics.menuBar.scrollSpeed` | 长标题与缺少时间信息的歌词往返速度 | 30，范围 6–90 点/秒 |
| `durations.menuBar.pause` | 往返滚动时在每端停留的时间 | 1500，范围 0–5000 毫秒 |
| `metrics.menuBar.lyricEnd` | 有时间信息的歌词滚动到句尾时的句内进度 | 0.85，范围 0.5–1 |

例如 `lyricEnd` 取 0.8 时，4 秒长的歌词在 3.2 秒时显示句尾，余下 0.8 秒保持该位置。暂停和跳转跟随播放器的原文歌词时间。可完整显示的文字保持静止。系统开启「减少动态效果」时，长文字由原生按钮静态截断。辅助功能标签和工具提示保留全文。

菜单栏开关、标题或歌词模式和宽度沿用用户在 Settings → Menu Bar 的选择。符号和滚动图像均使用系统模板着色，系统管理字体、高度、选中外观和菜单项。

## 关联视频

`colors.video.background` 控制视频宿主底色，默认黑色。`metrics.video.inset` 控制四边留白，默认 0，范围 0–64，取整后至多为客户区短边的四分之一。换肤时窗口外框保持原位，视频层在剩余区域等比适配。视频画面、播放时钟、音频流选择和全屏切换由播放器和系统管理。
