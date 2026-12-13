# NativePBR 0.52：房间反射与验收

房间权重只取决于像素世界位置、箱体边缘和过渡距离。0.52 将其在每像素合成一次，供底材、清漆和水膜共用；三层各自用原来的反射方向、粗糙度、mip 与投影。没有有效局部权重时保留原环境回退。ENB 着色器选择与资源槽约定未改。

菜单中，读取已保存设置或恢复默认成功时会退出 A/B 和诊断画面并清除旧采样；读取失败保留现状。移除 INI 内已有材质覆盖时，现有无损写回机制不会删除用户原节，菜单明确提示该移除只在本次会话生效。

## 验收边界
- WARP：确认遮罩、混合、资源恢复和候选着色器的画面回归。其微秒数包含软件渲染与回读，不是实际 GPU 帧耗。
- 硬件：MaterialProbe --measure-room-gpu VS.hlsl A.cso B.cso。在同一适配器、同一 384×384 测试靶上热身，交错执行各版本，用 D3D11 时间戳计每次 draw；排除 disjoint 并先做 A/A 测量。它衡量的是该反射工作负载，而不是整场 Skyrim 帧率。
- 实机：隔离启动只证明实际版本 DLL、ENB 检测和菜单注册。能打开、操作或读档须各自有独立证据。不要混装不同版 DLL 和着色器。

## 原理和源码
- Lagarde / Zanuttini，箱体视差校正与局部立方图：https://seblagarde.wordpress.com/wp-content/uploads/2012/08/parallax_corrected_cubemap-gameconnection2012.pdf
- Filament，IBL 与静态探针合成：https://google.github.io/filament/Filament.html
- Community Shaders 动态立方图源码：https://github.com/community-shaders/skyrim-community-shaders/blob/dev/src/Features/DynamicCubemaps.h
- Microsoft D3D11 时间戳：https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ns-d3d11-d3d11_query_data_timestamp_disjoint
- SKSE Menu Framework 官方用法：https://github.com/Thiago099/SKSE-Menu-Framework-2/blob/main/Usage.md
