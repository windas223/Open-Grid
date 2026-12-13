#include "../Source/Core/SGProEQ.h"
#include <cassert>
#include <set>
int main(){using namespace sg::proeq; static_assert(pListen==64 && pOutput==68 && pDrive==104); std::set<int> ids; for(int b=0;b<kBands;++b){for(int k=0;k<8;++k) assert(ids.insert(bandBase(b)+k).second); for(int i:{targetParam(b),detectorParam(b),ratioParam(b),slopeParam(b),spectralParam(b)}) assert(ids.insert(i).second);} for(int i:{pListen,pAnalyzer,pAttack,pRelease,pOutput,pAutoGain,pTSSens,pTSRelease,pDrive}) assert(ids.insert(i).second); assert(ids.size()==kNumParams); assert(*ids.rbegin()==kNumParams-1); }
