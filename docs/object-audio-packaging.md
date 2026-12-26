# macOS 对象音频构建与分发

Moonwake 使用 OpenObjectAudio 0.3.0 原生解码 AC-3、E-AC-3 JOC 与 TrueHD。SDK 和容器源码的基准提交为 `29424f6ed0e41cc495db5c236f9feea06d79d5ae`。本地文件与范围缓存共用可定位的 JUCE 输入流。构建时编译 [OpenObjectAudio 容器读取器](../ThirdParty/OpenObjectAudio/README.md)，保留逐帧的对象元数据、选轨和裁剪信息。macOS 通过 [libwebm](../ThirdParty/libwebm/README.md) 读取 Matroska 视频，通过 AVFoundation 读取 MOV 和 MP4 视频。

## macOS 部署目标

以下命令在 Moonwake 根目录执行。按 OpenObjectAudio 的 `docs/SDK_BUILD.md` 准备 Full SDK 材料，或直接将 `sdk` 指向已安装的相同版本。采用与主程序相同的架构和部署目标。

```sh
export MACOSX_DEPLOYMENT_TARGET=14.0
ooa=/path/to/OpenObjectAudio
deps="$PWD/build-release/deps"
sdk="$deps/ooa-sdk"
GIT_CEILING_DIRECTORIES="$deps" python3 "$ooa/tools/build_sdk.py" build --config full --variant release \
    --materials /path/to/materials --cache "$deps/ooa-cache" \
    --build "$deps/ooa-build" --install "$sdk" --jobs 8

cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET" \
    -DMOONWAKE_OBJECT_AUDIO=ON -DOpenObjectAudio_DIR="$sdk/lib/cmake/OpenObjectAudio"
cmake --build build-release --target Moonwake MoonwakeTests -j 8
ctest --test-dir build-release -R 'Moonwake(ObjectAudio|MovieVideo|BundleSignature.*|Distribution.*)$' --output-on-failure
```

配置阶段核对原生解码后端、库文件摘要、动态库加载路径和最低系统版本。应用将 `libooa.0.dylib` 放在 `Contents/Frameworks`，签名前的 SDK 摘要与第三方声明保存在 `Contents/Resources/licenses/object-audio`。JUCE 来源与补丁记录保存在同级的 `juce` 目录。

## 构建 DMG

```sh
./scripts/package-macos.sh build-release
```

镜像内含 Moonwake.app 与 Applications 快捷方式。脚本校验应用、辅助程序、音频权限、动态库签名及镜像完整性，将 DMG 与 SHA-256 文件写入 `build-release/packages/`。直装分发使用带安全时间戳的 Developer ID 签名，完成 Apple 公证、票据装订及 Gatekeeper 验证。日常开发的签名配置见 [README](../README.md#从源码构建)。

## 商店渠道与分发材料

`APPSTORE` 默认关闭对象音频。开发构建可在 macOS 本地评估，保留商店渠道的沙箱、JUCE 许可和 MediaRemote 排除设置。商店发行构建继续关闭该选项。分发前按本次 SDK 的 `manifest.json` 核对实际使用的第三方材料、许可和源码提供方式。

### 表格和适用范围

- `manifest.json` 中的 `etsi` 对应六棵 Huffman 树及 QWIN。核对 TS 103 420 合规范围、贡献者声明与 EBU 权利。
- `isf` 对应 TS 103 190-2 的 60 张 AC-4 矩阵。用于 E-AC-3/OAMD 时单独核对跨规范授权。可将 `OOA_ETSI_ISF_TABLES_DIR` 留空构建独立的 JOC 配置，遇到需要这些矩阵的场景时仍须遵循解码器报告的能力边界。
- [ETSI Directives v54 Annex 6](https://portal.etsi.org/directives/54_ETSI_directives_dec_2026.pdf#page=53) 分别说明实现评估、合规实现、贡献者例外和专利许可。对外分发前还需确认发行地区的专利与标识使用范围、商店授权条款和实际沙盒运行条件。
