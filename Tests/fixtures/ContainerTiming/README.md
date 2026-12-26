# 容器呈现时间素材

`two.ec3` 来自 `../ObjectAudioProgramme.h` 的两帧自写五声道正弦及 JOC/OAMD 数据；`four.ec3` 顺序重复这两帧。MKA/M4A 仅改变容器分包、时间基或裁剪元数据，音频载荷保持原样。

运行 `python3 generate.py` 可重新生成 EC3、MKA、M4A 和 `cases.json`。容器写入辅助函数取自 OpenObjectAudio 提交 `45d541a92a7d5fc1159af975b4e0769b9ee8438f` 的 `tests/cli_tests.py`，适用 Apache-2.0，许可证原文随目录保存。素材为本项目合成，无外部音乐或影视内容。

`ranges` 是从对应 raw 文件完整解码的 PCM 中保留的半开样本区间。测试分别核对 2、6、8、10 路目标的完整输出与回退定位；`error` 为超出实际 Block 长度的裁剪边界。生成器只在更新素材时运行，常规测试直接读取已保存的文件。

## 音画同步与定位

`reordered.mp4` 由 AVAssetWriter 将 `movie.mkv` 的前 48 帧编码为 24 fps H.264 视频。媒体首帧 PTS 为 2/24 秒，编辑列表把它映射到电影时间零点。样本用于核对带 B 帧的 MP4 在前进、回退和重播时的显示时间。

`movie.mkv` 含 120 帧 24 fps 的 H.264 灰阶画面和 64 份顺序拼接的 `two.ec3`。画面使用开放式 GOP 和 B 帧，第 n 帧亮度为 `24 + (7n mod 201)`，首帧编号为 0。音轨在第 6 帧开始，比画面晚 250 毫秒。可在本目录用带 libx264 的 FFmpeg 重新生成。

```sh
python3 -c 'import sys; sys.stdout.buffer.write(open("two.ec3", "rb").read() * 64)' | \
  ffmpeg -f lavfi -i "nullsrc=size=160x96:rate=24:duration=5,geq=lum='mod(N*7,201)+24':cb=128:cr=128" \
    -itsoffset 0.25 -f eac3 -i pipe:0 -map 0:v -map 1:a \
    -c:v libx264 -preset veryfast -g 24 -keyint_min 24 -bf 3 \
    -x264-params "scenecut=0:b-adapt=0:open-gop=1" \
    -c:a copy -map_metadata -1 -fflags +bitexact movie.mkv
```

`truehd.mkv` 复用灰阶画面。5.1 音轨从 375 毫秒开始，共 105600 个样本。左前和右环绕分别使用 997 和 541 个样本的锯齿波周期，以便逐样本核对跳转和声道顺序。

```sh
ffmpeg -i movie.mkv -itsoffset 0.375 -f lavfi \
  -i 'aevalsrc=mod(n\,997)/8192|0|0|0|0|mod(n\,541)/2048:s=48000:d=2.2:c=5.1(side)' \
  -map 0:v -map 1:a -t 2.75 -c:v copy -c:a truehd -strict -2 -map_metadata -1 -fflags +bitexact truehd.mkv
```

## 多音轨选择

`multitrack.mkv` 复用 `movie.mkv` 的灰阶画面和五声道 JOC 音轨。两条音轨均为 48 kHz、128 个音频帧、196608 个样本。起点分别对应视频第 12 帧和第 6 帧，可按选中音轨核对画面时钟。

| 流索引 | 格式 | 标题 | 语言 | 起点 | 内容 |
| --- | --- | --- | --- | --- | --- |
| 1 | AC-3 立体声 | Commentary | eng | 500 ms | 左声道 440 Hz 正弦，右声道静音 |
| 2（默认） | E-AC-3 JOC | Original | jpn | 250 ms | `two.ec3` 顺序重复 64 次 |

先生成裸 AC-3 再封装，保留编码器的 256 个延迟样本。

```sh
ffmpeg -v error -f lavfi -i 'aevalsrc=0.25*sin(2*PI*440*t)|0:s=48000:c=stereo,atrim=end_sample=196352' \
  -c:a ac3 -b:a 96k -flags:a +bitexact -f ac3 pipe:1 | \
ffmpeg -v error -i movie.mkv -itsoffset 0.5 -f ac3 -i pipe:0 \
  -map 0:v -map 1:a -map 0:a -c copy \
  -metadata:s:a:0 title=Commentary -metadata:s:a:0 language=eng -disposition:a:0 0 \
  -metadata:s:a:1 title=Original -metadata:s:a:1 language=jpn -disposition:a:1 default \
  -map_metadata -1 -fflags +bitexact multitrack.mkv
```

`priority.mkv` 的默认轨为 `truehd.mkv` 的前 77 个音频帧，共 3080 个样本。后面两轨都来自 `two.ec3`，各有 3072 个样本。两条 JOC 音轨的载荷和时间戳完全相同，可核对自动选择的顺序和手动切换时的音轨身份。

```sh
ffmpeg -v error -itsoffset -0.375 -i truehd.mkv -f eac3 -i two.ec3 \
  -map 0:a -map 1:a -map 1:a -t 0.064 -c copy \
  -disposition:a:0 default -disposition:a:1 0 -disposition:a:2 0 \
  -map_metadata -1 -fflags +bitexact priority.mkv
```
