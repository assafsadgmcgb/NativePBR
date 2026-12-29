# Build-MaterialMips：底色、金属覆盖和法线方差联合 mip

对齐的低层 mip 要一次生成。不要先跑旧 Build-MetalCoverageMips 再将其遮罩喂给 Build-NormalMips，也不要把方差烘焙结果再次当原始输入。新工具从同一组原始顶层像素计算配对底色、覆盖和法线方差。不重写原始文件或法线 DDS。输出是两张 RGBA8 DDS（不重新压缩，保留解码后的顶层像素，文件比 BC 格式大）及 JSON 报告。

## Windows 用法

需要 Python 3.11+、NumPy、Pillow（建议新版本以解码 BC7）。底色、遮罩及法线必须尺寸一致、UV 对齐、为同一材质的 2D 二次幂纹理；工具不能识别错用的 UV。使用新的输出目录。

    python -B .\Tools\Build-MaterialMips.py "D:\Textures\lance_d.dds" "D:\Textures\lance_mro.dds" "D:\Textures\lance_n.dds" "D:\Tests\lance-combined" --layout mro --alpha-role unused --base-space auto --normal-encoding rgb

| 布局 | R | G | B | A |
| --- | --- | --- | --- | --- |
| mro | 金属度／覆盖 | 粗糙度 | AO | unused，或 height（仅原生 _height_mro 命名） |
| orm | AO | 粗糙度 | 金属度／覆盖 | unused |
| rmaos | 粗糙度 | 金属度／覆盖 | AO | native-specular（NativePBR 倍乘）、cs-f0（CS 介电反射率）、unused（有意不用 Alpha） |

- Auto 依据 sRGB DXGI 或明确图像 sRGB／linear 标签；旧 DXT 和未明确的 UNORM 的底色不会猜。指定 --base-space srgb 或 linear 等于声明底色原始编码，不凭贴图文件名猜测、不改顶层数值。带冲突声明、ICC、预乘 Alpha、线性遮罩／法线却标 sRGB、没有连续 Alpha 的高度或反射率资料会被拒绝。RGBA 带常量 Alpha 不代表它就是有效高度／F₀；由作者确认 A 角色。
- RGB 法线用 --normal-encoding rgb；BC5 UNORM 或双通道 XY 贴图用 xy-unorm，重建 Z。不要传未转换的 BC5 SNORM、DXT5nm swizzle、物体空间或方向不明的法线。本工具不转换法线贴图，也不会写入 Alpha 通道作为新的法线数据。
- 底色 RGB 在线性域拟合金属和介电贡献，再写回原声明的编码；底色 A 始终按线性平均，不做 Alpha Test 覆盖校正。遮罩为线性数据；A 在所有角色下仅按面积平均，不反转高度、不进行透明度操作、也不改变 F₀ 的作者倍率。CS 独立位移贴图不属于 RMAOS，保持原样。非粗糙度通道不参与法线方差修正。
- 低层用原始粗糙度四次方矩和原始法线均值长度计算，每级只叠加一次方差，不把上一层已补偿的粗糙度当输入。它是参考法线方差与资产预滤波的 NativePBR 近似，不是 Epic 的位相同复现。
- 核对 JSON 报告后，将两个 DDS 一起放入同一个 MO2 测试覆盖模组，保留原相对路径和命名。按 JSON 在匹配材质项设置 BakedNormalVariance=1，只关闭基底运行时重复读取贴图方差；几何导数及独立清漆继续各自处理。BaseColorSpace=2/1 分别明确指定 sRGB／线性；RmaosMode 按现有材质定义保留或对照报告确认。不要自动改现有 SpecularMultiplier、RmaosAlphaOverride 或 RoughnessMultiplier。
- A/B 固定模型、视角、距离、ENB、天气、曝光和法线文件，比较近景、拉远和运动中的金属串色及亮点闪烁。离线通过不等同于实机观感通过。


## 检查 MO2 实际覆盖来源

在已解压包的根目录执行（把示例档案名和模型路径改成实际值）：

    .\Tools\Inspect-Mo2Materials.ps1 -Instance 'E:\SkyrimMO2' -Profile 'My Profile' -Nif 'meshes\Royal Lance\Royal Lance.nif' -MaterialReport

报告按 NIF 形状块列出底色、法线、立方图、遮罩和自发光槽，给出按指定 MO2 档案推算的松散文件胜出者及被覆盖文件。对于可读取的 DDS，还列出分辨率、mip 数、显式 sRGB 标记、Alpha 存储与角色提示。旧 DDS 的底色传递函数和 RMAOS 的 Alpha 含义不会仅凭文件格式推断；核对材质的 BaseColorSpace、RmaosMode 和 RmaosAlphaOverride。

这是离线预测。单独指定的 BSA／ESP 可用原有 -Archive／-Plugin 路径检查，但报告不会解码 BSA 内 DDS，不能证明游戏实际采集的 SRV、Papyrus／插件替换、热加载或某帧选中的反射。游戏内用 NativePBR 的实时材质诊断和日志核对。若传入绝对 NIF 路径，报告检查该文件本身，而不声称它是 MO2 胜出的模型。

## 依据

- [Community Shaders TruePBR：RMAOS 槽位与 RGBA](https://github.com/community-shaders/skyrim-community-shaders/blob/dev/src/TruePBR/BSLightingShaderMaterialPBR.h)
- [Khronos glTF：底色 sRGB 与金属／粗糙度线性编码](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#metallic-roughness-material)
- [Epic Composite Texture：依据法线变化调整低层粗糙度](https://dev.epicgames.com/documentation/unreal-engine/composite-texture?application_version=4.27)

## 0.51：分图输入
python Tools/Pack-MaterialMask.py --metallic metal.png --roughness rough.png --ao ao.png --layout mro --alpha-role unused --output sample_mro.dds

源图须为相同尺寸、UV 对齐的 8 位线性灰度 PNG。已有光泽度请明确用 --gloss 代替 --roughness。输出目录须存在，不覆盖文件。此工具生成顶层 DDS 中间件，随后将底色、遮罩及法线交给 Build-MaterialMips，安装配套输出而非中间件。高度用 height 并提供 --alpha，文件以 _height_mro 命名；CS RMAOS 用 cs-f0，原生 RMAOS 用 native-specular，均提供自己的 --alpha。Alpha 不是互换通道。无 Alpha 的新材质建议用 MRO/ORM。

依据：CS 材质源码 https://github.com/community-shaders/skyrim-community-shaders/blob/dev/src/TruePBR/BSLightingShaderMaterialPBR.h
Khronos ORM 约定 https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Vendor/MSFT_packing_occlusionRoughnessMetallic/README.md
Filament AO 源码 https://github.com/google/filament/blob/main/shaders/src/surface_ambient_occlusion.fs
Unreal 法线粗糙度 mip 原理 https://dev.epicgames.com/documentation/unreal-engine/composite-texture
0.53：修复 DX10 BC1/BC2/BC3 的 sRGB 格式在部分 Pillow 版本无法读取的问题。原图不改，输出仍按 sRGB 处理。
