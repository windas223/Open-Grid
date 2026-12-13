#include "SGMusicalGenerator.h"
#include <cassert>
#include <iostream>
int main(){for(unsigned seed=0;seed<20;++seed)for(int root=0;root<12;++root)for(bool chord:{false,true}){sg::SeqPattern p;assert(sg::musical::generate(p,16,root,0xab5,chord,seed,.25f));for(auto n:p.notes){assert(n.start>=0&&n.start+n.len<=16.001f);assert(sg::musical::allowed(n.pitch,root,0xab5));}for(size_t i=1;i<p.notes.size();++i)if(!chord||p.notes[i].start==p.notes[i-1].start)assert(sg::musical::consonant(p.notes[i].pitch,p.notes[i-1].pitch));}std::cout<<"PASS\n";}
