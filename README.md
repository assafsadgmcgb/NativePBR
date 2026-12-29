# NativePBR 0.99 RC History3

[GitHub Release 与安装包](https://github.com/assafsadgmcgb/NativePBR/releases/tag/v0.99-rc-history3)

合入 SSIL 专项修订，统一同帧照明过渡计时，使完全拒绝时的信任度精确归零。移除测试计时、回读和额外诊断分支。

**适用环境**　Skyrim SE 1.5.97、SKSE 2.0.20、ENB 0.505。保留原构建标识，正式发布该构建不代表通过 1.00 稳定版验收。

**已知限制**　原生 2560×1600 的三轮实机回归完成。混合反射仍属实验功能，原 ENB 夜景可能偏暗，动态缩放与升频器不在验证范围。

### 下载与安装

- MO2 用户安装 `NativePBR-0.99-RC-History3-Candidate.zip`，保留个人 INI，停用旧版 NativePBR。DLL 与全部 288 个着色器须配套切换。回退时停用本包并恢复原版优先级。
- 源码见本页 Source code 或[对应版本标签](https://github.com/assafsadgmcgb/NativePBR/tree/v0.99-rc-history3)。随附的两份中文文档以 H3 为进度基准，早期版本没有包含所有后续功能。
- [开发路线图](https://github.com/assafsadgmcgb/NativePBR/blob/v0.99-rc-history3/docs/ROADMAP.zh-CN.md) · [0.96–0.99 未完成项与验收条件](https://github.com/assafsadgmcgb/NativePBR/blob/v0.99-rc-history3/docs/STATUS-0.96-0.99.zh-CN.md)

安装包 SHA-256 为 `b370b63b669da0b00f4799cad0499519533a6681e6bc50a063fc63a584c84f18`。

### 从源码构建

使用 VS 2022 x64 Build Tools、Windows SDK 和 PowerShell 7。解压本标签的配套安装包，运行 `build.cmd "D:\Reference\SKSE\Plugins\NativePBR"`，参数指向包含 techniques.txt、Basic 和 Dry 的目录。使用独立构建目录，保留用户配置。第三方许可见 vendor。源码快照不含本机自动化驱动、游戏数据或私人配置。
