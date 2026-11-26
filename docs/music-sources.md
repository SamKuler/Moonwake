# 音乐来源与输出分析

## 添加外部来源

在 macOS 的 View → Music sources，或 Settings → Music sources 中选择 Extensions。初次安装时目录为空。Import extension 打开本地 JavaScript 文件，检查页显示作者、版本、提供方和动作。选择 Install，再打开 Enabled。Replace 检查新文件并保留一版可回退的脚本，Roll back 恢复前一版。

每个提供方分别选择 Catalogue source 和 Playback source。音质来自所选播放扩展。Moonwake Source API 1 可声明搜索、歌单、详情、歌词、封面和播放地址解析。兼容脚本按其声明提供播放和内容动作；搜索及歌单来自 API 1 目录。两份扩展配对时须使用相同的提供方和稳定曲目 ID。兼容播放脚本需要目录声明 details 并提供相应曲目元数据。实际能否访问曲目取决于导入扩展和服务授予的权限。[扩展协议与数据格式](music-source-api.md)

在 Library → Online 或 View → Online catalogue 选定目录，输入关键词后点 Search。选中结果后可播放、加入队尾，或打开来源提供的公开链接。输入歌单链接或标识后点 Preview playlist；上一页、下一页可查看各页条目。Save as new 导入全部可访问条目，保留顺序和重复曲目。再次预览同一歌单可选 Update playlist，曲库中的 Refresh from catalogue 也可按已保存的来源更新。高度较小的面板在 Actions 菜单中提供曲目与歌单操作，翻页按钮仍位于表格下方。Back 返回进入目录前的页面。

## WebDAV 曲库

在 Music sources → WebDAV 填写连接名称、服务器地址、根路径和凭据。匿名服务器可留空用户名。Test 测试当前表单，Browse 浏览其目录。Save 保存连接；已保存账户的密码留空时沿用系统钥匙串中的凭据，更换服务器或用户名时重新输入。选择目录后点 Open folder 下钻，Up 返回上一级。窄面板在表单与目录之间切换，Edit connection 返回保留的连接草稿。方向键会将选中的条目滚入视野。Import selection 导入所选文件或目录，未选择条目时可导入当前目录，Cancel 可停止进行中的操作。

远程条目使用来源身份存入曲库和队列。M3U8 文件导出适用于全部由本地文件构成的集合。Cache 显示实际音频缓存用量与限额；Clear unused audio 清理当前可释放的缓存。应用重新启动或重新配置解析器后，已有远程曲目可能重新下载。远程封面与歌词沿用当前曲目的手工覆盖和自动查询偏好。

## 输出分析

Listening 中的 Visualizer 显示逻辑输出经过效果链、校准和输出增益后的信号。macOS 也可通过 View → Visualizer 打开。通道选择器列出当前布局中的扬声器名称。

声谱图显示所选通道对的频率能量随时间的变化。频谱取两个通道各自的单边功率再求平均，满幅、对齐 FFT 频点的正弦峰值为 0 dBFS。波形记录各时间段的最小、最大采样值。声像的纵轴为左右同相分量，横轴为差分分量，相关系数范围为 −1 到 +1。

Display 菜单可选择 5、15、30、60 秒历史、频率范围、分贝范围和频谱峰值保持。Freeze 保留当前画面，调整历史长度会改变冻结画面的时间范围。选择其他通道对会恢复实时显示，Clear 开始新的测量。每个面板可独立放大，Escape 恢复四图。打开其他页面、隐藏窗口或进入 Mini 时，应用停止向分析器提交数据。
