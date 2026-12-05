# NativePBR 0.33 for Skyrim SE

NativePBR adds physically based lighting to compatible Skyrim SE Environment Map materials. This ENB build targets **Skyrim SE 1.5.97 and SKSE 2.0.20**.

- [Download 0.33 and watch the gameplay demo](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.33)
- [Optional PGLite 2.4.0 compatibility build](https://github.com/assafsadgmcgb/PGPatcher/releases/tag/pglite-2.4.0-nativepbr.1)
- [Example settings](config/NativePBR.example.ini)

## 安装与使用

1. 在 MO2 安装 Release 中的 NativePBR-0.33-SE1597-ENB.zip。停用旧版 NativePBR，保留整包的 DLL、两套着色器和监视配置。
2. 用 SKSE 启动游戏。支持的 NIF 形状使用 Environment Map 材质，第 5 号环境遮罩槽可指定 *_mro.dds、*_orm.dds 或 *_rmaos.dds。第 4 号槽可沿用模型的环境立方贴图。
3. 安装 SKSE Menu Framework 后，打开「NativePBR → 光照与材质」。按「保存设置」将配置写到 MO2 生效的 Data/SKSE/Plugins/NativePBR.ini。

## 功能

- 基于金属度、粗糙度和 AO 的直接光与环境光，支持 MRO、ORM、RMAOS 和 *_height_mro.dds 视差。
- 可选动态反射探针、装备湿润、雨滴、绒毛、微闪、清漆、薄片透射和次表面散射。
- 根据材质启用的效果自动选择基础或高级着色器，ENB 继续处理场景后期。
- 支持松散 DDS 与符合条件的 NIF 材质热重载，也可在菜单里按遮罩选择、编辑并保存多个材质覆盖。

本版在隔离 ENB 档案验证了风宅灯光变化、溪木镇昼夜和雨天，以及游戏菜单中的 A/B 与单材质保存。

## Build and attribution

Use x64 MSVC and run the installer build with your Skyrim SE 1.5.97 shader archive.

    ./tools/Build-Plugin.ps1 -ShaderArchive "<Skyrim installation>/Data/Skyrim - Shaders.bsa"

See [PGLite compatibility](compat/README.md) for the optional downstream patch. The Lighting reference in vendor/aers comes from [aers/Skyrim-SE-Shader-Tools](https://github.com/aers/Skyrim-SE-Shader-Tools/tree/b54d184a5c3acc25c60e6666a46c68b09a3759ed) and retains its [MIT license](vendor/aers/LICENSE).
