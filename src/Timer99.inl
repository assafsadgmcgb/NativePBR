// QA-only GPU timestamps. Poll old work without a flush or blocking the render thread.
struct SnapshotTimer99 {
    ComPtr<ID3D11Query> period,begin,end;
    bool pending{},active{};
    UINT issued{},next{};
    void Start(ID3D11Device* device,ID3D11DeviceContext* ctx,UINT now){
        if(pending){
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};UINT64 a{},b{};
            if(ctx->GetData(period.Get(),&d,sizeof d,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK ||
               ctx->GetData(begin.Get(),&a,sizeof a,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK ||
               ctx->GetData(end.Get(),&b,sizeof b,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)return;
            pending=false;
            if(!d.Disjoint && d.Frequency && b>=a && logMessage){
                char text[160];sprintf_s(text,"NativePBR History99 GPU capture frame=%u us=%.3f\n",
                    issued,1000000.*double(b-a)/double(d.Frequency));logMessage(text);
            }
        }
        if(int(now-next)<0)return;
        next=now+23;
        auto create=[&](D3D11_QUERY kind,ComPtr<ID3D11Query>& q){
            D3D11_QUERY_DESC desc{kind,0};
            return q || SUCCEEDED(device->CreateQuery(&desc,&q));
        };
        if(!create(D3D11_QUERY_TIMESTAMP_DISJOINT,period)||!create(D3D11_QUERY_TIMESTAMP,begin)||
           !create(D3D11_QUERY_TIMESTAMP,end))return;
        issued=now;active=true;
        ctx->Begin(period.Get());ctx->End(begin.Get());
    }
    void Stop(ID3D11DeviceContext* ctx){
        if(!active)return;
        ctx->End(end.Get());ctx->End(period.Get());pending=true;active=false;
    }
};
