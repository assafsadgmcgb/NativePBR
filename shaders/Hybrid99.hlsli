Texture2D<float4> HistoryColor99 : register(t101);
Texture2D<float2> HistoryDepth99 : register(t102);

// y contains the portion of the screen reflection owned by ENB.
float3 Hybrid99(float3 cube, float2 pixel, float depth, float2 motion,
    float roughness, float trust, out float2 coverage)
{
    coverage=0;
    if (!(trust>0 && all(isfinite(motion)) && depth>0 && depth<0.999999)) return cube;
    uint w,h; HistoryColor99.GetDimensions(w,h);
    float2 size=float2(w,h);
    float2 prev=pixel+size*motion;
    if (any(prev<1.0)||any(prev>=size-1.0)) return cube;
    float edge=min(min(prev.x,prev.y),min(size.x-prev.x,size.y-prev.y));
    float confidence=trust*smoothstep(1,0.04*min(w,h),edge)*
        (1-smoothstep(0.002,0.024,length(motion)))*
        (1-smoothstep(0.18,0.72,roughness));
    if (!(confidence>0)) return cube;
    float2 coord=prev-0.5;
    int2 base=int2(floor(coord));
    float2 f=frac(coord);
    float3 sum=0;float owned=0,total=0;
    [unroll] for(int j=0;j<4;j++){
        int2 d=int2(j&1,j>>1);
        int3 cell=int3(base+d,0);
        float2 g=HistoryDepth99.Load(cell);
        float4 tap=HistoryColor99.Load(cell);
        float2 b=lerp(1-f,f,float2(d));
        float dz=abs(g.x-depth)/max(0.00001,1-depth);
        float a=b.x*b.y*tap.a*(1-smoothstep(0.005,0.055,dz));
        // No extra screen radiance where ENB already adds it later.
        if(g.y>0) owned+=a*g.y;
        else {sum+=a*tap.rgb;total+=a;}
    }
    coverage=confidence*float2(total,owned);
    return cube*(1-saturate(coverage.x+coverage.y))+confidence*sum;
}
