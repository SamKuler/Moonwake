# 磁带机部件

部件由 Blender 离线生成，应用通过 JUCE 分层绘制。运行时不创建三维场景。

`projection.py` 定义 28° 俯视相机，横向为 X，机身后方为 Y，竖直方向为 Z。机身宽 10 个世界单位，相机与目标点相距 41 个单位。每个部件的取景范围由传感器偏移和像素密度决定，相机位置与光轴保持固定。上倾的前面板与成像平面平行。

`asset-contract.json` 记录相机、光源、物理尺寸、部件锚点和导出比例。渲染器以相同的透视公式计算卷带上表面、侧壁和后方带段。默认皮肤把机芯、仪表与可选的专辑封套作为一个整体居中。播放操作集中在机身上，点击屏幕中的封面可展开封套。

`render_panel.py` 在原机芯场景中给折弯外壳开孔，安装显示屏、双表头、音量旋钮、六颗按键和三挡拨杆。`build_joint_body.py` 在折弯下方分离机芯图集，前面板上缘与机芯重叠 8 个逻辑像素。面板宽 1000、高 200，`assets.tape_panel.layout` 记录控件投影位置和各组动作的裁切范围。

`pack_panel.py` 将四帧渲染打包成 `tape_panel.png`。第一帧是完整面板，其余帧提供按下、切换图标和切换后按下的局部图像。按键和拨杆使用独立的轮廓遮罩，固定面板保留第一帧的金属反射和接触阴影。拨杆取前三帧的三个位置。表针和音量指示线保留在整机模型里，导出图集时隐藏，由播放器按当前电平和音量绘制。曲目信息、封面、进度和指示灯也由播放器更新。

卷盘法兰、孔壁、轴环和锁柄以旋转相位图集显示，图集保留场景中的实体厚度、遮挡和受光。渲染器在固定相机投影下，按角度混合相邻相位的预乘透明度图像。卷盘的开孔、锁柄和阴影沿同一方向连续过渡，轴心与外缘保持固定。底板与下法兰组成背景层，导柱、磁头、前罩和 S 形带段组成前景层。两层各有 21 帧直线位移图集，由同一个播放接合量驱动张力导柱沿滑槽移动，带段、接触阴影与反光同步变化。应用根据播放进度绘制变化的磁带卷量与后方带段。

三挡拨杆从上到下分别将 0 VU 对应到 −18、−12、−6 dBFS。

## 重建

使用 Blender 5.3 和 `requirements.txt` 中的 Pillow。输出目录与源码目录分开：

```sh
python -m pip install -r Resources/Artwork/Tape/requirements.txt
python Resources/Artwork/Tape/export_assets.py --output-dir /path/to/output
```

支持 Metal 的 Mac 可添加 `--metal` 使用 GPU 渲染。此选项只影响离线素材制作，播放器继续使用二维绘制。

输出目录包含部件 PNG、完整元数据和素材清单，`authoring/` 保留场景与中间帧。3D 播放器的机芯和面板资源位于本目录。皮肤单独绑定的控件资源位于 `Resources/Skins/Default/assets/tape/unified/`。

单独检查前面板时，在 macOS 上使用系统字体 Arial Bold 生成可编辑的 `panel.blend`、整机预览 `tape-machine.png` 和四帧面板。添加 `--proof` 可只渲染第一帧面板。

```sh
blender --background --factory-startup --python-exit-code 1 \
  --python Resources/Artwork/Tape/render_panel.py -- \
  --output-dir build-release/tape-panel --metal --beauty
```

`startup/` 保存八分之一线性分辨率的机芯图集和每逻辑单位一像素的面板图集，保留全部旋转相位、接合帧和按键状态。首帧使用这组图集。完整图集在后台解码并准备原生绘制缓存，就绪后沿用当前姿态绘制。两套图集共用世界坐标、投影和锚点。

仅重建启动图集时执行：

```sh
python Resources/Artwork/Tape/build_startup_assets.py \
  --source-dir Resources/Artwork/Tape \
  --output-dir Resources/Artwork/Tape/startup
```
