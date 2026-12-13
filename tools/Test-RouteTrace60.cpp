#include "../src/RouteTrace60.h"
#include <cassert>
#include <iostream>
using namespace NativePbr::Trace60;
int main(){
    Throttle<ShaderDecision,2> t;
    const ShaderDecision a{1,8,false}, b{1,8,true}, c{2,8,false};
    assert(t.Allow(a,0,250));assert(!t.Allow(a,1,250));assert(!t.Allow(a,249,250));
    assert(t.Allow(b,249,250));assert(!t.Allow(b,250,250));assert(t.Allow(a,250,250));
    assert(t.Allow(a,10,250)); // permit reinitialised test clocks
    assert(t.Allow(c,11,250));assert(t.Allow(a,12,250)); // two-slot table reuses storage
    Throttle<ShaderDecision,16> rate;
    unsigned before=0,after=0;
    for(unsigned ms=0;ms<1000;++ms) for(unsigned m=0;m<4;++m) {
        ++before; after += rate.Allow({m,1,false},ms,250) ? 1u:0u;
    }
    assert(before==4000&&after==16);
    std::cout<<"PASS: same-sample rate cap, instant different decisions, bounded slots and clock reset; 4000 -> 16 expensive probes in simulated 4-material 1s workload\n";
}
