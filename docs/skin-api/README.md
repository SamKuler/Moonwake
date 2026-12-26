# Moonwake Skin API 1

Skin API 1 用于定制 Moonwake 的布局、控件样式与状态动画。

- [开发者指南](SKIN_DEVELOPER_GUIDE.md)：完整接口、组件目录、布局、renderer、token、打包和兼容性约定。
- [错误码参考](ERROR_CODES.md)：验证、编译、资源、布局和安装阶段的稳定诊断码。
- [JSON Schema](schema/)：由 `SkinSchemaRegistry` 生成，定义字段、类型与取值限制。
- [CompleteThirdParty](examples/CompleteThirdParty/)：包含四个基础入口、曲库总览、集合详情、全屏歌词、迷你播放器和在线目录，可直接验证的第三方皮肤示例。

## 按界面查找样式

- 混音与监听可查阅[通道条](STRIPS.md)、[检查器](INSPECTOR.md)、[校准与 EQ](EQ.md)、[声场](SPATIAL.md)和[分析仪](VISUALIZER.md)。
- 曲库与播放可查阅[列表与弹层](TABLES.md)、[在线目录与音乐来源](CATALOGUE.md)、[唱片与磁带机](ARTWORK.md)和[歌词与阅读窗口](READING.md)。
- 窗口与控件可查阅[原生窗口与菜单栏](NATIVE.md)、[动效](MOTION.md)以及[宿主控件与弹层](SKIN_DEVELOPER_GUIDE.md#74-宿主控件与弹层应用-0140)。

## 验证 SDK

先在仓库根目录完成 Moonwake 构建，然后执行：

```sh
./build/MoonwakeSkinTool schema --output-dir docs/skin-api/schema --force
./build/MoonwakeSkinTool validate docs/skin-api/examples/CompleteThirdParty
./build/MoonwakeSkinTool verify-docs \
  --guide docs/skin-api/SKIN_DEVELOPER_GUIDE.md \
  --example docs/skin-api/examples/CompleteThirdParty
```

Skin API 1 在开发期间保持接口稳定。公开发布后，改变已发布字段、组件 ID 或语义需提升 API 主版本。各功能要求的最低应用版本见开发者指南。

每份 Schema 的 `$id` 都使用固定的标准 UUID URN。它们是无需联网解析的规范标识，不是下载地址；验证器应使用本目录中的 Schema 文件或由 `MoonwakeSkinTool schema` 生成的副本。已发布的 UUID 不得复用到不同 Schema。

## 许可

Copyright © 2026 Sam Kuler。

- 本目录中的说明文档，包括开发者指南和错误码参考，使用 [CC BY 4.0](LICENSE)。转载或改编时应署名 “Moonwake Skin API — by Sam Kuler”，并注明是否作出修改。
- [`schema/`](schema/) 中的机器可读 JSON Schema 使用 [MIT](schema/LICENSE)。
- [`examples/CompleteThirdParty/`](examples/CompleteThirdParty/) 示例包使用 [MIT](examples/CompleteThirdParty/LICENSE)。

这些许可只覆盖 Moonwake 提供的文档、Schema 和示例，不替第三方皮肤作者选择其作品的许可证。
