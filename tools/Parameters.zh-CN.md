# NativePBR 0.54 中文参数表
适用 Skyrim SE 1.5.97 / SKSE 2.0.20 / ENB。先测试独立 MO2 档案。不要混用不同版本的 DLL 和着色器。0.51 诊断快捷按钮不写入 INI；收起诊断区会恢复正常画面。
表中的范围和默认值由本版源码提取。菜单有「显示参数说明」。默认不强制提亮或压暗任何材质。

## 发黑 / 塑料感：先定位，再调参
- 调试底色、金属度、粗糙度、贴图 AO、应用后漫反射与镜面 AO，最后分别看间接漫反射、静态回退和动态探针贡献。0.50 增加原始顶点亮度、实际顶点 AO 和太阳微阴影因子；后者不含游戏阴影图或 ENB 后期。
- 底色已经黑：优先确认 MO2 实际胜出的底色、BC7-sRGB/线性标记、BaseColorSpace 以及是否重复解码。Mask、法线和 AO 不应按颜色图转换。CS RMAOS（粗糙度/金属/AO/F0）、Native MRO 与 ORM 通道不可混用；高度 Alpha 不等于介质 F0。
- 纯金属阴影黑：先确认它有可用的 HDR cubemap/探针，关闭动态反射与静态回退作 A/B；查看绝对反射倍率是否为零。纯金属没有漫反射；IndirectDiffuseEV 不会填亮纯金属。不要给全场加 ambient floor。
- 非金属间接不足：贴图和光源确认正确后，给单一材质试 IndirectDiffuseEV=0.5（约 1.41 倍间接漫反射），再在同一室内外对照。不改变直接光和自发光。
- 像塑料：区分太阳/点灯高光与环境高光；环境过强先试单材质 IndirectSpecularEV=-0.5；若直射过尖，先找反了的粗糙度、错误的 F0、重复清漆或水膜。Roughness 偏移 +0.05～0.10 只作为同材质 A/B 起点，不能给所有装备套同一个值。纯金属、布料有不同的期望反射。
- 与 CS 的对照：固定存档、太阳/灯、视角、曝光、色温和贴图；分别保存调试视图与最终图。不同后期下的屏幕亮度不能直接当 BRDF 能量差。
- 毛发：只根据明确的 Hair Tint 材质识别并保留原着色。眉毛、睫毛采用该类型时同样受保护；普通 Default/Envmap 假发不会因路径名被猜成毛发。不是 CS HairSpecular 的重实现。
- Wet：IndependentWetLayers=1 让 Porosity 的吸水与 WaterFilm 的覆盖独立。0 保留旧行为。没有膜时不靠压低基底粗糙度制造旧式湿亮。Dry 只应验证无水膜路径；不要把膜控制和全局雨量当同一个参数。

## INI 非滑条键
- [Compatibility] PreserveEnbShaders：1 优先保留 ENB 创建期的原始字节码，匹配的 PBR 绘制再替换；默认保持自动输出。
- [Compatibility] SceneOutput：0 沿用原版输出规则，1 线性，2 场景编码；只作同场景诊断，不是提亮开关。
- [Compatibility] AutomaticEffects：是否从遮罩名启用可识别的材质效果。SeparateVertexOcclusion 将顶点的亮度仅作为间接遮蔽；ForceManualBaseSrgb 只作色彩路径排查。
- [Probe] Enabled / Reprojection：动态捕捉开关／按位置重投影历史；关闭时回退静态环境。
- [SkyVolume.*] CellFormID：当前载入顺序下的完整十六进制 Cell ID。Min/Max 是世界坐标；FadeDistance 控制靠边过渡；ReflectionMap 为线性 GGX HDR DDS，现阶段默认从箱体中心投影。
- [Material.*] Mask / BaseTexture：遮罩匹配以及可选底色约束；从 Data 写相对路径。FuzzMap、CoatColorMap、CoatNormalMap、EmissiveMap、BentNormalMap、SkyMap 是相应层的可选纹理，留空时按当前资产回退/继承。
- [Material.*] Exposure / Environment / Roughness 分别是本材质曝光偏移、环境倍率、粗糙度偏移。绝对镜面倍率是 ReflectionScaleOverride，不是重新校准 ENB 曝光。

## 方法与源码
- CS True PBR / Hair： https://github.com/community-shaders/skyrim-community-shaders/blob/dev/package/Shaders/Lighting.hlsl
- CS 时序历史： https://github.com/community-shaders/skyrim-community-shaders/blob/dev/src/Features/ScreenSpaceGI.h
- NIF 类型： https://github.com/niftools/nifxml/blob/develop/nif.xml
- Khronos 材质、数据色彩空间与 AO： https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html
- Unreal Composite Texture： https://dev.epicgames.com/documentation/unreal-engine/composite-texture
- Filament 白炉及间接光： https://google.github.io/filament/Filament.html
- OpenPBR 分层： https://academysoftwarefoundation.github.io/OpenPBR/

## 源码中的可调参数


### Day / Night / Interior
|键|名称|默认|范围|作用|
|---|---|---:|---|---|
| Exposure | 亮度补偿 (EV) | 0.f | -2.f 至 2.f | 按 EV 调整材质输出，+1 为两倍。ENB 后期仍可做场景曝光。 |
| Environment | 环境反射 | 1.f | 0.f 至 3.f | 静态和动态环境镜面反射倍率。 |
| ReflectionFill | 低频反光补偿 | 0.f | 0.f 至 1.f | 混入低频环境反光，适合旧立方贴图在阴影中偏暗的材质。 |
| ProbeDiffuse | 动态探针漫反射 | 0.f | 0.f 至 1.f | 将探针估计的低频环境光混入漫反射，需启用动态探针。 |

### Surface
|键|名称|默认|范围|作用|
|---|---|---:|---|---|
| PointBounce | 局部点光间接反光 | 1.f | 0.f 至 3.f | 调节旧环境贴图路径的局部点光间接反光近似。 |
| Roughness | 粗糙度偏移 | 0.f | -0.35f 至 0.35f | 加到贴图粗糙度的偏移量，负值令高光更窄。 |
| DirectSpecular | 直射高光 | 1.f | 0.f 至 3.f | 直射高光倍率。 |
| DiffuseAO | 漫反射遮蔽 | 1.f | 0.f 至 2.f | 漫反射受 MRO 或 ORM 遮蔽的程度。 |
| SpecularAO | 镜面遮蔽 | 1.f | 0.f 至 2.f | 镜面反射受 MRO 或 ORM 遮蔽的程度。 |
| MicroShadows | 直射光微阴影 | 0.f | 0.f 至 1.f | 用材质 AO 近似直射光下凹处的微阴影。 |
| VertexAO | 顶点遮蔽强度 | 1.f | 0.f 至 1.f | 烘焙在顶点色中的遮蔽强度，0 移除暗部并保留色相。 |
| IndirectShadow | 间接光阴影 | 0.f | 0.f 至 1.f | 使用方向光阴影适度压低环境光和反射。 |
| PointEmitterRadius | 点灯发光半径 | 0.f | 0.f 至 32.f | 世界单位。0 保留旧点光高光，半径独立于灯光衰减范围。 |
| AOCavityFill | 深凹处间接光保留 | 0.12f | 0.f 至 0.5f | 仅影响命名 PBR 材质。0 按贴图原值遮蔽。 |
| LegacyCubeMipBias | 旧立方图模糊偏移 | 0.f | -2.f 至 2.f | 仅影响旧 LDR 立方图的镜面采样。 |
| SpecularAA | 镜面抗闪烁强度 | 1.f | 0.f 至 2.f | 调整命名 PBR 材质的法线方差过滤，1 为原强度。 |
| ColoredMetalDirectCalibration | 有色金属直射能量校准 | 0.f | 0.f 至 1.f | 实验选项。使用运行时 DFG 与平均菲涅耳校准有色金属直射镜面能量。 |
| ContinuousPointEmitter | 连续点灯高光 | 0.f | 0.f 至 1.f | 实验选项。有限半径由零增加时平滑衔接原灯光高光。 |
| PreserveHighlightHue | 最终限幅保留高光颜色 | 0.f | 0.f 至 1.f | 超出最终输出上限时按相同比例缩放 RGB 通道。 |

### Probe
|键|名称|默认|范围|作用|
|---|---|---:|---|---|
| SpecularWeight | 动态镜面混合强度 | 1.f | 0.f 至 1.f | 已采集方向与静态环境贴图混合，0 使用静态路径。 |
| RadianceEV | 探针辐射亮度 (EV) | 0.f | -2.f 至 2.f | 同时标定探针镜面与漫反射辐射，+1 为两倍。与 ENB 曝光独立。 |
| TransitionSeconds | 反射过渡时间（秒） | 0.45f | 0.f 至 1.f | 启用、关闭以及重建探针时，逐渐切换动态与静态反射。0 使用即时切换。 |
| CaptureInterval | 探针更新间隔（秒） | 0.20f | 0.10f 至 0.80f | 延长间隔可减少采集和预滤波开销。 |

### Wetness
|键|名称|默认|范围|作用|
|---|---|---:|---|---|
| Weight | 装备湿润 | 0.f | 0.f 至 1.f | 雨中逐渐变湿，停雨后逐渐恢复。为 0 时关闭天气湿润。 |
| RainFlow | 雨水流动 | 0.f | 0.f 至 1.f | 斜面沿重力方向的流水强度。 |
| RainDrops | 雨滴波纹 | 0.f | 0.f 至 1.f | 朝上表面的雨滴法线强度。 |
| Puddles | 局部积水 | 0.f | 0.f 至 1.f | 在平缓且朝上的湿润表面形成水膜。 |
| Shelter | 阴影遮雨 | 0.f | 0.f 至 1.f | 通过方向光阴影近似屋檐或树荫的遮雨。 |

### SkyVolume
|键|名称|默认|范围|作用|
|---|---|---:|---|---|
| MinX |  | 0.f | -1e7f 至 1e7f |  |
| MinY |  | 0.f | -1e7f 至 1e7f |  |
| MinZ |  | 0.f | -1e7f 至 1e7f |  |
| MaxX |  | 0.f | -1e7f 至 1e7f |  |
| MaxY |  | 0.f | -1e7f 至 1e7f |  |
| MaxZ |  | 0.f | -1e7f 至 1e7f |  |
| FadeDistance |  | 64.f | 1.f 至 1e5f |  |

### Material
|键|名称|默认|范围|作用|
|---|---|---:|---|---|
| FuzzWeight | 绒毛覆盖 | 0.f | 0.f 至 1.f | 绒毛覆盖与反射权重，有贴图时再乘其 Alpha。 |
| FuzzRoughness | 绒毛粗糙度 | 0.45f | 0.15f 至 1.f | 控制绒毛高光宽度。 |
| GlintWeight | 微闪高光 | 0.f | 0.f 至 1.f | 调节近距离局部颗粒高光，缩小时自动淡出。 |
| SpecularLevel | 非金属反射率 (F0) | 0.04f | 0.f 至 0.16f | 正视时非金属基底的镜面反射率，默认 0.04。 |
| CoatWeight | 清漆覆盖 | 0.f | 0.f 至 1.f | 清漆层覆盖比例，有覆盖贴图时再乘其 Alpha。 |
| CoatRoughness | 清漆粗糙度 | 0.2f | 0.045f 至 1.f | 控制涂层高光的宽度和环境反射清晰度。 |
| GlintScale | 微闪颗粒密度 | 192.f | 16.f 至 768.f | 每个 UV 单位划分的网格数，越大颗粒越细。 |
| GlintCoverage | 微闪覆盖比例 | 0.1f | 0.02f 至 1.f | 能产生微闪的网格比例，达到 1 时颗粒间的亮度差消失。 |
| GlintRoughness | 微闪粗糙度 | 0.25f | 0.05f 至 1.f | 越低越集中于镜面方向。 |
| FuzzRed | 绒毛红色倍率 | 1.f | 0.f 至 1.f | 绒毛线性红色倍率。 |
| FuzzGreen | 绒毛绿色倍率 | 1.f | 0.f 至 1.f | 绒毛线性绿色倍率。 |
| FuzzBlue | 绒毛蓝色倍率 | 1.f | 0.f 至 1.f | 绒毛线性蓝色倍率。 |
| ThinTransmission | 薄片背光透射 | 0.f | 0.f 至 1.f | 让非金属薄布在背光时透出底色。 |
| Subsurface | 次表面散射 | 0.f | 0.f 至 1.f | 柔化玉石、蜡等非金属表面的明暗交界。 |
| CoatRed | 清漆红色透射 | 1.f | 0.f 至 1.f | 清漆下方材质的线性红色滤光倍率。1 不染色。 |
| CoatGreen | 清漆绿色透射 | 1.f | 0.f 至 1.f | 清漆下方材质的线性绿色滤光倍率。1 不染色。 |
| CoatBlue | 清漆蓝色透射 | 1.f | 0.f 至 1.f | 清漆下方材质的线性蓝色滤光倍率。1 不染色。 |
| CoatF0 | 清漆镜面反射率 (F0) | 0.04f | 0.f 至 0.16f | 涂层正视反射率。0.04 约合折射率 1.5。 |
| EmissiveStrength | 自发光强度 | 1.f | 0.f 至 16.f | 独立自发光贴图的线性倍率。 |
| Anisotropy | 各向异性 | 0.f | -0.8f 至 0.8f | 按贴图切线方向拉长直接高光。正负值互换高光方向。 |
| ReflectionScaleOverride | 绝对反射倍率 | -1.f | -1.f 至 3.f | -1 沿用 NIF，0 关闭环境反射，正值替换旧材质的绝对反射倍率。 |
| AOCavityFill | 材质深凹处间接光保留 | -1.f | -1.f 至 0.5f | 负值沿用全局设置。0 按原遮罩遮蔽，其余值保留少量已存在的间接光。 |
| RmaosMode | RMAOS Alpha 解释 | 0.f | 0.f 至 1.f | 0 使用 NativePBR 倍率，1 使用 CS 的绝对介电反射率。 |
| RoughnessMultiplier | 贴图粗糙度乘数 | 1.f | 0.f 至 4.f | 先缩放贴图粗糙度，再应用偏移。 |
| RmaosSpecularMultiplier | CS 介电反射率乘数 | 1.f | 0.f 至 4.f | 仅在 CS 模式下缩放 RMAOS Alpha。 |
| DiffuseProbeWeight | 静态漫反射探针权重 | -1.f | -1.f 至 1.f | 负值使用旧材质行为。0 至 1 独立于镜面倍率。 |
| ScalarAOMode | 标量镜面 AO 模式 | 0.f | 0.f 至 1.f | 1 使用 CS 风格标量镜面 AO 和原始遮蔽。 |
| SkyReflection | 室外天空反射权重 | 0.f | 0.f 至 1.f | 天空贴图使用线性预滤波 HDR，权重代表局部天空可见度。 |
| WaterFilm | 湿润水膜覆盖 | 0.f | 0.f 至 1.f | 随天气湿润生效的独立水膜。0 沿用旧湿润效果。 |
| WaterRoughness | 水膜粗糙度 | 0.08f | 0.045f 至 1.f | 控制水膜高光的宽度。 |
| Porosity | 吸水率 | 0.5f | 0.f 至 1.f | 水膜模式下非金属基底的雨水吸收量。 |
| EnvironmentMipMode | 环境立方图类型 | 0.f | 0.f 至 2.f | 0 自动，1 GGX 预滤波，2 旧反射图案。 |
| EnvironmentMipCurve | 立方图粗糙度曲线 | 1.f | 0.25f 至 4.f | 静态立方图的感知粗糙度指数。1 为线性 mip 分布。 |
| BaseColorSpace | 底色输入色彩空间 | 0.f | 0.f 至 2.f | 0 自动，1 线性，2 sRGB。此设置独立于 ENB 输出编码。 |
| RmaosAlphaOverride | RMAOS Alpha 覆盖 | -1.f | -1.f 至 1.f | 负值读取 DDS 原值，其余值用于无独立 Alpha 的 CS 资源。 |
| SkyProbeOcclusion | 探针深度遮蔽天空反射 | 0.f | 0.f 至 1.f | 使用动态探针的已观测深度。缺少数据时保留材质设定的天空反射。 |
| SpecularAA | 材质镜面抗闪烁强度 | -1.f | -1.f 至 2.f | 负值沿用全局设置。0 关闭运行时方差过滤。 |
| BakedNormalVariance | 基底粗糙度已烘焙法线方差 | 0.f | 0.f 至 1.f | 设为 1 时保留几何抗闪烁，避免在基底上重复加入贴图法线方差。 |
| SkyDiffuseWeight | 天空漫反射权重 | 0.f | 0.f 至 1.f | 室外或已配置的室内 SkyVolume 使用 SkyMap 最粗一级的辐照度。需要 GGX 预滤波 HDR。 |
| LocalReflection | 局部反射视差校正 | 0.f | 0.f 至 1.f | 在 SkyVolume 内校正材质 HDR 环境立方图。立方图应从箱体中心采集。 |
| IndirectDiffuseEV | 间接漫反射 (EV) | 0.f | -4.f 至 4.f | 仅调整该 PBR 材质的间接漫反射。+1 翻倍；不会提亮直射、自发光或没有漫反射的纯金属。 |
| IndirectSpecularEV | 间接镜面反射 (EV) | 0.f | -4.f 至 4.f | 仅调整该材质的环境镜面反射（含清漆、水膜）。-1 减半；不改粗糙度或直射高光。 |
| IndependentWetLayers | 湿润分层模式 | 0.f | 0.f 至 1.f | 0 保留旧湿润；1 让吸水率与水膜各自生效，不用基底粗糙度伪造水膜。 |