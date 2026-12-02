# 磁带机部件

部件由 Blender 离线生成，应用通过 JUCE 分层绘制。运行时不创建三维场景。

`asset-contract.json` 保存统一正交相机、光源、物理尺寸、部件锚点和导出比例。相机仰角为 18°，横向为 X，机身后方为 Y，竖直方向为 Z；所有部件使用同一投影。导柱、磁头和机身按固定比例绘制，控制台边框采用九宫格缩放。机盒正面从统一场景的面板素材裁出，去除顶盖后延伸至底板前唇背后；二者共用机身坐标，接缝覆盖量由投影与实体厚度计算。

卷盘法兰、孔壁、轴环和锁柄以旋转相位图集显示，图集保留场景中的实体厚度、遮挡和受光。底板与下法兰组成背景层；导柱、磁头、前罩和 S 形带段组成前景层。两层各有 21 帧直线位移图集，由同一个播放接合量驱动张力导柱沿滑槽移动，带段、接触阴影与反光同步变化。应用根据播放进度绘制变化的磁带卷量与后方带段，播放按键、仪表、时间、专辑信息和音量由应用控制。

VU 参考电平使用三个独立的金属拨杆姿态：上档 −18、中档 −12、下档 −6 dBFS。三个姿态共用画布和机械转轴，刻度与文字由应用绘制。

## 重建

使用 Blender 5.3 和 `requirements.txt` 中的 Pillow。输出目录与源码目录分开：

```sh
python -m pip install -r Resources/Artwork/Tape/requirements.txt
python Resources/Artwork/Tape/export_assets.py --output-dir /path/to/output
```

支持 Metal 的 Mac 可添加 `--metal` 使用 GPU 渲染。此选项只影响离线素材制作，播放器继续使用二维绘制。

输出目录包含部件 PNG、完整元数据和素材清单，`authoring/` 保留场景与中间帧。机芯资源位于本目录；控制台、按键、旋钮和边框资源位于 `Resources/Skins/Default/assets/tape/unified/`。校准整图不用于应用背景。

所有几何与材质由上述脚本定义。字体、文字和操作图标由应用实时绘制。

`startup/` 保存八分之一线性分辨率的机芯图集，保留全部旋转相位与接合帧。首帧使用此图集；完整图集在后台解码并准备原生绘制缓存，就绪后沿用当前姿态绘制。两套图集共用世界坐标、投影和锚点，切换精度时保持布局与机械动作连续。

仅重建启动图集时执行：

```sh
python Resources/Artwork/Tape/build_startup_assets.py \
  --source-dir Resources/Artwork/Tape \
  --output-dir Resources/Artwork/Tape/startup
```
