#include <algorithm>
#include <cstdlib>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace rr2nw::physics {
namespace {
unsigned AvailableCores(bool automatic) {
#ifdef _WIN32
  // The x86 client can address a single affinity mask. Keep one lane per
  // physical core and let Windows place jobs within the process CPU sets.
  const HANDLE process=GetCurrentProcess();
  DWORD_PTR affinity=0,system=0;
  PROCESSOR_NUMBER current{};
  GetCurrentProcessorNumberEx(&current);
  if (!GetProcessAffinityMask(process,&affinity,&system) || !affinity) return 1;
  ULONG used=0;
  if (!GetProcessDefaultCpuSets(process,nullptr,0,&used) && GetLastError()!=ERROR_INSUFFICIENT_BUFFER) return 1;
  std::vector<ULONG> allowed(used);
  if (used && !GetProcessDefaultCpuSets(process,allowed.data(),used,&used)) return 1;
  ULONG bytes=0;
  GetSystemCpuSetInformation(nullptr,0,&bytes,process,0);
  if (!bytes) return 1;
  std::vector<unsigned char> storage(bytes);
  auto* sets=reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(storage.data());
  if (!GetSystemCpuSetInformation(sets,bytes,&bytes,process,0)) return 1;
  unsigned bestClass=0,fast=0,cores=0;
  bool seen[256]{};
  for (ULONG offset=0; offset<bytes;) {
    const auto* entry=reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(storage.data()+offset);
    if (!entry->Size || entry->Size>bytes-offset) return 1;
    offset+=entry->Size;
    if (entry->Type!=CpuSetInformation) continue;
    const auto& cpu=entry->CpuSet;
    if (cpu.Group!=current.Group || cpu.LogicalProcessorIndex>=sizeof(affinity)*8 ||
        !(affinity & (DWORD_PTR(1)<<cpu.LogicalProcessorIndex)) ||
        (cpu.Allocated && !cpu.AllocatedToTargetProcess) ||
        (!allowed.empty() && std::find(allowed.begin(),allowed.end(),cpu.Id)==allowed.end())) continue;
    // Avoid counting SMT siblings or relying on slower cores to finish
    // synchronous work before a presentation deadline.
    if (seen[cpu.CoreIndex]) continue;
    seen[cpu.CoreIndex]=true;
    ++cores;
    if (cpu.EfficiencyClass>bestClass) { bestClass=cpu.EfficiencyClass; fast=0; }
    if (cpu.EfficiencyClass==bestClass) ++fast;
  }
  const unsigned available=cores>2 ? cores-1 : 1;
  return automatic ? std::min(available,std::max(2u,fast)) : available;
#else
  return 1;
#endif
}
}

unsigned SimulationLanes() {
  unsigned limit=0;
  if (const char* value=std::getenv("RR2NW_WORK_LANES"))
    if (value[0]>='1' && value[0]<='6' && !value[1]) limit=unsigned(value[0]-'0');
  return std::min(limit ? limit : 4u,AvailableCores(!limit));
}
}  // namespace rr2nw::physics
