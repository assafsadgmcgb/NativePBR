# NativePBR 0.58-dev：SKSE 菜单实时设置
入口：SKSE Menu Framework → NativePBR / Lighting 光照与材质 → ENB 与 Lamplighter 兼容 → Lamplighter 材质分流。
- 默认开。运行时开关改变下一次符合条件的材质绑定，不重新编译着色器、不要求重启或重新穿戴。只有点“保存设置”才写 NativePBR.ini 的 [Compatibility] / LamplighterMaterialRoute=0 或 1。旧 INI 没此项时默认开；保留注释及未知字段。读取/恢复默认同步运行状态。
- 关闭后保留 Lamplighter 的原着色器；重新开启复用先前验过的着色器对象标记，不会出现“启动时关、后来开但没有标记”的问题。ENB 延迟替换、精确 Lamplighter 1.2.0 模块、创建来源、接口签名和已有绑定等保护不变。1.3.x 和未知技术不启用。不是逐灯融合。
- 每次绘制在进入分流分支前先用普通布尔／原子条件排除关闭或非该技术；普通材质不检查分流标记。没有增加每帧 INI 读取或着色器反射，未宣称 FPS 提升。
- 保留菜单已有的实时光照、粗糙度、反射和诊断控件；ENB 挂钩模式是启动设置，不把重启项伪装成即时生效。
- 参考：SKSE Menu Framework Usage https://github.com/Thiago099/SKSE-Menu-Framework-2/blob/main/Usage.md；Microsoft D3D11 PSSetShader https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-pssetshader 。没有直接移植 Community Shaders 的灯光代码。
