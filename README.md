# NativePBR · Skyrim SE 装备材质与 ENB 光照

**简体中文** | [English](README.en.md)

**当前版本为 0.99 RC History3（H3）**。NativePBR 是一个 SKSE64 插件，为使用兼容 Environment Map 材质的装备提供基于物理的渲染。金属盔甲、皮革、布料可以分别控制粗糙度、反射和遮蔽，也可以叠加清漆、绒毛或雨水。普通装备需要适配模型和贴图，安装插件不会自动转换全部材质。

**[下载 H3 安装包（MO2）](https://github.com/assafsadgmcgb/NativePBR/releases/download/v0.99-rc-history3/NativePBR-0.99-RC-History3-Candidate.zip)** · [H3 发布说明与校验文件](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.99-rc-history3) · [全部版本](https://github.com/assafsadgmcgb/NativePBR/releases)

[安装与升级](#install) · [功能一览](#features) · [材质接入](#materials) · [设置与排查](#settings) · [未完成项](#limits) · [开发路线](#roadmap) · [源码构建](#build)

> H3 已在 GitHub 公开发布，仍处于 RC 阶段。建议先在独立 MO2 档案验证。混合反射属于可关闭的实验功能，当前推荐固定原生分辨率。完整验收范围见 [0.96–0.99 实现状态与待验收项目](docs/STATUS-0.96-0.99.zh-CN.md)。

<a id="install"></a>
## 安装与升级

| 项目 | H3 的适用范围 |
| --- | --- |
| 游戏 | Windows x64，Steam 版 Skyrim Special Edition **1.5.97**。此 DLL 针对该运行时构建，不适用于 1.6.x 或 VR。 |
| 启动器 | SKSE64 **2.0.20**，在 MO2 中通过 SKSE 启动。 |
| 光照环境 | 实测使用 **ENB 0.505**，保留自己的 ENB 预设、天气和光照依赖。安装包不含 ENB。其他 ENB 版本未验证。 |
| 装备 | 至少准备一件已适配 NativePBR 的装备，或按下文制作材质。 |
| 可选菜单 | SKSE Menu Framework 提供游戏内中文设置。没有菜单时可使用 INI。 |
| 实测范围 | H3 发布包在固定原生 2560×1600 下完成三轮实机回归。动态分辨率、DLSS 与其他升频组合未纳入本版验收。 |

### 用 MO2 安装

1. 从 [H3 Release](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.99-rc-history3) 下载 **NativePBR-0.99-RC-History3-Candidate.zip**。页面上的 Source code 用于开发，不能作为 MOD 安装。
2. 升级前备份个人的 `NativePBR.ini` 和 `WatchedNifs.txt`。将 ZIP 作为独立模组导入 MO2，安装根目录应直接看到 `SKSE`。停用旧版 NativePBR，保留旧版文件以便回退。
3. 在 MO2 的「数据」页核对下表中的文件来源。DLL 和 Main、Basic、Dry 三套着色器必须来自同一构建，每套 96 个，共 288 个。尤其检查 `overwrite` 和其他模组是否覆盖了配置或部分着色器。
4. 首次使用可以先保留默认设置。如需手动配置，将示例复制到独立配置模组的 `SKSE/Plugins/NativePBR.ini`，已有个人配置时按需合并。示例文件本身不会替换个人配置。
5. 通过 SKSE 启动游戏，装备已适配的物品，切到第三人称查看受光和反射。按下文检查加载与材质日志，再逐项启用可选功能。

| 相对游戏 Data 的路径 | 用途 |
| --- | --- |
| `SKSE/Plugins/NativePBR.dll` | SKSE 插件 |
| `SKSE/Plugins/NativePBR/` | 主着色器、技术映射及 `Basic/`、`Dry/` 两套变体 |
| `SKSE/Plugins/NativePBR/NativePBR.example.ini` | [示例配置](config/NativePBR.example.ini) |
| `SKSE/Plugins/NativePBR.ini` | 实际读取与保存的个人设置，位于 DLL 同级 |
| `SKSE/Plugins/NativePBR/WatchedNifs.txt` | 可选的 [NIF 监视清单](config/WatchedNifs.txt)，启动时读取 |

**回退**　退出游戏，停用 H3，恢复旧版模组、配置和优先级，再检查 DLL 与着色器来源。请勿只替换 DLL。H2 与 H3 的着色器也不可混用。

<details>
<summary>核对 H3 安装包和 DLL 的 SHA-256</summary>

在下载目录打开 PowerShell，运行以下命令。

~~~powershell
Get-FileHash -Algorithm SHA256 -LiteralPath .\NativePBR-0.99-RC-History3-Candidate.zip
~~~

- 安装包为 `b370b63b669da0b00f4799cad0499519533a6681e6bc50a063fc63a584c84f18`
- 解压后的 NativePBR.dll 为 `bf6cce627a80e090eac9a02c0c776034453d6af7a4829a7fb6abdc4a18f2c7a3`

</details>

<a id="features"></a>
## H3 已有功能

| 系统 | 能做什么 | 使用条件与边界 |
| --- | --- | --- |
| 基础 PBR | 金属度、粗糙度、GGX 微表面高光、菲涅耳、BRDF 查找表、法线、弯曲法线、自发光与高光保色 | 依赖正确的 NIF 材质和通道布局，可对不同遮罩分别覆盖参数。 |
| 高级材质 | 各向异性、带颜色和独立法线的清漆、绒毛、闪点、薄层透光与近似散射 | 适合拉丝金属、漆面与织物。需按材质设置，不包含人物专用皮肤散射模型。 |
| 表面视差 | 高度步进、交点插值、角度与距离衰减，保留透明度原始 UV | 使用支持的技术变体和高度遮罩。高级视差自阴影仍在规划中。 |
| 环境反射 | 静态立方图、ENB 动态立方图、GGX 过滤、NativePBR 动态探针、房间反射盒与局部投影 | 自有探针和房间图需配置。房间图缺失时回退到其他可用来源。 |
| 实验性混合反射 | 结合历史屏幕空间反射（SSR）、场景射线查询和环境反射。基底、清漆、水膜使用独立方向与粗糙度 | 依赖游戏 SSR、ENB Reflection、有效 Amount 和历史资源。Amount 为零时不会强行恢复该项贡献。 |
| 间接光与遮蔽 | 区分材质、顶点、屏幕空间和镜面遮蔽，支持微阴影、暗金属补偿、凹槽补光与室外日间补光 | 使用 ENB 的 AO、间接光、天空光和 IBL 色调来限制重复补光，最终合成仍由 ENB 执行。 |
| 光源 | 方向光、点光源、近似反弹光、发射半径、Lamplighter 材质分流与指定版本的网格灯光接入 | 兼容路径按版本和资源条件启用，无法保证所有魔法和粒子光源均已覆盖。 |
| 天气与湿润 | 天气混合、雨量响应、流水、雨滴法线、积水、近似遮雨、孔隙率和分层水膜 | 需要启用湿润并配置相应材质。持续吸水、自然干燥和涉水效果尚未完整实现。 |
| 画面稳定 | 镜面抗锯齿、法线方差过滤、运动重投影、深度拒绝、历史过期检查、切景清空与渐入 | 包含视角切换、传送及读档保护。抗闪烁收益仍需在更多材质上量化。 |
| 编辑与诊断 | 昼夜和室内分组、材质预览、调试视图、松散 DDS 与受监视 NIF 材质重载、遮罩与 Mip 制作工具 | 部分逐绘制统计仅用于开发测试，发布 DLL 已移除额外的测试计时和回读。 |

### H3 相对 H2 的变化

H2 检查历史反射的来源视口，在尺寸不匹配时拒绝旧数据。H3 进一步让同一帧的照明过渡使用统一时间，并让完全拒绝时的信任度精确归零。H3 保留了原有的 AO、SSIL 和 IBL 强度，未修改用户的夜间 ENB 参数。

<a id="materials"></a>
## 如何给装备接入 PBR

在兼容的 NIF 形状上使用 Environment Map 材质。按从 0 开始的槽位编号，第 4 号槽可使用环境立方贴图，第 5 号环境遮罩槽指定下列 DDS。文件名后缀和实际通道必须一致，单纯改名不会交换通道。

| 遮罩后缀 | R | G | B | Alpha |
| --- | --- | --- | --- | --- |
| `_mro.dds` | 金属度 | 粗糙度 | AO | 不作为高度读取 |
| `_orm.dds` | AO | 粗糙度 | 金属度 | 不作为高度读取 |
| `_rmaos.dds` | 粗糙度 | 金属度 | AO | 默认调节非金属 F0 倍率。可用 RmaosMode 切换解释方式。 |
| `_height_mro.dds` | 金属度 | 粗糙度 | AO | 高度，白色为最高点。仅适用于支持视差的变体。 |

例如，要给一块已经使用 MRO 遮罩的肩甲增加清漆，可在个人 INI 中添加以下独立材质段。将路径换成该部位实际使用的遮罩，编号选择尚未使用的值。

~~~ini
[Material.1]
Mask=textures/armor/example/shoulder_mro.dds
CoatWeight=0.35
CoatRoughness=0.20
~~~

建议先在同一视角观察未加清漆的基底，再逐项调整。使用完整 Data 相对路径可避免同名文件误匹配。另见 [材质参数](tools/Parameters.zh-CN.md)、[材质 Mip](tools/MaterialMips.zh-CN.md) 和 [遮罩打包工具](tools/Pack-MaterialMask.py)。

<a id="settings"></a>
## 常用设置与排查

安装 SKSE Menu Framework 后，在菜单中打开 **NativePBR → Lighting 光照与材质**。调整后点击「保存设置」写入 INI。更改 ENB 挂钩或启动兼容选项后请重启游戏。

| 想调整的效果 | 示例 INI 中的起点 |
| --- | --- |
| 镜面抗锯齿与暗金属 | `[Surface]` 的 `SpecularAA=1.15`、`DarkMetalReflection=0.65`。先检查环境反射是否有有效来源。 |
| 微阴影 | `[Surface]` 的 `MicroShadows=0`，默认关闭。 |
| 动态探针 | `[Probe]` 的 `Enabled=0`。可从「动态反射与环境光」启用。它与 ENB 动态立方图分别控制。 |
| 湿润与水膜 | `[Wetness]` 的 `Weight=0`。先调整湿润权重，再按材质设置 `WaterFilm`、`WaterRoughness` 和 `Porosity`。 |
| 房间反射 | 在 `[SkyVolume]` 配置单元、范围、淡出距离和 `ReflectionMap`，再给材质设置正值 `LocalReflection`。 |
| ENB 反射与间接光 | `[Compatibility]` 下分别检查 `EnbReflectionFilter`、`EnbIndirectBalance`、`EnbScreenLighting`、`EnbSkylightField` 和 `EnbIblTint`。关闭反射过滤也会影响历史采样。 |

**怎样确认已生效？** 正常启动后打开 `%TEMP%\NativePBR.log`。指定环境变量 `NATIVEPBR_LOG` 时以该路径为准。

- 找不到加载记录时，检查运行时、SKSE 启动入口以及 MO2 中实际生效的 DLL。H3 仍会输出 `NativePBR 0.99-dev F ENB lighting: SKSE plugin loaded.`，区分 H2、H3 请核对上文 DLL 哈希。
- 插件已加载但装备没有变化时，先让装备进入画面，再查找 `activated named MRO material`、`ORM` 或 `RMAOS`。这类记录说明该布局曾被激活，不能单独证明某个具体部位已适配。继续检查第 5 号槽、遮罩后缀、文件覆盖和技术变体。
- 没有菜单时，检查 SKSE Menu Framework 及字体。菜单不可用时仍能读取个人 INI。修改无效时优先检查 MO2 的 `overwrite` 和配置文件路径。
- 金属过黑时，先核对粗糙度、金属度通道、反射倍率及环境图。原 ENB 预设夜景也可能压暗，建议保留原预设并在副本中对照。

<a id="limits"></a>
## 未完成的功能与验收缺口

| 专项 | 还需要完成的工作 |
| --- | --- |
| 0.96 抗闪烁 | 扩大静止、慢转、快转和拉远对照，分离锐化、抖动和探针刷新的影响。已有慢转数据未显示明确的抗闪烁收益。 |
| 0.97 间接光 | 校准室内外补光权重，补测有色室内 IBL、微阴影、天气过渡与夜间黑金属。原预设下暗部仍可能丢失层次。 |
| 0.98 阴影 | 逐帧检查移动云影、远景、屋檐明暗交界和多点光叠加，防止重复压暗与闪烁。 |
| 0.99 反射 | 离线测试发现射线起点过屏幕边界和命中点越过明暗交界时可能跳变。H3 尚未修正。还需标定局部投影、粗糙度过渡、遮挡回退及清漆和水膜双高光。 |
| 性能与稳定性 | 排查历史快照耗时峰值和早期连续采集停滞，补齐帧时间、显存和资源增长对照。单次绘制耗时不能换算成整帧性能。 |
| 最终回归 | 用同一套最终 DLL 与着色器覆盖代表性材质、天气、室内外、读档和回退。前期专项证据不等于 H3 已复跑所有场景。 |

运行中动态缩放曾出现画面重复，停用插件后也能复现。当前未确认根因，未列为已修复。更多样本、数据和验收条件见 [专项状态清单](docs/STATUS-0.96-0.99.zh-CN.md)。

<a id="roadmap"></a>
## 开发路线

以下是开发计划，版本号不代表发布日期。详细内容见 [0.95–2.50 开发路线图](docs/ROADMAP.zh-CN.md)。

| 阶段 | 目标 |
| --- | --- |
| 0.95 | 单独排查固定内存占用与持续增长。 |
| 0.96–0.99 | 完善上述时序、光照、阴影与混合反射，完成性能和场景回归。 |
| 0.99.1–0.99.4 | Complex Material 自动兼容、高级视差自阴影、ENB 湿润协调、动态光源协调。 |
| 0.99.5–1.00 | 综合性能、稳定性、配置迁移、兼容诊断与正式发布验收。 |
| 1.10–1.70 | 高级天气、人物皮肤与眼睛、装备材质、涉水、智能适配、性能管理及多 ENB 环境。 |
| 2.00–2.50 | 逐步扩展到建筑、地形、植被、生物、特殊材质与跨场景协调。 |

<a id="build"></a>
## 源码构建与历史版本

使用 VS 2022 x64 Build Tools、Windows SDK 和 PowerShell 7。取 [H3 标签源码](https://github.com/assafsadgmcgb/NativePBR/tree/v0.99-rc-history3) 或本分支源码，将配套安装包解压到独立参考目录。在源码根目录执行以下命令，参数目录应直接包含 `techniques.txt`、`Basic` 和 `Dry`。

~~~powershell
.\build.cmd "D:\Reference\SKSE\Plugins\NativePBR"
~~~

构建输出在 `build/staging/SKSE`。不要直接输出到正在使用的游戏或 MO2 模组目录。第三方代码包括 [aers 的 Lighting 参考](https://github.com/aers/Skyrim-SE-Shader-Tools/tree/b54d184a5c3acc25c60e6666a46c68b09a3759ed)（[许可](vendor/aers/LICENSE)）及 [MinHook 许可与署名](vendor/MinHook/LICENSE.txt)。

**历史发布**　[H2](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.99-rc-history2) · [0.94](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.94-dev) · [0.93](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.93-dev) · [0.92](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.92-dev) · [0.60 Diagnostics](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.60-dev) · [0.33](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.33)

**旧版资料**　[0.60 更新说明](https://github.com/assafsadgmcgb/NativePBR/blob/v0.60-dev/docs/0.60-dev.zh-CN.md) · [旧版使用指南](https://github.com/assafsadgmcgb/NativePBR/blob/v0.60-dev/docs/usage.zh-CN.md) · [0.33 实机演示](https://github.com/user-attachments/assets/12f35a6b-825e-4da4-aed1-0bcbc9157e8d) · [下载 0.33 演示 MP4](https://github.com/assafsadgmcgb/NativePBR/releases/download/v0.33/NativePBR-demo.mp4) · [可选 PGLite 兼容版本](https://github.com/assafsadgmcgb/PGPatcher/releases/tag/pglite-2.4.0-nativepbr.1)
