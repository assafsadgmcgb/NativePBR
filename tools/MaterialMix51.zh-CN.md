# 0.51 双材质 mip 离线对照

运行：python -B .\Tools\Test-MaterialMix51.py。默认向 stdout 输出 CSV；追加 --json 可输出 JSON。无需 DDS 或游戏，依赖 NumPy 和联合 mip 工具已有的 Pillow。

合成 32×32 的金饰／粗布和钢材／色漆边界。对照组分别以线性 RGB 和线性遮罩逐级做面积平均，最终量化至相同的 8 bit。候选组用实际 Build-MaterialMips.py 生成配对颜色与遮罩。两组都使用平法线，金属覆盖率与 AO 逐像素相同。参考组直接逐个顶层 texel 求出光线性 RGB，再按低层 texel 的覆盖面积取平均。仅比较同时覆盖两类材质的 texel。

简化模型为固定单位方向光、GGX/高度相关 Smith/Schlick 镜面加带 Fresnel 衰减的 Lambert 漫反射。固定环境辐照度仅有带 AO 的漫反射，不含镜面 IBL。比较正视高光、40°斜视高光、离高光和 72°掠射高光各 5 个 mip。指标是混合区域线性 RGB 的 RMSE，未做显示编码、曝光或裁剪。测试验证纯材质 mip 无漂移、AO 不改变这套模型的直射，环境漫反射随 AO 线性变化，纯金属没有漫反射项。

| 样本 | 普通 mip 总 RMSE | 配对 mip 总 RMSE |
| --- | ---: | ---: |
| 漆面钢材，离高光，mip 3 | 0.020223 | 0.017371 |
| 金饰粗布，正视高光，mip 1 | 9.062904 | 9.488968 |
| 金饰粗布，掠射高光，mip 4 | 24.653952 | 37.734799 |

两种材质共 40 个样例。配对方案 5 组更接近参考、35 组更远；5 组改善均在离高光场景。两套低层单粗糙度模型都无法普遍再现高低粗糙度的混合高光，既有颜色分量拟合误差下降也不能推导出渲染误差普遍下降。此处不是运行时实现或性能／实机观感证明，不据此自动切换任何材质或默认设置。

方法参照 [Filament 的微表面模型](https://google.github.io/filament/main/filament.html)及 [OpenPBR 的金属／介电统计混合](https://academysoftwarefoundation.github.io/OpenPBR/)；该脚本不宣称完整实现任一引擎或标准。
