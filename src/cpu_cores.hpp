#pragma once
// CPUPIN for AC6: a PREFERENCE (Windows CPU sets), never a process affinity limit. AC6 gives its sound thread a fixed core
// mask; inside a limited process SetThreadAffinityMask refuses it, Wwise drops the device and the game crashes at start
// (runs A1, 2026-12-23). CPU sets leave the game's own masks alone and can be changed while the game runs.
#include "vr_cpu_pin.hpp"
namespace mod {
// Returns a short outcome for the log. on=false gives the choice back to Windows.
inline const char* prefer_cores(bool on,char* why,size_t n) {
    if(!on) { snprintf(why,n,"Windows decides"); return SetProcessDefaultCpuSets(GetCurrentProcess(),nullptr,0)?"ok":"FAILED"; }
    const DWORD_PTR mask=vrcpu::choose(true,why,n); if(!mask) return "nothing to do";
    ULONG len=0; GetSystemCpuSetInformation(nullptr,0,&len,GetCurrentProcess(),0);
    std::vector<unsigned char> buf(len); if(!len || !GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf.data()),len,&len,GetCurrentProcess(),0)) return "FAILED (no core list)";
    std::vector<ULONG> ids;
    for(ULONG at=0;at<len;) {
        const auto* s=reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf.data()+at); if(!s->Size) break; at+=s->Size;
        if(s->Type==CpuSetInformation && s->CpuSet.Group==0 && (mask>>s->CpuSet.LogicalProcessorIndex&1)) ids.push_back(s->CpuSet.Id);
    }
    return !ids.empty() && SetProcessDefaultCpuSets(GetCurrentProcess(),ids.data(),static_cast<ULONG>(ids.size()))?"ok":"FAILED";
}
}
