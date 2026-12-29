# NativePBR 0.93-dev

[GitHub Release 与安装包](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.93-dev)

增加经版本校验的扩展网格灯光支持、室外日间暗部补光和升频环境下的材质过滤，调整资源缓存回收。

**适用环境**　Skyrim SE 1.5.97、SKSE 2.0.20、ENB 0.505。保留原构建标识，正式发布该构建不代表通过 1.00 稳定版验收。

**已知限制**　升频环境下的过滤可能损失细节。重复访问两处场景不能代表长时间跨地图运行。

### 下载与安装

- MO2 用户安装 `NativePBR-0.93-dev-ENB-IsolatedCandidate.zip`，保留个人 INI，停用旧版 NativePBR。DLL 与全部 288 个着色器须配套切换。回退时停用本包并恢复原版优先级。
- 源码见本页 Source code 或[对应版本标签](https://github.com/assafsadgmcgb/NativePBR/tree/v0.93-dev)。随附的两份中文文档以 H3 为进度基准，早期版本没有包含所有后续功能。
- [开发路线图](https://github.com/assafsadgmcgb/NativePBR/blob/v0.93-dev/docs/ROADMAP.zh-CN.md) · [0.96–0.99 未完成项与验收条件](https://github.com/assafsadgmcgb/NativePBR/blob/v0.93-dev/docs/STATUS-0.96-0.99.zh-CN.md)

安装包 SHA-256 为 `6eeb2d34bb9a980fffb746073dfede3dfed859ccf553134aad18f9d63d66e18e`。

### 从源码构建

使用 VS 2022 x64 Build Tools、Windows SDK 和 PowerShell 7。解压本标签的配套安装包，运行 `build.cmd "D:\Reference\SKSE\Plugins\NativePBR"`，参数指向包含 techniques.txt、Basic 和 Dry 的目录。使用独立构建目录，保留用户配置。第三方许可见 vendor。源码快照不含本机自动化驱动、游戏数据或私人配置。
