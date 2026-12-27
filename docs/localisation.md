# Moonwake 界面本地化

在设置中的“外观”页切换界面语言。macOS 的“显示”菜单也提供相同选项，使用没有语言控件的旧皮肤时仍可切换。每种语言都以自己的名称显示，方便切换回来。

| 菜单中的语言 | 设置路径 | macOS 菜单 | 保存值 |
| --- | --- | --- | --- |
| English | Settings → Appearance → Language | View → Language | `en` |
| 简体中文 | 设置 → 外观 → 语言 | 显示 → 语言 | `zh-Hans` |
| 日本語 | 設定 → 外観 → 言語 | 表示 → 言語 | `ja` |
| 한국어 | 설정 → 모양 → 언어 | 보기 → 언어 | `ko` |
| Español | Ajustes → Aspecto → Idioma | Ver → Idioma | `es` |
| Français | Réglages → Apparence → Langue | Présentation → Langue | `fr` |

## 偏好与回退

应用把选择写入 `DesktopPreferences.xml` 的 `language` 属性。启动时先读取偏好，再创建窗口。主配置无法读取时尝试备份。旧配置缺少这个属性或保存值无法识别时默认跟随系统。

“跟随系统”保存为 `system`，在启动或选中时读取系统显示语言。地区变体共用对应语言包，例如 `ja-JP`、`ko_KR`、`es-419`、`fr-CA`。简体中文适用于 `zh`、`zh-CN`、`zh-SG` 和 `zh-Hans` 系列。其他语言（包括繁体中文）回退到英语。手动指定语言后，系统显示语言的变动不会覆盖该选择。

翻译内嵌于应用，无须联网。首次使用时加载对应语言包，缺失条目单独回退到英语。用 `I18n::currentLanguage()` 查询实际显示语言。选择“跟随系统”和手动选择同一显示语言时，保存偏好并保留当前视图。

## 添加文案

1. 在 [Resources/Languages](../Resources/Languages) 各语言的 `<模块>.<语言>.json` 中加入同一个稳定的键。使用文件名前缀划分模块，例如 `player`、`library`、`studio`、`help` 和 `status`。英文措辞改变时保留键。CMake 自动收集所有语言文件。帮助表格中的制表符、显式换行及段落分隔应与英文版一致。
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

## 增加语言

在 [TranslationManager.h](../Source/i18n/TranslationManager.h) 的语言枚举末尾追加选项并在 `languageOptions` 中登记语言代码和本名，保留既有选项 ID。特殊的地区或文字体系匹配规则放在 `fromTag`。更新[检查脚本](../scripts/check-translations.py)的 `SUPPORTED` 和[语言测试](../Tests/TranslationTests.cpp)中的地区示例。以英文资源为基准补齐六个模块，检查按钮宽度、欢迎页高度、帮助搜索、键盘操作说明和音频术语。长句使用完整模板，避免将需要变换语序的前后缀分别翻译。

`library.dateFormat` 供 JUCE 的日期格式化函数使用。仅使用 ASCII 分隔符和年份 `%Y`、月份 `%m` 或 `%b`、日期 `%d`。macOS 的 C 区域设置可能拒绝含非 ASCII 文字的格式串，导致格式化函数持续重试。

## 验证

在仓库根目录运行以下命令。第二、三行需要已经配置好测试构建目录。

```sh
python3 scripts/check-translations.py
cmake --build build --target MoonwakeTests
ctest --test-dir build -R '^Moonwake(Bilingual|LanguageCatalogues)$' --output-on-failure
```

脚本检查重复键、空译文、所有语言的模块、键、占位符和排版分隔符、JUCE 英文映射冲突，以及源码直接引用的翻译键和具名格式参数。动态计算的键和参数需要运行时测试。保留原有的 CTest 名称 `MoonwakeBilingual`，它会比对所有语言编入程序的每条译文，并使用隔离配置、静音样本和模拟音频设备，检查切换语言、偏好读写、帮助搜索、编辑草稿、音频选项和播放状态。

如需检查布局，将 `MOONWAKE_TEST_I18N_IMAGES` 设置为一个已创建的专用目录的绝对路径，再运行上述 CTest 命令。测试将以 1040×700、1240×800 两种尺寸生成离屏截图，并覆盖同名截图。重点检查外观设置、聆听、音乐库、工作室、效果器和音乐来源。
