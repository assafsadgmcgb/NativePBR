# NativePBR 0.54：纹理热更新和房间反射

- 同一视图、或不同 sRGB/线性视图指向同一底层纹理时，热更新直接沿用现有数据。避免将资源复制到自身，也不保存对自身的私有 COM 引用。真正的不同纹理仍按原来条件检查后复制。
- 全局环境反射倍率或显式材质反射倍率为零时，不再解析或绑定无效房间立方图。继承的游戏材质参数仍沿用原路径；不猜测游戏的运行时倍率。打开反射时原有探针、贴图重载、环境回退与 ENB 路由不变。
- 沿用 0.53 的 288 个像素着色器，构建过程重新校验哈希与编译输入。不混装不同版本的 DLL 和着色器。
- 日志中的 ENB 挂钩、SKSE 菜单注册、游戏进场和实际菜单交互分别判断，不能互相替代。软件回归不是游戏帧率。若在自己的 MO2 档案复测，从独立副本启动并备份 INI。

参考：
Microsoft CopyResource（源与目标必须不同）：https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-copyresource
Microsoft ID3D11View::GetResource：https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11view-getresource
Mod Organizer 2 命令行源码：https://github.com/ModOrganizer2/modorganizer/blob/master/src/commandline.cpp
SKSE Menu Framework 用法：https://github.com/Thiago099/SKSE-Menu-Framework-2/blob/main/Usage.md
