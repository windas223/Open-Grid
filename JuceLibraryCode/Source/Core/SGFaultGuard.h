// =============================================================================
//  Spectra Grid - crash / hang isolation for user code (C++ Code modules and
//  natively compiled Code nodes).
//
//  call() runs a function so that a crash inside it (access violation, stack
//  overflow, divide by zero, illegal instruction, an escaping C++ exception)
//  returns an error code instead of taking the host (the DAW) down:
//    - Windows: structured exception handling (__try / __except)
//    - macOS / Linux: SIGSEGV / SIGBUS / SIGFPE / SIGILL handlers on an
//      alternate stack that siglongjmp back into call()
//  A watchdog thread also ends calls that hang (an endless loop): after
//  hangMs the thread is put back to the state it had when call() started
//  (Windows: the captured CPU context is restored while the thread is
//  suspended inside the user's module; POSIX: a signal + siglongjmp).
//
//  After a fault the user code's state can not be trusted: the caller must
//  stop calling that code (the module is switched off, the patch keeps going).
//  No engine or JUCE headers: the core stays portable.
// =============================================================================
#pragma once
#include <cstdint>
#include <memory>

namespace sg::faultguard
{
enum Code : int
{
    kNone = 0,
    kAccessViolation,       // bad pointer / out of bounds
    kStackOverflow,         // runaway recursion or a huge local array
    kDivideByZero,          // integer division by zero
    kIllegalInstruction,
    kFloatingPoint,         // a trapped floating point exception
    kCppException,          // an exception escaped the user's code
    kHang,                  // ran longer than the watchdog limit (endless loop?)
    kOther
};

const char* describe (int code) noexcept;          // "access violation (bad pointer or array index)" ...

// Runs fn (ctx). Returns kNone, or what went wrong. codeAddr: any function of the user's
// module (the hang watchdog only interrupts a thread while it executes that module's code).
// hangMs: 0 = no watchdog for this call.
int call (void (*fn) (void*), void* ctx, const void* codeAddr, int hangMs) noexcept;

template <class F>
int run (F& f, const void* codeAddr, int hangMs) noexcept
{
    return call ([] (void* p) { (*static_cast<F*> (p))(); }, &f, codeAddr, hangMs);
}

// The watchdog thread (and the POSIX signal handlers) live while someone holds a reference.
// Take one per guarded module, from a non-realtime thread (prepare / construction).
struct Watchdog;
std::shared_ptr<Watchdog> acquire();

uint64_t faultCount() noexcept;                    // faults caught since start (for tests / the debug panel)
bool supported() noexcept;                         // false where crashes can not be caught (unknown platform)
} // namespace sg::faultguard
