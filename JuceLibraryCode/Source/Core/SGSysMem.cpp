// =============================================================================
//  Spectra Grid - process / system memory
// =============================================================================
#include "SGSysMem.h"

#if defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <psapi.h>
 #pragma comment (lib, "psapi.lib")
#elif defined (__APPLE__)
 #include <mach/mach.h>
 #include <sys/sysctl.h>
#else
 #include <cstdio>
 #include <unistd.h>
#endif

namespace sg
{
uint64_t processMemoryBytes() noexcept
{
#if defined (_WIN32)
    PROCESS_MEMORY_COUNTERS pmc {};
    if (GetProcessMemoryInfo (GetCurrentProcess(), &pmc, sizeof (pmc))) return (uint64_t) pmc.WorkingSetSize;
    return 0;
#elif defined (__APPLE__)
    mach_task_basic_info info {};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info (mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t) &info, &count) == KERN_SUCCESS) return (uint64_t) info.resident_size;
    return 0;
#else
    long pages = 0, resident = 0;
    if (FILE* f = std::fopen ("/proc/self/statm", "r"))
    {
        if (std::fscanf (f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose (f);
    }
    return (uint64_t) resident * (uint64_t) sysconf (_SC_PAGESIZE);
#endif
}

uint64_t systemMemoryBytes() noexcept
{
#if defined (_WIN32)
    MEMORYSTATUSEX ms {}; ms.dwLength = sizeof (ms);
    return GlobalMemoryStatusEx (&ms) ? (uint64_t) ms.ullTotalPhys : 0;
#elif defined (__APPLE__)
    uint64_t mem = 0; size_t len = sizeof (mem);
    sysctlbyname ("hw.memsize", &mem, &len, nullptr, 0);
    return mem;
#else
    return (uint64_t) sysconf (_SC_PHYS_PAGES) * (uint64_t) sysconf (_SC_PAGESIZE);
#endif
}
}
