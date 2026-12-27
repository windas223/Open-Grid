// =============================================================================
//  Spectra Grid - crash / hang isolation for user code (see SGFaultGuard.h)
// =============================================================================
#include "SGFaultGuard.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <malloc.h>
 #if defined(_MSC_VER)
  #define SG_FAULT_SEH 1
 #endif
#else
 #include <csetjmp>
 #include <csignal>
 #include <pthread.h>
 #include <unistd.h>
 #if defined(__linux__)
  #include <link.h>
  #include <ucontext.h>
 #elif defined(__APPLE__)
  #include <sys/ucontext.h>
 #endif
 #define SG_FAULT_POSIX 1
#endif

namespace sg::faultguard
{
namespace
{
constexpr int kSlots = 64;
std::atomic<uint64_t> gFaults { 0 };

int64_t nowMs() noexcept
{
    return std::chrono::duration_cast<std::chrono::milliseconds> (std::chrono::steady_clock::now().time_since_epoch()).count() + 1;
}

// one slot per thread that runs guarded code (claimed on its first call)
struct Slot
{
    std::atomic<int> used { 0 };
    std::atomic<int64_t> entered { 0 };       // ms of the current call, 0 = not inside
    std::atomic<int> limitMs { 0 };
    std::atomic<int> hung { 0 };              // set by the watchdog when it ends the call
    std::atomic<int> kicked { 0 };
    const void* lo = nullptr; const void* hi = nullptr;   // the user's module (code range)
    const void* rangeKey = nullptr;
   #if SG_FAULT_SEH
    HANDLE thread = nullptr;
    CONTEXT ctx;                              // the thread at the start of call()
   #elif SG_FAULT_POSIX
    pthread_t thread {};
   #endif
};
Slot gSlot[kSlots];
thread_local int tSlot = -1;
thread_local int tDepth = 0;

#if SG_FAULT_POSIX
thread_local sigjmp_buf* tJump = nullptr;
thread_local volatile sig_atomic_t tInside = 0;
#endif

void releaseSlot (int i) noexcept;

struct SlotOwner
{
    int index = -1;
   #if SG_FAULT_POSIX
    void* altStack = nullptr;
   #endif
    ~SlotOwner()
    {
        if (index >= 0) releaseSlot (index);
       #if SG_FAULT_POSIX
        if (altStack != nullptr)
        {
            stack_t ss {}; ss.ss_flags = SS_DISABLE;
            sigaltstack (&ss, nullptr);
            std::free (altStack);
        }
       #endif
    }
};
#if SG_FAULT_POSIX
thread_local SlotOwner tOwner;
#endif

void releaseSlot (int i) noexcept
{
    auto& s = gSlot[i];
    s.entered.store (0);
   #if SG_FAULT_SEH
    if (s.thread != nullptr) { CloseHandle (s.thread); s.thread = nullptr; }
   #endif
    s.used.store (0, std::memory_order_release);
}

Slot* mySlot() noexcept
{
    if (tSlot >= 0) return &gSlot[tSlot];
    if (tSlot == -2) return nullptr;                       // no free slot: crash guard only
    for (int i = 0; i < kSlots; ++i)
    {
        int expected = 0;
        if (! gSlot[i].used.compare_exchange_strong (expected, 1)) continue;
        auto& s = gSlot[i];
        s.entered.store (0); s.hung.store (0); s.kicked.store (0); s.rangeKey = nullptr;
       #if SG_FAULT_SEH
        if (! DuplicateHandle (GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &s.thread,
                               THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION | SYNCHRONIZE, FALSE, 0))
        { s.thread = nullptr; s.used.store (0); tSlot = -2; return nullptr; }
       #elif SG_FAULT_POSIX
        s.thread = pthread_self();
        tOwner.index = i;
        // stack overflows need an alternate signal stack (only if the host did not give one)
        stack_t old {};
        if (sigaltstack (nullptr, &old) == 0 && (old.ss_flags & SS_DISABLE) != 0)
        {
            const size_t sz = 128 * 1024;
            if (void* mem = std::malloc (sz))
            {
                stack_t ss {}; ss.ss_sp = mem; ss.ss_size = sz; ss.ss_flags = 0;
                if (sigaltstack (&ss, nullptr) == 0) tOwner.altStack = mem; else std::free (mem);
            }
        }
       #endif
        tSlot = i;
        return &s;
    }
    tSlot = -2;
    return nullptr;
}

#if SG_FAULT_SEH
void codeRange (Slot& s, const void* addr) noexcept
{
    if (addr == s.rangeKey) return;
    s.rangeKey = addr; s.lo = s.hi = nullptr;
    MEMORY_BASIC_INFORMATION mbi {};
    if (addr == nullptr || VirtualQuery (addr, &mbi, sizeof (mbi)) == 0 || mbi.AllocationBase == nullptr) return;
    auto* base = static_cast<const unsigned char*> (mbi.AllocationBase);
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*> (base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*> (base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    s.lo = base; s.hi = base + nt->OptionalHeader.SizeOfImage;
}

int mapCode (DWORD c) noexcept
{
    switch (c)
    {
        case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_IN_PAGE_ERROR: case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        case EXCEPTION_DATATYPE_MISALIGNMENT: case EXCEPTION_GUARD_PAGE:   return kAccessViolation;
        case EXCEPTION_STACK_OVERFLOW:                                      return kStackOverflow;
        case EXCEPTION_INT_DIVIDE_BY_ZERO: case EXCEPTION_INT_OVERFLOW:    return kDivideByZero;
        case EXCEPTION_ILLEGAL_INSTRUCTION: case EXCEPTION_PRIV_INSTRUCTION: return kIllegalInstruction;
        case EXCEPTION_FLT_DIVIDE_BY_ZERO: case EXCEPTION_FLT_INVALID_OPERATION: case EXCEPTION_FLT_OVERFLOW:
        case EXCEPTION_FLT_UNDERFLOW: case EXCEPTION_FLT_INEXACT_RESULT: case EXCEPTION_FLT_DENORMAL_OPERAND:
        case EXCEPTION_FLT_STACK_CHECK:
        case 0xC00002B4u: /* STATUS_FLOAT_MULTIPLE_FAULTS */ case 0xC00002B5u: /* STATUS_FLOAT_MULTIPLE_TRAPS */
                                                                            return kFloatingPoint;
        case 0xE06D7363u:                                                   return kCppException;   // MSVC C++ throw
        default: break;
    }
    return kOther;
}

int filter (DWORD c, int* out) noexcept
{
    // only errors and C++ exceptions; informational / debugger exceptions keep going
    if (c == 0xE06D7363u || (c & 0xC0000000u) == 0xC0000000u)
    {
        *out = mapCode (c);
        return EXCEPTION_EXECUTE_HANDLER;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// kept tiny: no objects with destructors in a function that uses __try
int sehCall (void (*fn) (void*), void* ctx) noexcept
{
    int code = kNone;
    __try { fn (ctx); }
    __except (filter (GetExceptionCode(), &code)) { }
    return code;
}

#if defined(_M_X64)
inline const void* pcOf (const CONTEXT& c) noexcept { return reinterpret_cast<const void*> (c.Rip); }
#define SG_FAULT_WATCHDOG 1
#elif defined(_M_ARM64)
inline const void* pcOf (const CONTEXT& c) noexcept { return reinterpret_cast<const void*> (c.Pc); }
#define SG_FAULT_WATCHDOG 1
#else
#define SG_FAULT_WATCHDOG 0
#endif
#endif // SG_FAULT_SEH

#if SG_FAULT_POSIX
constexpr int kHangSignal = SIGUSR2;
const int kFaultSignals[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL };
struct sigaction gOld[64];
std::atomic<int> gInstalled { 0 };

// the user's module (code range), so a hang is only ended inside its own code, never inside libc
void codeRange (Slot& s, const void* addr) noexcept
{
    if (addr == s.rangeKey) return;
    s.rangeKey = addr; s.lo = s.hi = nullptr;
   #if defined(__linux__)
    struct Q { const void* addr; const void* lo; const void* hi; } q { addr, nullptr, nullptr };
    dl_iterate_phdr ([] (dl_phdr_info* info, size_t, void* data) -> int
    {
        auto* q = static_cast<Q*> (data);
        uintptr_t lo = UINTPTR_MAX, hi = 0;
        for (int i = 0; i < info->dlpi_phnum; ++i)
        {
            const auto& ph = info->dlpi_phdr[i];
            if (ph.p_type != PT_LOAD) continue;
            const uintptr_t a = info->dlpi_addr + ph.p_vaddr;
            lo = a < lo ? a : lo; hi = a + ph.p_memsz > hi ? a + ph.p_memsz : hi;
        }
        const auto x = reinterpret_cast<uintptr_t> (q->addr);
        if (x >= lo && x < hi) { q->lo = reinterpret_cast<const void*> (lo); q->hi = reinterpret_cast<const void*> (hi); return 1; }
        return 0;
    }, &q);
    s.lo = q.lo; s.hi = q.hi;
   #else
    (void) addr;
   #endif
}

const void* pcOf (void* uc) noexcept
{
    if (uc == nullptr) return nullptr;
    auto* u = static_cast<ucontext_t*> (uc);
   #if defined(__linux__) && defined(__x86_64__)
    return reinterpret_cast<const void*> (u->uc_mcontext.gregs[REG_RIP]);
   #elif defined(__linux__) && defined(__aarch64__)
    return reinterpret_cast<const void*> (u->uc_mcontext.pc);
   #elif defined(__APPLE__) && defined(__x86_64__)
    return reinterpret_cast<const void*> (u->uc_mcontext->__ss.__rip);
   #elif defined(__APPLE__) && defined(__aarch64__)
    return reinterpret_cast<const void*> (__darwin_arm_thread_state64_get_pc (u->uc_mcontext->__ss));
   #else
    (void) u; return nullptr;
   #endif
}

const void* spOf (void* uc) noexcept
{
    if (uc == nullptr) return nullptr;
    auto* u = static_cast<ucontext_t*> (uc);
   #if defined(__linux__) && defined(__x86_64__)
    return reinterpret_cast<const void*> (u->uc_mcontext.gregs[REG_RSP]);
   #elif defined(__linux__) && defined(__aarch64__)
    return reinterpret_cast<const void*> (u->uc_mcontext.sp);
   #elif defined(__APPLE__) && defined(__x86_64__)
    return reinterpret_cast<const void*> (u->uc_mcontext->__ss.__rsp);
   #elif defined(__APPLE__) && defined(__aarch64__)
    return reinterpret_cast<const void*> (__darwin_arm_thread_state64_get_sp (u->uc_mcontext->__ss));
   #else
    (void) u; return nullptr;
   #endif
}

int codeForSignal (int sig) noexcept
{
    switch (sig)
    {
        case SIGSEGV: case SIGBUS: return kAccessViolation;
        case SIGFPE:  return kDivideByZero;
        case SIGILL:  return kIllegalInstruction;
        default: break;
    }
    return kOther;
}

void onSignal (int sig, siginfo_t* si, void* uc)
{
    if (sig == kHangSignal)
    {
        const int i = tSlot;
        if (tInside && tJump != nullptr && i >= 0 && gSlot[i].hung.load() != 0)
        {
            auto& s = gSlot[i];
            const void* pc = pcOf (uc);
            if (s.lo == nullptr || pc == nullptr || (pc >= s.lo && pc < s.hi)) { tInside = 0; siglongjmp (*tJump, kHang); }
            s.hung.store (0); s.kicked.store (0);     // inside libc / a lock: the watchdog tries again shortly
            return;
        }
        if (i >= 0) gSlot[i].hung.store (0);
    }
    else if (tInside && tJump != nullptr)
    {
        tInside = 0;
        int code = codeForSignal (sig);
        // a fault right at the stack pointer is a stack overflow
        if (code == kAccessViolation && si != nullptr)
            if (const void* sp = spOf (uc))
            {
                const auto a = reinterpret_cast<intptr_t> (si->si_addr), b = reinterpret_cast<intptr_t> (sp);
                if (a - b < 65536 && b - a < 65536) code = kStackOverflow;
            }
        siglongjmp (*tJump, code);
    }
    // not ours: hand over to whoever was installed before
    auto& o = gOld[sig];
    if ((o.sa_flags & SA_SIGINFO) != 0) { if (o.sa_sigaction != nullptr) o.sa_sigaction (sig, si, uc); return; }
    if (o.sa_handler == SIG_IGN) return;
    if (o.sa_handler == SIG_DFL)
    {
        if (sig == kHangSignal) return;               // a stray kick after the call ended
        signal (sig, SIG_DFL);                        // the fault happens again on return -> default action
        return;
    }
    o.sa_handler (sig);
}

void installHandlers()
{
    if (gInstalled.exchange (1) != 0) return;
    struct sigaction sa {};
    sa.sa_sigaction = onSignal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset (&sa.sa_mask);
    for (int s : kFaultSignals) sigaction (s, &sa, &gOld[s]);
    struct sigaction hs = sa; hs.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction (kHangSignal, &hs, &gOld[kHangSignal]);
}

void uninstallHandlers()
{
    if (gInstalled.exchange (0) == 0) return;
    for (int s : kFaultSignals) sigaction (s, &gOld[s], nullptr);
    sigaction (kHangSignal, &gOld[kHangSignal], nullptr);
}
#define SG_FAULT_WATCHDOG 1
#endif
} // namespace

//==============================================================================
// the watchdog thread
struct Watchdog
{
    Watchdog()
    {
       #if SG_FAULT_POSIX
        installHandlers();
       #endif
       #if SG_FAULT_WATCHDOG
        th = std::thread ([this] { loop(); });
       #endif
    }
    ~Watchdog()
    {
        { std::lock_guard<std::mutex> g (m); stop = true; }
        cv.notify_all();
        if (th.joinable()) th.join();
       #if SG_FAULT_POSIX
        uninstallHandlers();
       #endif
    }

    void loop()
    {
        std::unique_lock<std::mutex> lk (m);
        while (! stop)
        {
            cv.wait_for (lk, std::chrono::milliseconds (40));
            if (stop) break;
            const int64_t now = nowMs();
            for (auto& s : gSlot)
            {
                if (s.used.load (std::memory_order_acquire) == 0) continue;
                const int64_t e = s.entered.load();
               #if SG_FAULT_SEH
                if (e == 0 && s.thread != nullptr && WaitForSingleObject (s.thread, 0) == WAIT_OBJECT_0) { releaseSlot (int (&s - gSlot)); continue; }
               #endif
                const int lim = s.limitMs.load();
                if (e == 0 || lim <= 0 || now - e < lim || s.kicked.load() != 0) continue;
                interrupt (s, e);
            }
        }
    }

    static void interrupt (Slot& s, int64_t entered)
    {
       #if SG_FAULT_SEH && SG_FAULT_WATCHDOG
        if (s.thread == nullptr) return;
        if (SuspendThread (s.thread) == (DWORD) -1) return;
        CONTEXT c {}; c.ContextFlags = CONTEXT_CONTROL;
        if (s.entered.load() == entered && GetThreadContext (s.thread, &c) != 0)
        {
            const void* pc = pcOf (c);
            // only while it runs the user's own code (never inside the C runtime, a lock or the kernel)
            if (s.lo != nullptr && pc >= s.lo && pc < s.hi)
            {
                CONTEXT r = s.ctx;
                r.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER | CONTEXT_FLOATING_POINT;
                s.hung.store (1);
                s.kicked.store (1);
                if (SetThreadContext (s.thread, &r) == 0) { s.hung.store (0); s.kicked.store (0); }
            }
        }
        ResumeThread (s.thread);
       #elif SG_FAULT_POSIX
        if (s.entered.load() != entered) return;
        s.hung.store (1);
        s.kicked.store (1);
        pthread_kill (s.thread, kHangSignal);
       #else
        (void) s; (void) entered;
       #endif
    }

    std::mutex m;
    std::condition_variable cv;
    bool stop = false;
    std::thread th;
};

std::shared_ptr<Watchdog> acquire()
{
    static std::mutex mx;
    static std::weak_ptr<Watchdog> current;
    std::lock_guard<std::mutex> g (mx);
    if (auto w = current.lock()) return w;
    auto w = std::make_shared<Watchdog>();
    current = w;
    return w;
}

//==============================================================================
const char* describe (int code) noexcept
{
    switch (code)
    {
        case kNone:               return "no error";
        case kAccessViolation:    return "access violation (bad pointer or array index out of range)";
        case kStackOverflow:      return "stack overflow (endless recursion or a huge local array)";
        case kDivideByZero:       return "integer division by zero";
        case kIllegalInstruction: return "illegal instruction";
        case kFloatingPoint:      return "floating point exception";
        case kCppException:       return "a C++ exception was thrown and not caught";
        case kHang:               return "the code did not return (endless loop?) and was stopped by the watchdog";
        default: break;
    }
    return "unknown crash";
}

uint64_t faultCount() noexcept { return gFaults.load(); }

bool supported() noexcept
{
   #if SG_FAULT_SEH || SG_FAULT_POSIX
    return true;
   #else
    return false;
   #endif
}

//==============================================================================
#if SG_FAULT_SEH
__declspec(noinline) int call (void (*fn) (void*), void* ctx, const void* codeAddr, int hangMs) noexcept
{
    Slot* s = tDepth == 0 ? mySlot() : nullptr;
    if (s == nullptr)
    {
        const int r = sehCall (fn, ctx);
        if (r == kStackOverflow) _resetstkoflw();
        if (r != kNone) gFaults.fetch_add (1);
        return r;
    }
    ++tDepth;
    codeRange (*s, codeAddr);
    s->hung.store (0); s->kicked.store (0);
    s->limitMs.store (hangMs);
    // the watchdog puts the thread back here when the call hangs (like longjmp, from another thread)
    RtlCaptureContext (&s->ctx);
    if (s->hung.load() != 0)
    {
        s->entered.store (0); s->hung.store (0);
        --tDepth;
        gFaults.fetch_add (1);
        return kHang;
    }
    s->entered.store (nowMs());
    const int r = sehCall (fn, ctx);
    s->entered.store (0);
    --tDepth;
    if (r == kStackOverflow) _resetstkoflw();
    if (r != kNone) gFaults.fetch_add (1);
    return r;
}

#elif SG_FAULT_POSIX
int call (void (*fn) (void*), void* ctx, const void* codeAddr, int hangMs) noexcept
{
    if (tDepth > 0 || gInstalled.load (std::memory_order_relaxed) == 0)
    {
        // nested, or no handlers yet (nobody holds the watchdog): exceptions only
        try { fn (ctx); } catch (...) { gFaults.fetch_add (1); return kCppException; }
        return kNone;
    }
    Slot* s = mySlot();
    sigjmp_buf jb;
    sigjmp_buf* const prev = tJump;
    tJump = &jb;
    ++tDepth;
    if (s != nullptr) { codeRange (*s, codeAddr); s->hung.store (0); s->kicked.store (0); s->limitMs.store (hangMs); }
    int r = sigsetjmp (jb, 0);
    if (r == 0)
    {
        if (s != nullptr) s->entered.store (nowMs());
        tInside = 1;
        try { fn (ctx); }
        catch (...) { r = kCppException; }
        tInside = 0;
    }
    else
    {
        // came back from a signal handler: make sure no signal stays blocked on this thread
        sigset_t set; sigemptyset (&set);
        for (int sg : kFaultSignals) sigaddset (&set, sg);
        sigaddset (&set, kHangSignal);
        pthread_sigmask (SIG_UNBLOCK, &set, nullptr);
    }
    if (s != nullptr) { s->entered.store (0); s->hung.store (0); }
    --tDepth;
    tJump = prev;
    if (r != kNone) gFaults.fetch_add (1);
    return r;
}

#else
int call (void (*fn) (void*), void* ctx, const void*, int) noexcept
{
    try { fn (ctx); } catch (...) { gFaults.fetch_add (1); return kCppException; }
    return kNone;
}
#endif
} // namespace sg::faultguard
