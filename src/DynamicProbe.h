#pragma once

#include "MaterialBinding.h"

namespace NativePbr
{
    void ConfigureDynamicProbe(LogFunction log, PatchFunction patch);
    void ObserveDynamicProbeDraw(ID3D11DeviceContext* context, const void* renderer);
    ID3D11ShaderResourceView* DynamicProbeView(ID3D11DeviceContext* context, float& opacity);
}
