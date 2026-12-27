#include "../Source/Core/SGQASimd.h"
#include <random>
#include <iostream>
#include <cmath>
int main() {
    using namespace sg::qascan;
    std::mt19937 rng(123);
    float samples[2050];
    for (auto& f : samples) {
        uint32_t bits = rng();
        std::memcpy(&f,&bits,4);
    }
    samples[1]=INFINITY; samples[2]=-INFINITY; samples[3]=NAN;
    samples[4]=std::numeric_limits<float>::denorm_min();
    for (auto scan : {scalar, detect(false), detect()}) {
        size_t expected=0;
        for (size_t n=0;n<=2049;++n) {
            if(n && !std::isfinite(samples[n])) ++expected;
            if(scan(samples+1,n)!=expected || countNonFinite(samples+1,n)!=expected) return 1;
        }
#if defined(__x86_64__) || defined(_M_X64)
        std::cout << (scan==scan512?"AVX512":scan==scan256?"AVX2":"scalar") << " PASS\n";
#endif
    }
}
