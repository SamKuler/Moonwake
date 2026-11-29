# 容器呈现时间素材

`two.ec3` 来自 `../ObjectAudioProgramme.h` 的两帧自写五声道正弦及 JOC/OAMD 数据；`four.ec3` 顺序重复这两帧。MKA/M4A 仅改变容器分包、时间基或裁剪元数据，音频载荷保持原样。

运行 `python3 generate.py` 可重新生成所有素材和 `cases.json`。容器写入辅助函数取自 OpenObjectAudio 提交 `45d541a92a7d5fc1159af975b4e0769b9ee8438f` 的 `tests/cli_tests.py`，适用 Apache-2.0，许可证原文随目录保存。素材为本项目合成，无外部音乐或影视内容。

`ranges` 是从对应 raw 文件完整解码的 PCM 中保留的半开样本区间。测试分别核对 2、6、8、10 路目标的完整输出与回退定位；`error` 为超出实际 Block 长度的裁剪边界。生成器只在更新素材时运行，常规测试直接读取已保存的文件。
