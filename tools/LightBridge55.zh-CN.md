# NativePBR 0.55-dev LightBridge（接口诊断候选，不是兼容成品）

目标：让 Lamplighter 继续作为额外局部灯的唯一来源；NativePBR 只在自己的 PBR 绘制补算确认未被 Skyrim／ENB 计算的灯。不修改正式档案，不改 Lamplighter.dll 或其内部数据格式，不关闭 PreserveEnbShaders，不扩大着色器哈希白名单。

## 当前已实现
- 诊断 DLL 沿用 0.54 的 288 个像素着色器。仅当设置 NATIVEPBR_LIGHT_BRIDGE_TRACE=1 并通过 NATIVEPBR_TRACE_MATERIAL 指定材质时，观察该材质绘制时 D3D11 已经绑定的 b2/b13 缓冲区尺寸、t33–t36 视图类型以及替换决策，默认不启用。只查询绑定，不读取其内容，不改变任何 GPU 状态。
- src/LocalLightSelectionPrototype.h 是未接入绘制的离线原型，接收同帧同区域的完整快照，剔除已被 Skyrim／ENB 使用的稳定 ID、重复灯、遮挡或可见性未知的灯；最多选择 4 盏，距离和辐射强度共同排序。输入不同帧、不同区域、不完整、含冲突 ID 或非有限数时回退旧逻辑。
- Lamplighter 1.2.0 实际 DLL 的导出是 SKSEPlugin_Load、SKSEPlugin_Query、SKSEPlugin_Version、LamplighterStats；未找到公开的逐灯快照 ABI。统计导出不当作灯光列表调用。
- 源码参考：Community Shaders 的 LightLimitFix.cpp（https://github.com/community-shaders/skyrim-community-shaders/blob/dev/src/Features/LightLimitFix.cpp）提供分区裁剪思路。本原型不复制其捕获、阴影或全局渲染 Hook。

## 尚未完成
- 正式 MO2 开着时不启动独立后台测试，不接管或关闭用户窗口。
- 隔离 A/B：保持 Lamplighter 启用，比较 bPatchLightingShaders=0/1。同一真龙之躯绘制里，观察附加绑定是否还存在，是否可能来自其他组件。绑定不为空不代表字段、坐标系、可见性或所有权已验证。
- 真正接入条件：可靠的生产者数据约定，或可经运行时验证的引擎数据路径。需要稳定 ID、坐标系、衰减/颜色约定、同帧快照、区域覆盖、可见性与 ENB 已使用灯的可确定清单。没有这些就不注入额外灯。
- 不能用这个候选证明保留 bPatchLightingShaders=1 时真龙之躯已同时保留 Lamplighter 全光影和 NativePBR。
