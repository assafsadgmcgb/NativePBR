# PGLite 2.4.0 + NativePBR

兼容版以 PGLite 2.4.0 的官方提交 `3f23ec6da71b3f06eb631f5cfb81b8a298bf00e5` 为基线。

它读取 Skyrim SE 模型的 Environment Map 材质和第 5 号纹理槽。识别到 `_orm.dds`、`_mro.dds` 或 `_rmaos.dds` 时，沿用 PGLite 现有的形状排除逻辑，保留该形状的材质类型、cubemap 和遮罩。文件名大小写不影响识别。若遮罩由插件记录的替代纹理集提供，补丁在对应记录的模型处理流程中保护这套纹理。普通环境遮罩和其他可处理形状走现有流程。

兼容版使用 `2.4.0+nativepbr.2` 作为运行版本名，首次启动时 PGLite 自动重建旧版材质分类缓存。

在 MO2 安装兼容包时，让包里的 `SKSE\Plugins\PGLite.dll` 覆盖原版 2.4.0 DLL。保留原模组的 INI、翻译和资源，同一个 DLL 路径以兼容版作为生效文件。NativePBR 与兼容版分别安装。对满足命名规则的模型无需进 F8 另做排除。

若已用离线 PGPatcher 生成覆盖模型，且 MO2 生效的 NIF 中已经丢失 NativePBR 材质或遮罩路径，先让原始 NativePBR NIF 生效。运行时保护只能使用实际加载的模型和纹理记录。

源码补丁为 [PGLite-2.4.0-NativePBR.patch](PGLite-2.4.0-NativePBR.patch)，在官方 2.4.0 源码根目录应用。完整构建沿用上游 PGLite 的 CMake 和 vcpkg 配置。[PGPatcher 2.4.0 发布记录](https://github.com/hakasapl/PGPatcher/releases/tag/2.4.0)

完整源码包已应用补丁。使用 MSVC 开发者 PowerShell，在源码根目录运行：

```powershell
cmake -S PGLite -B build/PGLite -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DPG_VERSION=2.4.0 -DPG_PRERELEASE=0
cmake --build build/PGLite
```

