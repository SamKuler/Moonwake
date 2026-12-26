# 页面、抽屉与 Mini 动效

在 `tokens.json` 中用 `durations` 设置时长，用 `strings` 中的 `motion.*` 键选择缓动曲线和抽屉方向。每个键都可单独覆盖。下例让页面平滑起止，队列与效果浏览器抽屉从底部滑入。

~~~json
{
  "durations": {
    "pageChange": 180,
    "transportChange": 240,
    "panelEnter": 220,
    "panelExit": 140
  },
  "strings": {
    "motion.pageEasing": "easeInOut",
    "motion.transportEasing": "linear",
    "motion.panelEnterEasing": "easeOut",
    "motion.panelExitEasing": "easeIn",
    "motion.drawerEdge": "bottom"
  }
}
~~~

| 动作 | 时长键 | 缺省时长 | 曲线键 |
|---|---|---:|---|
| 页面和内容区交叉淡化 | `durations.pageChange` | 180 ms | `strings.motion.pageEasing` |
| 播放条来源切换 | `durations.transportChange` | 240 ms | `strings.motion.transportEasing` |
| 抽屉进入、自动隐藏控件显示、Mini 和插件机架展开 | `durations.panelEnter` | 220 ms | `strings.motion.panelEnterEasing` |
| 抽屉退出、自动隐藏控件隐去、Mini 和插件机架收起 | `durations.panelExit` | 140 ms | `strings.motion.panelExitEasing` |

`effects.browser.list` 采用 `popover` 呈现时，选择器跟随按钮定位，沿用弹出菜单的淡入和淡出设置。常规抽屉使用 `motion.drawerEdge` 控制方向。

| 动作 | 时长键 | 缺省时长 | 曲线键 |
|---|---|---:|---|
| 弹出菜单打开 | `durations.popupEnter` | 120 ms | `strings.motion.popupEnterEasing` |
| 弹出菜单关闭 | `durations.popupExit` | 80 ms | `strings.motion.popupExitEasing` |
| 滚动条淡出 | `durations.scrollBar.fade` | 220 ms | `strings.motion.scrollBarEasing` |
| 状态消息显隐 | `durations.notice.fade` | 沿用 pageChange | `strings.motion.noticeEasing` |

`durations.scrollBar.delay` 指定开始淡出前的停留时间，默认 900 毫秒，设为 0 时滚动条保持显示。键盘焦点或指针仍在滚动条内时，应用保留其可见性。

状态消息淡入完成后开始计算阅读时间。成功提示停留 3 秒，错误提示停留 6 秒。正文每多一行增加 1 秒，最多增加 5 秒。悬停在正文或关闭按钮上时，消息保持可见。消息和关闭按钮的淡化系数分别乘以各自的布局不透明度，其中包含所有祖先的不透明度。

长消息的 `notice.thumb` 沿正文框右侧移动，轨道与正文框等高。正文框和 `contentBounds` 右边缘之间需要为 `metrics.notice.thumbGap` 和 `metrics.notice.thumbWidth` 预留空间。应用先保留间隔，再将滑块宽度限制在剩余空间内。滑块显示期间，悬停、滚动翻页和动画中的正文框都保留这段间隔与轨道。空间耗尽时隐藏滑块，正文仍可滚动。

曲线使用 JUCE 的 `linear`、`easeIn`、`easeOut` 或 `easeInOut`。省略键或填写未知名称时采用 `easeOut`。时长取 0 到 10000 的整数，单位为毫秒。时长为 0 或系统开启减少动态效果时，应用直接呈现目标状态。动画途中检测到减少动态效果开启时，状态消息和滚动条在下一帧完成过渡，滚动条的空闲等待时间保持不变。

`strings.motion.drawerEdge` 接受 `left`、`right`、`top`、`bottom`，省略或填写未知值时采用 `right`。抽屉沿指定边进入和退出，展开位置由布局决定。连续开关时从当前画面反向移动，按剩余距离缩短时长。退出期间，抽屉仍在可见区域拦截指针。页面切换保持窗口外框，Mini 展开与收起沿用皮肤声明的窗口尺寸。

## 渲染器进入动画

布局背景、普通控件和复合槽通过渲染器的 `transitions` 声明进入动画。每次成功切入布局入口后，每个渲染实例首次绘制时触发一次 `workspaceEnter`。同一入口内的窗口缩放和重绘沿用当前进度。

选择预览或重新载入开发目录会创建新的预览会话。初始页面的各渲染实例各触发一次 `previewEnter`。同一帧触发两种进入动画时，各自的属性同时过渡，共同属性使用 `previewEnter` 的起点、时长和曲线。确认预览沿用当前会话，取消时恢复原会话。减少动态效果期间触发的进入动画直接完成。

进入动画的 `from`、属性类型和缓动规则见[开发者指南第 14 节](SKIN_DEVELOPER_GUIDE.md#14-动画)。
