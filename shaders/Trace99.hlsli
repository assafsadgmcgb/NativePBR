// Screen-space ray in the previous unjittered projection. Origin uses engine
// pixel motion (including skinned geometry). The scene predates SSR composition.
Texture2D<float4> Scene99 : register(t100);
float3 Trace99(float3 fallback, float2 pixel,float depth,float2 motion,float rough,
               float trust,float4 delta,float clipW,out float hit,out float travel)
{
    hit=0; travel=0;
    if(!(trust>0 && rough<0.65 && depth>0 && depth<.999999 && clipW>0.01 &&
         all(isfinite(delta)) && all(isfinite(motion)))) return fallback;
    uint w,h; Scene99.GetDimensions(w,h);
    float2 size=float2(w,h), start=pixel+motion*size;
    if(any(start<2)||any(start>=size-2))return fallback;
    int3 center=int3(start,0);
    float z=HistoryDepth99.Load(center).x;
    float gate=Scene99.Load(center).a;
    float confidence=trust*gate*(1-smoothstep(.002,.024,length(motion)))*
        (1-smoothstep(.005,.055,abs(depth-z)/max(1-depth,1e-5)))*
        (1-smoothstep(.14,.65,rough));
    if(!(confidence>.0001 && z>0 && z<.999999))return fallback;
    float3 origin=float3(start/size*float2(2,-2)+float2(-1,1),z);
    // Project a bounded segment, stopping in front of the camera plane.
    float limit=min(1200.0,clipW*1.6);
    if(delta.w<0)limit=min(limit,-.85*clipW/delta.w);
    float3 span=(delta.xyz-origin*delta.w)*limit/(clipW+delta.w*limit);
    span.xy*=float2(.5,-.5)*size;
    float lengthPx=length(span.xy);
    if(!(lengthPx>3 && all(isfinite(span))))return fallback;
    float maxT=min(1.0,min(w,h)*.30/lengthPx);
    float last=0;
    bool front=false;
    [loop]for(int i=1;i<=14;i++){
        float t=lerp(2.0/lengthPx,maxT,(i*i)/196.0);
        float2 p=start+t*span.xy;
        float rz=z+t*span.z;
        if(any(p<1)||any(p>=size-1)||rz<=0||rz>=.999999)break;
        float surface=HistoryDepth99.Load(int3(p,0)).x;
        if(!(surface>0 && surface<1)) {front=false; continue;}
        if(rz<surface){front=true;last=t;continue;}
        if(!front)continue;
        float lo=last,hi=t;
        [unroll]for(int j=0;j<4;j++){
            float mid=(lo+hi)*.5;
            float d=HistoryDepth99.Load(int3(start+mid*span.xy,0)).x;
            if(z+mid*span.z<d)lo=mid;else hi=mid;
        }
        p=start+hi*span.xy;
        int3 cell=int3(p,0);
        float target=HistoryDepth99.Load(cell).x;
        float error=(z+hi*span.z-target)/max(1-target,1e-5);
        if(!(target>0 && target<.999999 && error>=-.0001 && error<.045))break;
        float4 radiance=Scene99.Load(cell);
        if(!all(isfinite(radiance)))break;
        float edge=min(min(p.x,p.y),min(w-p.x,h-p.y));
        float distancePx=hi*lengthPx;
        travel=distancePx/min(w,h);
        hit=confidence*smoothstep(2,7,distancePx)*(1-smoothstep(.09,.30,travel))*
            smoothstep(1,.04*min(w,h),edge)*(1-smoothstep(.003,.045,error));
        // Limit isolated HDR spikes. Do not turn a miss into a black hit.
        return lerp(fallback,clamp(radiance.rgb,0,max(2,4*fallback)),saturate(hit));
    }
    return fallback;
}
