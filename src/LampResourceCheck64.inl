// SM5 tokenized shader declarations and constant-buffer operands observed in
// Lamplighter 1.3.1. Only called on direct provider creations with matching PS IO.
bool HasLamp131Resources(NativePbr::MaterialRoute57::Bytes dxbc, bool screenOnly=false)
{
    using namespace NativePbr::MaterialRoute57;
    const auto code=Chunk(dxbc,"SHEX");
    const auto word=[&](size_t index){return U32(code,index*4);};
    const auto count=code.size()/4;
    if (count<3 || word(0)!=0x50 || word(1)!=count) return false;
    unsigned declarations=0, accesses=0;
    for (size_t p=2;p<count;) {
        const auto token=word(p);
        const auto opcode=token&0x7ffu;
        const size_t length=opcode==53 ? word(p+1) : (token>>24)&127;
        if (!length || length>count-p) return false;
        if (length==4 && token==0x04000859 && word(p+2)==13 && word(p+3)==348)
            declarations |= 1;
        if (length==4 && opcode==88 && word(p+1)==0x107000 && word(p+3)==0x5555) {
            const auto dimension=(token>>11)&31, slot=word(p+2);
            if (slot==33 && dimension==3) declarations|=2;
            if (slot==34 && dimension==1) declarations|=4;
            if (slot==35 && dimension==8) declarations|=8;
        }
        if (opcode!=53 && opcode<88 && declarations==15) {
            for (size_t q=p+1;q+2<p+length;++q) {
                const auto operand=word(q)&0xfffff000u;
                if ((operand!=0x6208000 && operand!=0x208000) || word(q+1)!=13) continue;
                const auto index=word(q+2);
                if (operand==0x6208000) {
                    if (index==1) accesses|=1;
                    if (index==65) accesses|=2;
                    if (index==130) accesses|=4;
                    if (index==274) accesses|=8;
                } else {
                    if (index==0) accesses|=16;
                    if (index==201) accesses|=32;
                    if (index>=345 && index<=347) accesses|=64u<<(index-345);
                }
            }

        }
        p+=length;
    }
    // The smaller variants still declare t34/t35, but never use the
    // cache transform. Reject partial cache layouts for either path.
    return declarations==15 && accesses==(screenOnly ? 55u : 511u);
}
