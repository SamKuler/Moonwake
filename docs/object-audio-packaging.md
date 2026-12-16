# macOS 对象音频构建与重链接

静态依赖配置的 9.1.6 构建使用 OpenObjectAudio 源码 `49b5d021a85ec21b15dd87861368563942fef3ea`（库版本 0.2.0，C ABI 1.5），启用 JOC 解码和 OAMD 原生渲染。头文件与共享库应来自同一份 SDK。

早期 0.2.0 SDK（如 `25dd0f3d94d7fea6f602e18145ca2b4e98114359`）只提供到 7.1.4 的原生布局。启用 `MOONWAKE_OBJECT_AUDIO` 时，CMake 编译探测 `OOA_9_1_6`，结果记录在 `MOONWAKE_OOA_HAS_916`。使用旧 SDK 构建时，原有目标仍可用，选择 9.1.6 播放对象节目会报告所需的渲染能力。

原生 7.1.6 和 9.1.4 另行探测 `OOA_7_1_6`、`OOA_9_1_4`，结果记录在 `MOONWAKE_OOA_HAS_716_914`。两种目标各自直接生成 14 路。构建后应使用包含前宽和顶侧位置的 JOC 片段验证两种布局之间的切换和插件总线身份。

启用对象音频时，Moonwake 从 OpenObjectAudio 0.2.0 SDK 复制共享库和许可材料至应用包。库位于 `Contents/Frameworks/libooa.0.dylib`，来源摘要和许可原文位于 `Contents/Resources/licenses/object-audio`。默认直装版使用 FFmpeg 9.0.2 的 avformat、avcodec、avutil 静态归档；OpenObjectAudio 的共享库链接 avcodec 和 avutil。解码器使用本地 E-AC-3 观察接口补丁。文件 I/O 配置还为 Matroska 解复用器增加按块读取带符号 DiscardPadding 的选项；此选项由主程序链接的 libavformat 提供。FFmpeg 的完整版权声明保留在源码各文件中，适用许可证为 LGPL-2.1-or-later。[FFmpeg 上游许可说明](https://ffmpeg.org/legal.html)

本地 Matroska 的 TrueHD 声道播放要求 FFmpeg 文件 I/O 配方启用 `--enable-decoder=truehd`。在 FFmpeg 前缀的 `ooa-backend.json` 中检查 `FFMPEG_CONFIGURATION`。更改配方后，使用同一份新前缀重建 OpenObjectAudio SDK 和 Moonwake，保持两者的库摘要一致。早期 SDK 可继续用于 AC-3 和 E-AC-3。

完整配置还使用 EBU libear 0.9.0、Eigen 3.4.0、xsimd 12.1.1、Boost 1.92.0 和 libear 自带的 KISS FFT 实现。QMF 另行链接 KISS FFT 131.2.0 的双精度静态归档。libear 私有静态构建保留 Objects 和 DirectSpeakers，裁去 HOA 解码器及其球面点集。另一项补丁调整未覆盖方向的报错行为。SDK 清单记录归档、补丁、编译输入摘要与各自许可，两个 KISS FFT 实现分别保留 Mark Borgerding 的声明。

## 商店渠道的本地解码验证

商店渠道默认关闭可选对象解码。开发构建可启用 OpenObjectAudio 和共享 FFmpeg，保留商店渠道的 JUCE 许可选择和 MediaRemote 排除设置。使用 Release 优化和 `MOONWAKE_RELEASE_BUILD=OFF`。后者控制正式发行标记。正式商店发行仍受构建限制。

准备带 `--macos-shared` 的 OpenObjectAudio 源码、固定的 FFmpeg 原始归档、libear 与 KISS FFT 前缀和 ETSI 提取目录。变量 `joc` 指向 TS 103 420 提取目录，`isf` 指向 TS 103 190-2 提取目录。按 OpenObjectAudio 的 `docs/SDK_BUILD.md` 和 `third_party/etsi/README.md` 准备输入。以下命令从 Moonwake 源码目录运行。

```sh
export MACOSX_DEPLOYMENT_TARGET=14.0
build="$PWD/build-appstore-object"
deps="$build/deps"
python3 "$ooa/tools/build_ffmpeg_backend.py" --macos-shared --with-file-io \
    --archive "$archive" --output "$deps/ffmpeg" --jobs 8
cmake -S "$ooa" -B "$deps/ooa" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$deps/sdk" -DOOA_FFMPEG_PREFIX="$deps/ffmpeg" \
    -DOOA_KISSFFT_PREFIX="$kissfft" -DOOA_LIBEAR_PREFIX="$libear" \
    -DOOA_ETSI_TABLES_DIR="$joc" -DOOA_ETSI_ISF_TABLES_DIR="$isf"
cmake --build "$deps/ooa" -j 8
ctest --test-dir "$deps/ooa" --output-on-failure
cmake --install "$deps/ooa"
cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DMOONWAKE_DISTRIBUTION_CHANNEL=APPSTORE -DMOONWAKE_RELEASE_BUILD=OFF \
    -DMOONWAKE_OBJECT_AUDIO=ON \
    -DOpenObjectAudio_DIR="$deps/sdk/lib/cmake/OpenObjectAudio" \
    -DMOONWAKE_FFMPEG_PREFIX="$deps/ffmpeg"
cmake --build "$build" -j 8 --target Moonwake MoonwakeTests
ctest --test-dir "$build" -R '^Moonwake(ObjectAudio|BundleSignature.*|Distribution.*|DocumentRole)$' --output-on-failure
python3 "$ooa/tools/package_ffmpeg_source.py" --archive "$archive" \
    --prefix "$deps/ffmpeg" --output "$build/FFmpeg-9.0.2-source.tar"
```

### 运行库和对应源码

应用的 `Contents/Frameworks` 包含 `libooa.0.dylib`、`libavformat.63.dylib`、`libavcodec.63.dylib` 和 `libavutil.61.dylib`。宿主和解码器共用一套动态库。SDK 清单的摘要对应签名前的输入，嵌入时由内到外签名。常规静态链接 DMG 的重链接套件仅适用于下文的直装版配置。

FFmpeg 9.0.2 由 FFmpeg 开发者及各文件贡献者持有版权，采用 LGPL-2.1-or-later。OpenObjectAudio 的改动包含 E-AC-3 帧观察与节目选择、Matroska 块填充信息以及 macOS 的两个观察器导出符号。应用内的 `Resources/licenses/object-audio` 提供原始许可证、输入摘要和来源说明。对应源码包与应用分开生成，包含固定 FFmpeg 源码、补丁、头文件和可独立运行的构建脚本。按包内 BUILD.txt 重建后，在测试副本中替换同名兼容库，按新签名身份验证解析、声源和渲染结果。用户许可与交付方式需覆盖 [LGPL 2.1 §§2、4、6](https://opensource.org/license/lgpl-2-1) 的源码获取、修改、调试与替换条件。

### 表格和适用范围

- `manifest.json` 中的 `etsi` 对应六棵 Huffman 树及 QWIN。核对 TS 103 420 合规范围、贡献者声明与 EBU 权利。
- `isf` 对应 TS 103 190-2 的 60 张 AC-4 矩阵。用于 E-AC-3/OAMD 时单独核对跨规范授权。可将 `OOA_ETSI_ISF_TABLES_DIR` 留空构建独立的 JOC 配置，遇到需要这些矩阵的场景时仍须遵循解码器报告的能力边界。
- [ETSI Directives v54 Annex 6](https://portal.etsi.org/directives/54_ETSI_directives_dec_2026.pdf#page=53) 分别说明实现评估、合规实现、贡献者例外和专利许可。对外分发前还需确认发行地区的专利与标识使用范围、商店授权条款和实际沙盒运行条件。

## macOS 部署目标

最低系统版本由部署目标决定。即使使用相同的 Xcode SDK，预编译库也可能要求比主程序更新的 macOS。以下示例以 macOS 14.0 为目标，在 Moonwake 根目录构建当前架构的 Release。将 `ooa` 指向已检出上述提交的 OpenObjectAudio 源码目录，按该版本的 `docs/SDK_BUILD.md` 准备完整 SDK 所需归档。

```sh
export MACOSX_DEPLOYMENT_TARGET=14.0
ooa=/path/to/OpenObjectAudio
deps="$PWD/build-release/deps"
GIT_CEILING_DIRECTORIES="$deps" python3 "$ooa/tools/build_sdk.py" build --config full --variant release \
    --materials /path/to/materials --cache "$deps/ooa-cache" \
    --build "$deps/ooa-build" --install "$deps/ooa-sdk" --jobs 8

core="$deps/ooa-build/full-release"
ffmpeg=$(sed -n 's/^OOA_FFMPEG_PREFIX:PATH=//p' "$core/CMakeCache.txt")
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET" \
    -DMOONWAKE_OBJECT_AUDIO=ON \
    -DOpenObjectAudio_DIR="$deps/ooa-sdk/full-release/lib/cmake/OpenObjectAudio" \
    -DMOONWAKE_FFMPEG_PREFIX="$ffmpeg"
cmake --build build-release --target Moonwake -j 8
```

`GIT_CEILING_DIRECTORIES` 将依赖构建期间的 Git 仓库查找限制在 `deps` 下，确保 `git apply` 在解包后的源码目录应用补丁。宿主直接使用 OpenObjectAudio 构建时记录的 FFmpeg 前缀。打包时，`$core` 对应下文的 `/path/to/ooa-build`。

指定部署目标后，CMake 会检查所选架构下的动态库和三个静态归档中的各个目标文件。遇到更高的最低系统版本时，请用相同的 `MACOSX_DEPLOYMENT_TARGET` 重建依赖，并更新宿主的两个 SDK 路径。

## 宿主的 JUCE 来源

Moonwake 和辅助程序从 JUCE 9.0.6 的固定 Git 提交构建，并应用 VST3 重启生命周期、AudioProcessorGraph 渲染状态、manifest helper jobserver、字体兼容性和 Core Audio 按需启动补丁。应用内 `Contents/Resources/licenses/juce` 保存本次构建的上游提交、补丁次序、准备脚本和上游许可材料。对象音频套件将这份材料拷入 `third_party/juce/`，并核对准备脚本、补丁和许可文件的 SHA-256。`manifest.json` 的 `host.JUCE` 记录相同的上游提交、有序补丁摘要和收据位置；补丁路径以收据所在目录为基准。

重链接套件按架构保留链接时优化（LTO）生成的宿主原生目标文件和资源静态库。FFmpeg 归档单独提供，可替换后重新链接 Moonwake 主程序与 OpenObjectAudio。由源码重新编译 Moonwake、扫描器、SourceRunner 或 juceaide 还需该版本的完整 Moonwake 源码、JUCE gitlink 对应的本地 Git 对象及匹配工具链。准备脚本从这些对象导出源码并依次应用补丁。独立源码压缩包本身不含 Git 对象库。

## 构建 DMG

对象音频 DMG 支持 Ninja 和 Unix Makefiles 的 Release 构建。保留生成 SDK 的构建目录及其依赖前缀，准备 FFmpeg 9.0.2 原版发行归档和 libear 固定提交的 Eigen 归档。在 Moonwake 源码根目录执行以下命令。未启用对象音频时，打包脚本只需传入 Moonwake 构建目录。为裁减解码或渲染模块的 SDK 使用新的空安装前缀，确保许可目录与本次构建清单一致。

```sh
scripts/package-macos.sh /path/to/moonwake-build \
    /path/to/ooa-build /path/to/ffmpeg-9.0.2.tar.xz /path/to/eigen.tar.gz
```

镜像根目录的 `ObjectAudio-Relink` 包含 FFmpeg 源码归档、构建脚本、Eigen 源码，以及两次最终链接用到的对象、静态库和链接参数。`third_party/ffmpeg/` 保存 file-I/O 收据对应的 `eac3-observer.patch`、`matroska-padding.patch` 和观察接口头文件 `ooa_eac3.h`。构建脚本依次应用这两份补丁。输入摘要见 `sha256.json`。在可写目录中复制该目录，再在 macOS 上使用兼容的 Xcode 工具链及 Python 3.12 或更新版本执行以下命令。

```sh
cd ObjectAudio-Relink
export MACOSX_DEPLOYMENT_TARGET=14.0  # 与交付版本的部署目标一致
python3 tools/build_ffmpeg_backend.py --archive ffmpeg-9.0.2.tar.xz \
    --with-file-io --output rebuilt-ffmpeg
python3 relink.py --ffmpeg-prefix rebuilt-ffmpeg
```

如需调整 FFmpeg，可先修改随包的补丁或头文件，再使用新的空输出目录重建。直接运行 `python3 relink.py` 使用随包的静态库。生成文件位于 `output/Moonwake` 和 `output/libooa.0.dylib`。将它们放入测试用应用副本对应的 MacOS 和 Frameworks 目录，重新签名后即可使用。

## 分发材料与许可

| 材料 | 来源与随包内容 | 分发前需确认 |
| --- | --- | --- |
| ETSI TS 103 420 V1.2.1 表、TS 103 190-2 V1.2.1 ISF 矩阵 | TS 103 420 标注 © ETSI 2018、© European Broadcasting Union 2018；TS 103 190-2 标注 © ETSI 2018。两份电子附件分别提供 Huffman/QWIN 与 ISF 系数。SDK 清单记录附件、成员及生成头文件摘要。 | ETSI Directives Annex 6 §9.2 区分评估、合规产品使用、贡献者声明例外及专利权。公开分发需核对具体实现和适用声明。[TS 103 420](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf) · [TS 103 190-2](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.02.01_60/ts_10319002v010201p.pdf) · [ETSI Directives](https://portal.etsi.org/directives/54_ETSI_directives_dec_2026.pdf#page=53) · [ETSI IPR](https://www.etsi.org/resources/intellectual-property-rights/) |
| 静态链接的 FFmpeg 和 Eigen 头文件 | 镜像随附 FFmpeg 对应源码和两个二进制的重链接材料，以及 Eigen 原版源码和逐文件声明。 | 发布方需为实际发布版本提供相应材料，同时核对完整应用的源码交付与适用条款。[FFmpeg](https://ffmpeg.org/legal.html) · [Eigen](https://libeigen.gitlab.io/) |

直装版静态依赖配置默认使用 ad hoc 签名，也可通过 [`MOONWAKE_SIGNING_IDENTITY`](../README.md#从源码构建) 固定签名身份。`libooa.0.dylib` 保留 SDK 原件，打包时核对其 SHA-256 与 SDK 清单和原始构建产物是否一致。打包脚本检查应用、辅助程序与动态库签名，并通过 hdiutil 和 SHA-256 校验镜像。公开分发前需确认依赖许可，并完成 Developer ID 发行签名与公证。
