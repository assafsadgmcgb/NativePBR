#include "../src/LightInteropPreflight.h"
#include <iostream>
using namespace NativePbr::LightingInterop;
static_assert(Decode(1,0x01030010).known && Decode(1,0x01030010).patch == 1);
static_assert(!Decode(2,0x01030010).known);
static_assert(!Decode(1,0).known);
static_assert(Classify(true,Decode(1,0x01030010),true,false)==State::terrainHelperConflict);
static_assert(Classify(true,Decode(1,0x01030000),true,false)==State::terrainHelperConflict);
static_assert(Classify(true,Decode(1,0x01030020),true,false)==State::providerUnverified);
static_assert(Classify(true,Decode(1,0x01020000),true,false)==State::providerUnverified);
static_assert(Classify(true,Decode(1,0x01030010),false,false)==State::providerUnverified);
static_assert(Classify(true,{},false,true)==State::communityShadersConflict);
static_assert(Classify(false,{},true,true)==State::absent);
int main() { std::cout << "PASS: verified SKU version and compatibility classification; unknown versions never infer a provider\n"; }
