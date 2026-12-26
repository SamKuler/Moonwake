# Moonwake 界面本地化

在 **Settings → Appearance → Language** 或 **设置 → 外观 → 语言** 切换语言。macOS 的 **View → Language**（**显示 → 语言**）也有相同的选项，可用于没有语言控件的旧皮肤。

## 偏好与回退

应用将 `system`、`en` 或 `zh-Hans` 保存到 `DesktopPreferences.xml` 的 `language` 属性。旧配置缺少这个属性时默认跟随系统。启动时先读取偏好，再创建窗口。主配置无法读取时尝试备份。

“跟随系统”在启动或选中时读取系统显示语言。`zh`、`zh-CN`、`zh-SG` 和 `zh-Hans` 系列使用简体中文，其他语言回退到英语。简体中文缺少某条翻译时单独使用相应英文。用户可以随时手动指定语言。

## 添加文案

1. 在 [Resources/Languages](../Resources/Languages) 对应的 `.en.json` 和 `.zh-Hans.json` 中加入同一个稳定的键。使用文件名前缀划分模块，例如 `player`、`library`、`studio`、`help` 和 `status`。英文措辞改变时保留键。CMake 会将两种语言一起嵌入应用。
2. 用 `I18n::tr` 获取固定文字。包含变量的句子用 `I18n::format` 和具名占位符。译文可以调整语序，必须保留相同的参数。不要拼接英文词序或将用户输入作为模板。
3. 对长期存在的控件调用 `I18n::bind`，传入拥有这些控件的组件。回调在注册时及实际显示语言改变时执行，组件销毁后自动解绑。切换只更新显示文字，保留编辑内容、选项 ID 和焦点，使用 `juce::dontSendNotification` 避免触发业务操作。临时菜单可以在创建时读取当前译文。
4. JUCE 下拉框可能已经选中新项，业务回调仍在等待执行。改写菜单文字前先保存控件当前的选项 ID，改写后恢复仍有效的选择。重用已有设备列表和预览结果。筛选、分组和导航使用稳定标识，尤其要测试外部分类与翻译后内置分类重名的情况。

```cpp
I18n::bind (*this, [this]
{
    languageLabel.setText (I18n::tr ("player.language"), juce::dontSendNotification);
    languageBox.setTitle (I18n::tr ("player.language"));
});

const auto summary = I18n::format ("player.activeEffects",
                                  {{ "active", juce::String (active) },
                                   { "total", juce::String (total) }});
```

在消息线程上切换语言。不要在音频回调中查询翻译、加载资源或更新控件。曲名、歌词、用户歌单、总线名、预设名、设备名、插件名和文件路径保留原文。使用稳定 ID 识别内置项目，避免误译同名的用户内容。序列化字段、协议、诊断码和皮肤组件 ID 保持不变。

`native` 文件提供 JUCE 通用控件及内置皮肤固定标题的英文映射。第三方皮肤的文字、动态表达式结果和系统原生对话框不通过此映射统一替换。新增皮肤控件时请同步更新[皮肤开发指南](skin-api/SKIN_DEVELOPER_GUIDE.md)和两套内置布局。

## 验证

在仓库根目录运行以下命令。第二、三行需要已经配置好测试构建目录。

```sh
python3 scripts/check-translations.py
cmake --build build --target MoonwakeTests
ctest --test-dir build -R '^Moonwake(Bilingual|LanguageCatalogues)$' --output-on-failure
```

脚本检查重复键、空译文、两种语言的键和占位符、JUCE 英文映射冲突，以及源码直接引用的翻译键和具名格式参数。动态计算的键和参数需要运行时测试。后台测试会比对编入程序的每条译文，并使用隔离配置、静音样本和模拟音频设备，检查切换语言、偏好读写、帮助搜索、编辑草稿、音频选项和播放状态。

如需检查布局，将 `MOONWAKE_TEST_I18N_IMAGES` 设置为一个已创建的专用目录的绝对路径，再运行上述 CTest 命令。测试将以 1040×700、1240×800 两种尺寸生成离屏截图，并覆盖同名截图。重点检查外观设置、聆听、音乐库、工作室、效果器和音乐来源。
