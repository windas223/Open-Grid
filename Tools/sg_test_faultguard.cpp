// Spectra Grid - crash / hang isolation test: every kind of crash in "user code" must come back as an error code
#include "SGFaultGuard.h"
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <vector>
#include <stdexcept>
using namespace sg::faultguard;
static int fails = 0;
#define CHECK(c, ...) do { if (! (c)) { ++fails; std::printf ("FAIL: "); std::printf (__VA_ARGS__); std::printf ("\n"); } else { std::printf ("ok   "); std::printf (__VA_ARGS__); std::printf ("\n"); } } while (0)

#if defined(_MSC_VER)
#define SG_TEST_NOINLINE __declspec(noinline)
#else
#define SG_TEST_NOINLINE __attribute__((noinline))
#endif

volatile int* volatile gNull = nullptr;
volatile int gZero = 0;
volatile bool gForever = true;
SG_TEST_NOINLINE static void nullWrite (void*) { *gNull = 42; }
SG_TEST_NOINLINE static void divZero (void* p) { *static_cast<int*> (p) = 100 / gZero; }
SG_TEST_NOINLINE static int recurse (int n) { volatile char big[4096]; big[0] = (char) n; return recurse (n + 1) + big[0]; }
static void stackOverflow (void*) { recurse (0); }
static void throws (void*) { throw std::runtime_error ("user bug"); }
static void spin (void* p) { auto* c = static_cast<volatile long long*> (p); while (gForever) ++*c; }
static void fine (void* p) { *static_cast<int*> (p) += 1; }

int main()
{
    auto wd = acquire();
    CHECK (supported(), "crash guard supported on this platform");
    int x = 0;
    CHECK (call (fine, &x, (const void*) &fine, 1000) == kNone && x == 1, "normal call returns kNone");
    CHECK (call (nullWrite, nullptr, (const void*) &nullWrite, 1000) == kAccessViolation, "null pointer write caught");
    CHECK (call (nullWrite, nullptr, (const void*) &nullWrite, 1000) == kAccessViolation, "second null write caught (signal not left blocked)");
    CHECK (call (divZero, &x, (const void*) &divZero, 1000) == kDivideByZero, "integer divide by zero caught");
    { const int r = call (stackOverflow, nullptr, (const void*) &stackOverflow, 1000); CHECK (r == kAccessViolation || r == kStackOverflow, "stack overflow caught (%s)", describe (r)); }
    CHECK (call (throws, nullptr, (const void*) &throws, 1000) == kCppException, "escaping C++ exception caught");
    long long cnt = 0;
    const auto t0 = std::chrono::steady_clock::now();
    const int hr = call (spin, &cnt, (const void*) &spin, 300);
    const double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count();
    CHECK (hr == kHang && ms > 250 && ms < 1200, "endless loop stopped by the watchdog after %.0f ms", ms);
    CHECK (call (fine, &x, (const void*) &fine, 1000) == kNone && x == 2, "thread still healthy after all faults");
    // several threads crashing at once
    std::vector<std::thread> th; std::vector<int> res (8, -1);
    for (int i = 0; i < 8; ++i) th.emplace_back ([&, i] { long long c = 0; res[(size_t) i] = (i % 2) ? call (nullWrite, nullptr, (const void*) &nullWrite, 500) : call (spin, &c, (const void*) &spin, 200); });
    for (auto& t : th) t.join();
    bool allOk = true; for (int i = 0; i < 8; ++i) allOk &= res[(size_t) i] == ((i % 2) ? kAccessViolation : kHang);
    CHECK (allOk, "8 threads crash / hang concurrently, all isolated");
    // overhead of a guarded call
    const int N = 200000;
    const auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; ++i) call (fine, &x, (const void*) &fine, 1000);
    const double ns = std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - t1).count() / N;
    CHECK (ns < 2000, "guarded call overhead %.0f ns (one per block)", ns);
    CHECK (faultCount() >= 14, "fault counter %llu", (unsigned long long) faultCount());
    std::printf (fails ? "\n%d FAILED\n" : "\nALL PASS\n", fails);
    return fails;
}
