cbuffer LamplighterObjectLights : register(b13) {
    float4 LampData[348];
};
Texture2D<float4> LampScreenShadow : register(t33);
Buffer<float4> LampCacheTransform : register(t34);
Texture2DArray<float4> LampCacheDepth : register(t35);

// The game and provider supply point positions in the current Lighting technique's space.
float LampVisibility(uint index, float3 fromLight, float2 screen, bool screenOnly) {
    uint w,h;
    LampScreenShadow.GetDimensions(w,h);
    float visible = 1.0;
    if (w && h) {
        int2 uv = clamp(int2(screen * LampData[201].xy), 0, int2(w-1,h-1));
        visible = saturate(1.0-dot(LampData[130+index], 1.0-LampScreenShadow.Load(int3(uv,0))));
    }

    const float4 cache = LampData[274+index];
    if (screenOnly || cache.x < 1.0 || cache.x > 128.0 || cache.y <= 0.0) return visible;
    uint entries, width, height, slices;
    LampCacheTransform.GetDimensions(entries);
    LampCacheDepth.GetDimensions(width,height,slices);
    uint row = ((uint)cache.x-1)*4;
    if(row+3 >= entries || width < 2 || height < 4 || !slices) return visible;
    float3 worldRay=float3(dot(LampData[345].xyz,fromLight),dot(LampData[346].xyz,fromLight),dot(LampData[347].xyz,fromLight));
    float4 ray=float4(worldRay,1);
    float3 local=float3(dot(LampCacheTransform[row],ray),dot(LampCacheTransform[row+1],ray),dot(LampCacheTransform[row+2],ray));
    float distanceToLight=length(local);
    float4 meta=LampCacheTransform[row+3];
    if(distanceToLight < 1e-5 || meta.x<=0 || meta.w<0 || meta.w>=float(slices)) return visible;
    float3 d=local/distanceToLight;
    float2 uv=d.xy/(d.z+(d.z<0 ? -1.0 : 1.0))*0.5+0.5;
    uv.y=d.z<0 ? 1.0-0.5*uv.y : 0.5*uv.y;
    // Use four depth comparisons, clamped within a single hemisphere.
    float2 pixels=uv*float2(width,height)-0.5;
    int2 start=(int2)floor(pixels);
    float2 weight=frac(pixels);
    int y0=d.z<0 ? int(height/2) : 0;
    int2 lo=int2(0,y0),hi=int2(width-1,y0+int(height/2)-1);
    float depth=saturate(distanceToLight*meta.x)-meta.y;
    float4 passed;
    [unroll] for(int tap=0;tap<4;tap++){
        int2 pixel=clamp(start+int2(tap&1,tap>>1),lo,hi);
        passed[tap]=depth < LampCacheDepth.Load(int4(pixel,(int)meta.w,0)).r;
    }
    return visible * lerp(1.0,lerp(lerp(passed.x,passed.y,weight.x),lerp(passed.z,passed.w,weight.x),weight.y),saturate(cache.y));
}
