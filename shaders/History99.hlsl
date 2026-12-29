// Snapshot the filtered GameSSR result and the deferred mix contract.
// Bind only for the verified ENB 0.505 DB2EB pass, following GameSSR.
Texture2D<float4> filtered : register(t0);
Texture2D<float> depth : register(t1);
Texture2D<float4> material : register(t2);
Texture2D<float3> scene : register(t3);
RWTexture2D<float4> sceneCopy : register(u2);
cbuffer Compose : register(b0) { float4 params[11]; }
RWTexture2D<float4> color : register(u0);
RWTexture2D<float2> geometry : register(u1);
[numthreads(8,8,1)]
void main(uint3 id:SV_DispatchThreadID){
    uint w,h; color.GetDimensions(w,h);
    if(id.x>=w||id.y>=h)return;
    int3 p=int3(id.xy,0);
    float4 hit=filtered.Load(p);
    float z=depth.Load(p);
    float4 m=material.Load(p);
    float amount=params[10].x;
    float3 src=scene.Load(p);
    float gate=params[10].z>0.5 && amount>0 && isfinite(amount) ? saturate(amount) : 0;
    sceneCopy[id.xy]=float4(all(isfinite(src))?clamp(src,0,65000):0,gate);
    bool valid=params[10].z>0.5 && amount>0 && isfinite(amount) && all(isfinite(hit))
        && z>0 && z<0.999999 && hit.a>0 && any(hit.rgb>0);
    // 61319045... tests t3.z and t3.w and adds SSR itself on this branch.
    bool deferred=m.z<=0.00001 && m.w>0.00001;
    color[id.xy]=valid ? float4(clamp(hit.rgb,0,65000),saturate(hit.a*amount)) : 0;
    geometry[id.xy]=float2(isfinite(z)?z:0,deferred ? saturate(m.w) : 0);
}
