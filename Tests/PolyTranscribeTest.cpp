#include "SGPolyTranscribe.h"
#include <iostream>
#include <set>
#include <cassert>
int main(){
 using namespace sg::transcribe;
 int hit=0,extra=0,miss=0;
 for(int sr:{44100,48000}) for(double cents:{0.,-23.,27.}) for(auto pitches:std::vector<std::set<int>>{{36,40,43},{60,64,67},{60,61,67},{48,55,60,64},{69},{45,52,57},{72,76,79,83}}){
 std::vector<float>x(sr);
 for(int n:pitches)for(int i=sr/10;i<sr*9/10;i++){
 double t=double(i)/sr-.1;
 for(int h=1;h<=6;h++)x[i]+=.12*std::min({1.,t*100,(.8-t)*100})*sin(6.283185307*t*h*440*exp2((n-69+cents*.01)/12))/h;
 }
 auto r=transcribe(x,sr);auto left=pitches;
 for(auto n:r.notes){if(fabs(n.start-.1)<.1&&fabs(n.end-.9)<.13&&left.erase(n.pitch))hit++;else extra++;}
 miss+=left.size();
 }
 assert(hit>=110 && extra<=5);
 for(int sr:{44100,96000,192000}){
    std::vector<float> x(sr/2);
    assert(transcribe(x,sr).notes.empty());
    for(size_t i=0;i<x.size();++i)x[i]=.4f*sin(6.283185307*440*i/sr);
    auto result=transcribe(x,sr);
    assert(result.notes.size()==1 && result.notes[0].pitch==69 && result.notes[0].end<=.5);
    auto bytes=toMidiFile(result.notes);
    assert(bytes.size()>30 && bytes[0]=='M' && bytes[1]=='T' && bytes[bytes.size()-2]==47);
 }
 std::cout<<hit<<" matched "<<extra<<" extra "<<miss<<" missing\n";
}
