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

## 音乐来源和媒体错误

音乐来源配置的版本号只描述 XML 格式，和界面语言、应用版本、扩展版本各自独立。版本 8 可记录账号能力。使用登录按钮、扫码按钮、登录面板、资料库链接或分页控件的网页配置会写成版本 9。语言切换不会重写配置。遇到无法读取的格式时，保留原文件，并在“音乐来源”页显示原因。

手动恢复音源配置前，建议先退出 Moonwake。如果启动时读取失败，而你随后在外部还原了有效配置，修改缓存设置时应用会先重读文件，再应用这次修改。如果文件在正常加载后被外部改动，保存会停止，重启可重新加载。缓存统计等其他任务完成后仍会保留配置错误提示。

手动添加网页歌单时，同一页中的重复曲目会保留。网站提供页码时，按页码整理曲目，重复添加同一页不会重复导入。遇到缺页、无法核实分页顺序或单页内容会替换其他曲目时，请核对保存提示。取消保存可保留原有的本地歌单快照。

来源辅助进程和视频解码器返回的内置英文诊断由 `I18n::mediaError` 在显示时匹配。为这类文案维护 `status.source.*` 和 `status.movie.*` 的六语资源。英文项要与程序发出的诊断一致。保留 `{code}` 的数字和符号，重定向提示中的 `{reason}` 可包含第三方原文。不要把翻译后的文本用于重试判断、缓存键或协议交换。

## 错误提示和输入

应用、辅助进程和旧会话中的已知诊断在显示时通过 `I18n::diagnostic` 转换。新增诊断放在 `status.diag.*` 下，按业务领域命名。英文模板应与程序输出的完整消息相符。使用 `{detail}` 保存文件名、设备名等原始信息，使用 `{reason}` 和 `{error}` 包装需要继续识别的错误。多个字段之间应有明确的固定文字，避免仅靠常见标点切分。未知的第三方消息保留原文。测试应从真实错误分支取得消息，并验证切换语言后仍能区分原因和恢复结果。

需要随语言切换刷新的通知可以用 `MainComponent::showFormattedStatus` 保存生成文案的函数。按值捕获文件名、计数和原始错误，避免保留已结束的任务或对窗口的引用。导出成功时，用 `player.exported` 的 `{file}` 参数传入完整文件名，保留文件名里的标点和花括号。

数字显示和编辑使用 [NumberFormat.h](../Source/i18n/NumberFormat.h)。用 `I18n::decimal` 显示音量和峰值，西班牙语、法语使用小数逗号。校准和音量输入不使用千位分隔符。智能歌单条件按输入时的语言识别数字分组，输入无效时保留草稿并阻止保存。保存设置时使用数值和稳定标识。导入工作区沿用本机界面语言，恢复完整会话则使用备份中的设置。

macOS 系统权限提示由系统依据应用的首选语言显示，可能与应用内手动选择的语言不同。请同步维护 [Resources/macOS](../Resources/macOS) 中各语言的 `InfoPlist.strings` 和英文默认值。

## 增加语言

在 [TranslationManager.h](../Source/i18n/TranslationManager.h) 的语言枚举末尾追加选项并在 `languageOptions` 中登记语言代码和本名，保留既有选项 ID。特殊的地区或文字体系匹配规则放在 `fromTag`。更新[检查脚本](../scripts/check-translations.py)的 `SUPPORTED` 和[语言测试](../Tests/TranslationTests.cpp)中的地区示例。以英文资源为基准补齐六个模块，检查按钮宽度、欢迎页高度、帮助搜索、键盘操作说明和音频术语。长句使用完整模板，避免将需要变换语序的前后缀分别翻译。

`library.dateFormat` 供 JUCE 的日期格式化函数使用。仅使用 ASCII 分隔符和年份 `%Y`、月份 `%m` 或 `%b`、日期 `%d`。macOS 的 C 区域设置可能拒绝含非 ASCII 文字的格式串，导致格式化函数持续重试。

## 验证

在仓库根目录运行以下命令。第二、三行需要已经配置好测试构建目录。

```sh
python3 scripts/check-translations.py
cmake --build build --target MoonwakeTests
ctest --test-dir build -R '^Moonwake(Bilingual|LanguageCatalogues|LanguageCatalogueChecker)$' --output-on-failure
```

脚本检查重复键、空译文、所有语言的模块、键、占位符和排版分隔符、JUCE 英文映射冲突、内置皮肤固定标题的映射，以及源码直接引用的翻译键和具名格式参数。动态计算的键和参数需要运行时测试。保留原有的 CTest 名称 `MoonwakeBilingual`，它会比对所有语言编入程序的每条译文，并使用隔离配置、静音样本和模拟音频设备，检查切换语言、偏好读写、帮助搜索、编辑草稿、音频选项和播放状态。

如需检查布局，将 `MOONWAKE_TEST_I18N_IMAGES` 设置为一个已创建的专用目录的绝对路径，再运行上述 CTest 命令。测试将以 1040×700、1240×800 两种尺寸生成离屏截图，并覆盖同名截图。重点检查外观设置、聆听、音乐库、工作室、效果器和音乐来源。

在 macOS 上，构建测试程序后还可运行以下后台测试，检查版本 8 与版本 9 的读写、未知版本保护、模拟登录与分页，以及皮肤切换后的表头。测试使用临时配置和本机回环服务。

```sh
build/MoonwakeTests.app/Contents/MacOS/MoonwakeTests \
  --background-filter MusicSource --background-filter "Playlist website" \
  --background-filter SkinTableListBox
```

歌单详情页的标题和封面右键菜单依赖原生窗口焦点。在允许切换前台窗口的交互测试会话中，单独运行以下命令。保持桌面解锁，并等测试窗口关闭。测试使用独立资料，检查右键松开后的菜单内容，以及切换歌单后操作仍指向原歌单。

```sh
build/MoonwakeTests.app/Contents/MacOS/MoonwakeTests --filter MusicLibraryPanel
```
