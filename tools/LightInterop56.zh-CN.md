# NativePBR 0.56-dev · Lamplighter 1.3.1 兼容预检（不是逐灯接入成品）

- 对官方 Lamplighter 1.3.1 样本做了静态兼容预检。
- 只新增启动诊断：用公开 SKSE 版本描述识别已加载的 Lamplighter，指出 1.3.0/1.3.1 + Terrain Helper 的已知阻塞，并提示 Community Shaders 共存风险。不会启停其他插件、改 INI、接管灯光或改变 ENB 选路。保留 0.55-dev 的可选诊断及离线区域筛选原型。未知版本不套用已知组合结论。
- 1.3.1 官方样本在 [ObjectLights] 中预置了 bComplexMaterial=1，但它不是 NativePBR 逐灯接口。没有证据说明关掉它可保留其余着色器，又允许 NativePBR 处理同一个材质。
- 兼容预检以 Lamplighter 1.2.0、Terrain Helper 1.1.0 和 ENB 的组合为参照。官方变更记录说明：从 1.3.0 起检测到 TerrainHelper.dll 会自行停用。因此不能把新 DLL 直接替换到正式档案。作者记录：https://www.nexusmods.com/skyrimspecialedition/mods/198592?tab=posts
- 下一步：先在隔离副本测试原 ENB + Lamplighter 1.2.0 条件；测试 1.3.1 时使用匹配的官方整包，只在另一套独立测试档案移除 Terrain Helper，并单独检验地形。确认 Lamplighter 实际工作后再做着色器/灯光 A/B，不能把 DLL 出现在加载列表当成共存。逐灯接入仍需明确数据来源、时效、稳定 ID、空间坐标和可见性。
