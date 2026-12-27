#pragma once
#include "SGMutatorNeural.h"
#include <sstream>
#include <iomanip>
#include <limits>
namespace sg::mutator {
// Bootstrap committee with bounded replay and a prequential error estimate.
class NeuralCommittee {
public:
 using Features=NeuralRanker::Features;
 struct Prediction { float mean, uncertainty; };
 std::vector<NeuralRanker::Sample> samples;
 explicit NeuralCommittee(unsigned seed): models{NeuralRanker(seed),NeuralRanker(seed+17),NeuralRanker(seed+53),NeuralRanker(seed+101)}, rng(seed+211) {}
 Prediction estimate(const Features& x) const {float m=0,s=0;for(auto& n:models){float p=n.predict(x);m+=p*.25f;s+=p*p*.25f;}return {m,std::sqrt(std::max(0.f,s-m*m))};}
 float predict(const Features& x) const {return estimate(x).mean;}
 float novelty(const Features& x) const {float best=1;for(auto& a:samples){float d=0;for(size_t i=0;i<x.size();++i)d+=(x[i]-a.x[i])*(x[i]-a.x[i]);best=std::min(best,std::sqrt(d/float(x.size())));}return best;}
 float acquisition(const Features& x,int policy) const {auto p=estimate(x);return p.mean+(policy==2?1.5f:policy==1?.7f:.15f)*p.uncertainty+(policy==2?1.f:policy==1?.35f:.05f)*novelty(x);}
 void observe(const Features& x,float y){if(!std::isfinite(y))return;for(float v:x)if(!std::isfinite(v))return;y=std::clamp(y,0.f,1.f);float e=predict(x)-y;error=seen? .95f*error+.05f*e*e:e*e;++seen;append(x,y);}
 void train(unsigned epochs=2){for(auto& n:models)n.train(epochs);}
 float error=0; unsigned seen=0;
 std::string serialize() const {std::ostringstream s;s<<"OGM4 "<<samples.size()<<'\n'<<std::setprecision(std::numeric_limits<float>::max_digits10);for(auto& a:samples){s<<a.y;for(float x:a.x)s<<' '<<x;s<<'\n';}return s.str();}
 bool restore(const std::string& data){std::istringstream s(data);std::string magic;size_t count;if(!(s>>magic>>count)||magic!="OGM4"||count>2048)return false;std::vector<NeuralRanker::Sample> tmp;for(size_t i=0;i<count;++i){NeuralRanker::Sample a;if(!(s>>a.y)||!valid(a.y))return false;for(auto& x:a.x)if(!(s>>x)||!valid(x))return false;tmp.push_back(a);}std::string extra;if(s>>extra)return false;for(auto& a:tmp)append(a.x,a.y);train(8);return true;}
 const auto& networks() const {return models;}
 auto& networks() {return models;}
 std::string checkpoint() const {std::ostringstream s;s<<"OGW5\n"<<std::setprecision(std::numeric_limits<float>::max_digits10);for(auto& n:models)for(float v:n.weights())s<<v<<' ';return s.str();}
 bool loadCheckpoint(const std::string& data){std::istringstream s(data);std::string magic;if(!(s>>magic)||magic!="OGW5")return false;auto tmp=models;for(auto& n:tmp){NeuralRanker::Weights w;for(float& v:w)if(!(s>>v))return false;if(!n.setWeights(w))return false;}std::string extra;if(s>>extra)return false;models=std::move(tmp);return true;}
private:
 std::array<NeuralRanker,4> models;std::mt19937 rng;
 static bool valid(float v){return std::isfinite(v)&&v>=0&&v<=1;}
 void append(const Features& x,float y){if(samples.size()>=2048)samples.erase(samples.begin());samples.push_back({x,y});for(auto& n:models){unsigned k=rng()%4;if(k!=0)n.observe(x,y);if(k==3)n.observe(x,y);}}
};
}
