# NativePBR 0.53：跳过无变化的 D3D11 绑定

在绑定前仍然从即时上下文读取需要的像素着色器资源槽。只有当前 SRV 和准备写入的 SRV 不同才调用 PSSetShaderResources，对连续改动按组写入。相同视图不纳入本插件持有的恢复范围；退出时仍然重新读取实际绑定，若 ENB 或游戏已替换相应槽位，不覆盖它们。没有缓存或假定 ENB 的实际状态。0.52 的 288 个像素着色器保持字节相同。

验收检查连续区间中全相同、交错改动、全部改动时的绑定和恢复；另检查外部在两类槽位覆盖时是否得到保留。测时仅为 D3D11 主机端提交和恢复开销，不能推出运行时帧率。全改动、半改动和无需写入的负载应分别报告。

参考：
- Microsoft D3D11 PSSetShaderResources：https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-pssetshaderresources
- Microsoft D3D11 PSGetShaderResources：https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-psgetshaderresources
- Filament 分离镜面与环境光的实现参考：https://google.github.io/filament/Filament.html
