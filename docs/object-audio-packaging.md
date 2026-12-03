# macOS 对象音频构建与重链接

SDK 需提供原生 7.1.4 布局 `OOA_7_1_4` 及对应实现。当前验证基线为 OpenObjectAudio 源码 `25dd0f3d94d7fea6f602e18145ca2b4e98114359`，库版本 0.2.0、C ABI 1.1。

启用对象音频时，Moonwake 从 OpenObjectAudio 0.2.0 SDK 复制共享库和许可材料至应用包。库位于 `Contents/Frameworks/libooa.0.dylib`，来源摘要和许可原文位于 `Contents/Resources/licenses/object-audio`。主程序使用 FFmpeg 9.0.2 的 avformat、avcodec、avutil 静态归档；OpenObjectAudio 的共享库链接 avcodec 和 avutil。解码器使用本地 E-AC-3 观察接口补丁。文件 I/O 配置还为 Matroska 解复用器增加按块读取带符号 DiscardPadding 的选项；此选项由主程序链接的 libavformat 提供。FFmpeg 的完整版权声明保留在源码各文件中，适用许可证为 LGPL-2.1-or-later。[FFmpeg 上游许可说明](https://ffmpeg.org/legal.html)

完整配置还使用 EBU libear 0.9.0、Eigen 3.4.0、xsimd 12.1.1、Boost 1.92.0 和 libear 自带的 KISS FFT 实现。QMF 另行链接 KISS FFT 131.2.0 的双精度静态归档。libear 私有静态构建保留 Objects 和 DirectSpeakers，裁去 HOA 解码器及其球面点集。另一项补丁调整未覆盖方向的报错行为。SDK 清单记录归档、补丁、编译输入摘要与各自许可，两个 KISS FFT 实现分别保留 Mark Borgerding 的声明。

## 宿主的 JUCE 来源

Moonwake 和辅助程序从 JUCE 9.0.6 的固定 Git 提交构建，并应用 VST3 重启生命周期、AudioProcessorGraph 渲染状态、manifest helper jobserver 和字体兼容性四份补丁。应用内 `Contents/Resources/licenses/juce` 保存本次构建的上游提交、补丁次序、准备脚本和上游许可材料。对象音频套件将这份材料拷入 `third_party/juce/`，并核对准备脚本、补丁和许可文件的 SHA-256。`manifest.json` 的 `host.JUCE` 记录相同的上游提交、有序补丁摘要和收据位置；补丁路径以收据所在目录为基准。

重链接时使用交付版本已编译的宿主对象和资源静态库，可以替换 FFmpeg 并重新链接 Moonwake 主程序与 OpenObjectAudio。由源码重新编译 Moonwake、扫描器、SourceRunner 或 juceaide 还需该版本的完整 Moonwake 源码、JUCE gitlink 对应的本地 Git 对象及匹配工具链。准备脚本从这些对象导出源码并依次应用补丁。独立源码压缩包本身不含 Git 对象库。

## 生成本地验收镜像

对象音频 DMG 支持 Ninja 和 Unix Makefiles 的 Release 构建。保留生成 SDK 的构建目录及其依赖前缀，准备 FFmpeg 9.0.2 原版发行归档和 libear 固定提交的 Eigen 归档。在 Moonwake 源码根目录执行以下命令。常规构建仍只需 Moonwake 构建目录。为裁减解码或渲染模块的 SDK 使用新的空安装前缀，确保许可目录与本次构建清单一致。

```sh
scripts/package-macos.sh /path/to/moonwake-build \
    /path/to/ooa-build /path/to/ffmpeg-9.0.2.tar.xz /path/to/eigen.tar.gz
```

镜像根目录的 `ObjectAudio-Relink` 包含 FFmpeg 源码归档、构建脚本、Eigen 源码，以及两次最终链接用到的对象、静态库和链接参数。`third_party/ffmpeg/` 保存 file-I/O 收据对应的 `eac3-observer.patch`、`matroska-padding.patch` 和观察接口头文件 `ooa_eac3.h`。构建脚本依次应用这两份补丁。输入摘要见 `sha256.json`。在可写目录中复制该目录，再在 macOS 上使用兼容的 Xcode 工具链及 Python 3.12 或更新版本执行以下命令。

```sh
cd ObjectAudio-Relink
python3 tools/build_ffmpeg_backend.py --archive ffmpeg-9.0.2.tar.xz \
    --with-file-io --output rebuilt-ffmpeg
python3 relink.py --ffmpeg-prefix rebuilt-ffmpeg
```

如需调整 FFmpeg，可先修改随包的补丁或头文件，再使用新的空输出目录重建。直接运行 `python3 relink.py` 使用随包的静态库。生成文件位于 `output/Moonwake` 和 `output/libooa.0.dylib`。将它们放入测试用应用副本对应的 MacOS 和 Frameworks 目录，重新签名后即可使用。

## 分发条件核对

| 材料 | 已核对的依据 | 公开分发前待确认事项 |
| --- | --- | --- |
| ETSI TS 103 420 V1.2.1 表、TS 103 190-2 V1.2.1 ISF 矩阵 | TS 103 420 标注 © ETSI 2018、© European Broadcasting Union 2018；TS 103 190-2 标注 © ETSI 2018。两份电子附件分别提供 Huffman/QWIN 与 ISF 系数。SDK 清单记录附件、成员及生成头文件摘要。 | ETSI Directives Annex 6 §9.2 区分评估、合规产品使用、贡献者声明例外及专利权。公开分发需核对具体实现和适用声明。[TS 103 420](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf) · [TS 103 190-2](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.02.01_60/ts_10319002v010201p.pdf) · [ETSI Directives](https://portal.etsi.org/directives/53_ETSI_directives_sep_2026.pdf) · [ETSI IPR](https://www.etsi.org/resources/intellectual-property-rights/) |
| 静态链接的 FFmpeg 和 Eigen 头文件 | 镜像随附 FFmpeg 对应源码和两个二进制的重链接材料，以及 Eigen 原版源码和逐文件声明。 | 发布方需为实际发布版本提供相应材料，同时核对完整应用的源码交付与适用条款。[FFmpeg](https://ffmpeg.org/legal.html) · [Eigen](https://libeigen.gitlab.io/) |

本地构建使用 ad hoc 签名。校验范围包括应用、两个辅助程序和内嵌动态库的签名，以及 DMG 容器的 hdiutil 完整性校验与 SHA-256。公开分发的许可核对、Developer ID 签名和公证状态另行记录。
