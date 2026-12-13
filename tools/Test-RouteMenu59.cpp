#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>
#include <vector>
HMODULE WINAPI RouteMenuGetModule(LPCWSTR);
#define GetModuleHandleW RouteMenuGetModule
#include "../src/LightingSettings.cpp"
#undef GetModuleHandleW
using namespace NativePbr;
HMODULE WINAPI RouteMenuGetModule(LPCWSTR) {
    static std::vector<unsigned char> zeroes(std::max(playerRva, calendarRva) + sizeof(void*));
    return reinterpret_cast<HMODULE>(zeroes.data());
}
int main() {
    assert(!std::filesystem::exists(iniPath));
    static int requested=-1;
    static std::string_view button;
    static int checkboxSeen=0;
    writeLog=[](const char*){};
    static std::string statusText;
    ui.text=[](const char* x,const char*) { if (std::string_view(x).starts_with("本次会话") || std::string_view(x).starts_with("已关闭")) statusText=x; };
    ui.slider=[](const char*,float*,float,float,const char*,int){return false;};
    ui.checkbox=[](const char* label,bool* v){
        if(std::string_view(label)!="Lamplighter 材质分流") return false;
        ++checkboxSeen;
        if(requested<0) return false;
        const bool value=requested!=0;
        const bool changed=*v!=value;
        *v=value;
        return changed;
    };
    ui.header=[](const char* label,int){return std::string_view(label)=="ENB 与 Lamplighter 兼容";};
    ui.smallButton=[](const char* label){return button==label;};
    ui.sameLine=[](float,float){};
    ui.pushId=[](const char*){};
    ui.popId=[](){};
    InitializeLightingSettings();
    assert(LamplighterMaterialRouteEnabled());
    SetLamplighterRouteStatus(RouteStatus::waiting);
    SetLamplighterRouteStatus(RouteStatus::validated);
    assert(lamplighterRouteStatus.load()==RouteStatus::validated);
    SetLamplighterRouteStatus(RouteStatus::bound);
    SetLamplighterRouteStatus(RouteStatus::validated);
    assert(lamplighterRouteStatus.load()==RouteStatus::bound);
    RenderMenu();assert(checkboxSeen==1);
    assert(statusText.starts_with("本次会话"));
    const auto beforeRevision=settingsRevision.load();
    requested=0;RenderMenu();assert(!LamplighterMaterialRouteEnabled() && !std::filesystem::exists(iniPath));
    assert(statusText.starts_with("已关闭") && settingsRevision.load()==beforeRevision);
    requested=1;RenderMenu();assert(LamplighterMaterialRouteEnabled());
    assert(settingsRevision.load()==beforeRevision && statusText.starts_with("本次会话"));
    requested=0;button="读取已保存设置";RenderMenu();assert(!LamplighterMaterialRouteEnabled());
    requested=-1;button={};
    std::filesystem::create_directories(std::filesystem::path(iniPath).parent_path());
    const std::string old="; keep comment\n[Compatibility]\nPreserveEnbShaders=1\nFutureOption=42\n";
    {std::ofstream out(iniPath,std::ios::binary);out<<old;}
    button="读取已保存设置";RenderMenu();assert(LamplighterMaterialRouteEnabled());
    button={};requested=0;RenderMenu();assert(!LamplighterMaterialRouteEnabled()&&IniFileBytes()==old);
    requested=-1;button="保存设置";RenderMenu();
    auto saved=IniFileBytes();assert(saved && saved->find("LamplighterMaterialRoute=0")!=std::string::npos);
    assert(saved->find("; keep comment")!=std::string::npos && saved->find("FutureOption=42")!=std::string::npos);
    button="恢复全部默认";RenderMenu();assert(LamplighterMaterialRouteEnabled()&&IniFileBytes()==saved);
    button="读取已保存设置";RenderMenu();assert(!LamplighterMaterialRouteEnabled());
    {std::ofstream out(iniPath,std::ios::binary);out<<"[Compatibility]\nLamplighterMaterialRoute=1\n";}
    RenderMenu();assert(LamplighterMaterialRouteEnabled());
    const auto enabledDisk=IniFileBytes();
    button={};requested=0;RenderMenu();assert(!LamplighterMaterialRouteEnabled()&&IniFileBytes()==enabledDisk);
    std::cout << "PASS: route only does not bump settings revision; menu status respects off and previous bound proof.\n";
    std::cout<<"PASS: real menu callback default-on; live off/on without writes; reload failure; save preserves unknown keys/comments; reset and reload synchronize draw-side setting\n";
}
