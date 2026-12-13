# NativePBR for Skyrim SE

NativePBR adds physically based lighting to compatible Skyrim SE Environment Map materials. This ENB build targets **Skyrim SE 1.5.97 and SKSE 2.0.20**.

## 0.60 Diagnostics 正式发行

本分支包含 0.60-dev Diagnostics 源码。隔离实测中，「真龙之躯」在 Lamplighter 1.2.0 的 `01400201` 路径下进入 PBR。正式游戏的 `01404201`（`DEFSHADOW`）已确认回退，建议在隔离 MO2 档案中测试。

- [0.60 Diagnostics 发行与下载](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.60-dev)
- [0.60-dev 中文更新说明](docs/0.60-dev.zh-CN.md)

## 0.33 历史发行

- [下载 0.33 的 MO2 安装包](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.33)
- [中文功能教程](docs/usage.zh-CN.md)
- [Optional PGLite 2.4.0 compatibility build](https://github.com/assafsadgmcgb/PGPatcher/releases/tag/pglite-2.4.0-nativepbr.1)
- [Example settings](config/NativePBR.example.ini)

## 实机演示

https://github.com/user-attachments/assets/12f35a6b-825e-4da4-aed1-0bcbc9157e8d

[下载原始画质 MP4](https://github.com/assafsadgmcgb/NativePBR/releases/download/v0.33/NativePBR-demo.mp4)

## 安装与使用

1. 在 MO2 安装 Release 中的 NativePBR-0.33-SE1597-ENB.zip。停用旧版 NativePBR，保留整包的 DLL、两套着色器和监视配置。
2. 用 SKSE 启动游戏。支持的 NIF 形状使用 Environment Map 材质，第 5 号环境遮罩槽可指定 *_mro.dds、*_orm.dds 或 *_rmaos.dds。第 4 号槽可沿用模型的环境立方贴图。
3. 安装 SKSE Menu Framework 后，打开「NativePBR → 光照与材质」。按「保存设置」将配置写到 MO2 生效的 Data/SKSE/Plugins/NativePBR.ini。

## 功能入口

| 功能 | 从哪里开始 |
| --- | --- |
| 基础 PBR、静态环境反射 | 穿上兼容的 Environment Map 装备后自动启用。支持 MRO、ORM 和 RMAOS。 |
| 昼夜及室内调光、微阴影 | 展开对应场景分组或「材质与光源」。 |
| 动态镜面与漫反射 | 先勾选「动态反射与环境光 → 启用动态环境探针」。想影响表面照度，再调场景分组的「动态探针漫反射」。 |
| 湿润、流水、雨滴和水膜 | 调高「装备湿润与雨水 → 装备湿润」，在室外雨天观察。 |
| 绒毛、微闪、清漆、透射与散射 | 进入「多材质覆盖」，按真实遮罩路径选中部位，再展开效果组。 |
| MRO 视差、模型接入与热重载 | 在模型的环境遮罩槽绑定正确打包的 DDS，可编辑生效的松散 DDS 和受监测的 NIF 材质。 |

[逐项开启步骤、贴图通道表和故障排查](docs/usage.zh-CN.md)

本版在隔离 ENB 档案验证了风宅灯光变化、溪木镇昼夜和雨天，以及游戏菜单中的 A/B 与单材质保存。

## Build and attribution

Use x64 MSVC and run the installer build with your Skyrim SE 1.5.97 shader archive.

    ./tools/Build-Plugin.ps1 -ShaderArchive "<Skyrim installation>/Data/Skyrim - Shaders.bsa"

See [PGLite compatibility](compat/README.md) for the optional downstream patch. The Lighting reference in vendor/aers comes from [aers/Skyrim-SE-Shader-Tools](https://github.com/aers/Skyrim-SE-Shader-Tools/tree/b54d184a5c3acc25c60e6666a46c68b09a3759ed) and retains its [MIT license](vendor/aers/LICENSE).
