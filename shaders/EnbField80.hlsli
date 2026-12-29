// ENB 0.505 lighting inputs. Never add the encoded RGB buffer as radiance.
// The low-frequency compensation below leaves the final composite to ENB.
Texture2D<float4> EnbAmbient80 : register(t103);
Texture2D<float4> EnbSky80 : register(t104);
Texture2D<float3> EnbIbl80 : register(t105);

struct EnbField80 {
    float aoLoss;
    float ilCoverage;
    float skyLoss;
    float3 iblTint;
    float3 ilOverlap;
};

EnbField80 ReadEnb80(uint features, float2 pixel, float2 motion, float ao, float il)
{
    EnbField80 f = (EnbField80)0;
    f.iblTint = 1.0;
    [branch] if ((features & 16384u) != 0 && all(isfinite(motion))) {
        uint w,h;
        EnbAmbient80.GetDimensions(w,h);
        float2 size = float2(w,h);
        float2 pointPrev = pixel + motion * size;
        // Bits 17..23 encode missing history confidence after a scene reset.
        float trust = (1.0 - float((features >> 17) & 127u)/127.0) *
                      (1.0 - smoothstep(0.002,0.024,length(motion)));
        [branch] if (trust > 0.0 && all(pointPrev >= 1.0) && all(pointPrev < size-1.0)) {
            // Pixel centres are half-integers. Reconstruct fractional history
            // without interpolating across cleared pixels or AO discontinuities.
            int2 origin = int2(pointPrev - 0.5);
            float2 uv = frac(pointPrev - 0.5);
            float4 nearest = EnbAmbient80.Load(int3(pointPrev,0));
            if (nearest.a > 0.0) {
                float4 total = 0;
                float confidence = 0;
                [unroll] for (int i=0; i<4; ++i) {
                    int2 o = int2(i & 1, i >> 1);
                    float4 tap = EnbAmbient80.Load(int3(origin+o,0));
                    float2 w = lerp(1.0-uv,uv,float2(o));
                    float weight = tap.a > 0 ? w.x*w.y*saturate(1.0-5.0*abs(nearest.a-tap.a)) : 0;
                    // Reject bright outliers on surfaces with similar occlusion.
                    // An unlit neighbouring pixel cannot be treated as emissive.
                    float3 deltaIL = abs(tap.rgb-nearest.rgb);
                    float contrast = max(deltaIL.r,max(deltaIL.g,deltaIL.b));
                    weight *= 1.0 - smoothstep(0.15,0.50,contrast);
                    total += tap * weight;
                    confidence += weight;
                }
                float4 a = total / max(confidence,0.0001);
                trust *= saturate(confidence);
                f.aoLoss = trust * ao * (1.0 - saturate(a.a));
                float energy = dot(max(a.rgb,0.0),float3(1.6,3.2,1.2));
                f.ilCoverage = trust * il * (energy / (1.0 + energy));
                // Chroma can reduce redundant per-channel fill only. Never
                // add the encoded SSIL texture to the output as radiance.
                float3 relative = (6.0*max(a.rgb,0.0)+0.05)/(energy+0.05);
                f.ilOverlap = saturate(f.ilCoverage * clamp(relative,0.7,1.3));
            }
        }
    }
    // Unlike the SSIL history, SLBlur3 has already been updated in this pass.
    [branch] if ((features & 32768u) != 0) {
        float sky = EnbSky80.Load(int3(pixel,0)).r;
        // SLBlur3 is already filtered. Smooth small residual variations only,
        // preserving sharp roof boundaries and ignoring cleared neighbours.
        [branch] if (sky > 0.0) {
            float sum = 4.0*sky, weight = 4.0;
            [unroll] for (int j=0;j<4;++j) {
                int2 delta = (j < 2 ? int2(1,0) : int2(0,1)) * ((j&1) ? 1 : -1);
                float v = EnbSky80.Load(int3(int2(pixel)+delta,0)).r;
                float w = v > 0.0 ? saturate(1.0-8.0*abs(v-sky)) : 0.0;
                sum += w*v;
                weight += w;
            }
            f.skyLoss = 1.0 - saturate(sum/weight);
        }
    }
    [branch] if ((features & 65536u) != 0) {
        // 32x32 SkyBlur2 is an image, not a cubemap. Keep only broad chroma.
        float3 c = (EnbIbl80.Load(int3(8,8,0)) + EnbIbl80.Load(int3(23,8,0)) +
                    EnbIbl80.Load(int3(8,23,0)) + EnbIbl80.Load(int3(23,23,0))) * 0.25;
        float y = dot(c,float3(0.2126,0.7152,0.0722));
        if (all(isfinite(c)) && y > 0.0001 && y < 256.0)
            f.iblTint = clamp(c / max(y,0.0001),0.5,1.5);
    }
    return f;
}
