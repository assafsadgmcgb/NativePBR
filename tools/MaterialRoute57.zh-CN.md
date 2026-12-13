# NativePBR 0.57-dev 材质分流（实验候选）
目标：Steam Skyrim SE 1.5.97 / SKSE 2.0.20 / ENB，Lamplighter 1.2.0。正向路径仅限已观察的 Lighting 技术 0x01400201，不等于支持其他技术或 Lamplighter 1.3.x。

- 保留 Lamplighter 的像素着色器创建和普通材质路径。禁用条件、未知模块、未知技术、着色器签名不符或实际绑定和引擎记录不一致时，沿用旧逻辑。
- 环境变量 NATIVEPBR_LAMPLIGHTER_MATERIAL_ROUTE=1 仅可选开启实验分流。不要设系统级变量，不要关闭 NativePBR 的 PreserveEnbShaders。使用隔离启动器环境；默认不开启，不改变 0.56 行为。
- 检查 Lamplighter 的 SKSE 版本、实际创建调用者、已观察的着色器标识与长度、没有动态类链接，检查 Basic/Dry/Advanced 三种 NativePBR 着色器的输入及输出签名。仅在对应的显式 PBR 材质准备中临时替换。
- 复用原有的所有权判断：仅当当前着色器/资源仍是 NativePBR 安装的值才恢复，避免覆盖 ENB 在之后的变化。没有接入 Lamplighter 的私有逐灯数据；PBR 装备不保证继承它的额外灯光或阴影。
- 离线检查：三个签名版本和 12 个破坏样例；普通/非匹配技术、签名、调用者、ENB 模式等保护门；288 个像素着色器与 0.54 一致。正式渲染和画面效果须以隔离运行实测日志为准。0.54 关闭 bPatchLightingShaders 的已验方案不受影响。
- 源码的 Test-MaterialRoute57.cpp 使用本机已有的 D3D11 捕获作为外部测试输入。没有在包里附带 Lamplighter DLL 或任何第三方着色器捕获。
