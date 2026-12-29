#pragma once

#include "MaterialBinding.h"

namespace NativePbr
{
    unsigned RenderGeneration99(unsigned frame) noexcept;
    void ConfigureDynamicProbe(LogFunction log, PatchFunction patch);
    void RequestDynamicProbeHistoryReset() noexcept;
    void ObserveDynamicProbeDraw(ID3D11DeviceContext* context, const void* renderer);
    ID3D11ShaderResourceView* DynamicProbeView(ID3D11DeviceContext* context, float& opacity,
        ID3D11ShaderResourceView** hitDistance = nullptr);
}
