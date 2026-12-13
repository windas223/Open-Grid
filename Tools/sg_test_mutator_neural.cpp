#include "SGMutatorNeural.h"
#include <iostream>
int main(){sg::mutator::NeuralRanker n(42); sg::mutator::NeuralRanker::Features a{},b{}; b[0]=1; b[15]=1; auto loss=[&]{return std::pow(n.predict(a)-.1f,2)+std::pow(n.predict(b)-.9f,2);}; auto before=loss();for(int i=0;i<32;++i){n.observe(a,.1f);n.observe(b,.9f);}n.train(100);auto after=loss();std::cout<<before<<" -> "<<after<<'\n';return after<before*.1 && n.predict(b)>n.predict(a)?0:1;}
