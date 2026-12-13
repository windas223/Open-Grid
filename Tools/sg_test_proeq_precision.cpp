#include "../Source/Core/SGProEQ.h"
#include <cassert>
#include <cmath>
#include <type_traits>
int main(){using namespace sg::proeq; static_assert(std::is_same_v<decltype(BQ{}.run(Coef{},0.0)),double>); for(double sr:{44100.,48000.,96000.}) for(int type=0;type<kNumTypes;++type) for(int stages=1;stages<=8;++stages){Coef c[8]; BQ f[8]; int n=design(type,1000,12,0.7071,sr,c,stages); double energy=0; for(int i=0;i<8192;++i){double x=i==0?1.:0.; for(int j=0;j<n;++j)x=f[j].run(c[j],x); assert(std::isfinite(x)); energy+=x*x;} assert(energy<100.);}}
