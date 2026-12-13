#include "SGNode.h"
#include <cassert>
#include <iostream>
int main() {
    sg::Registry r;
    const sg::NodeSpec* called = nullptr;
    auto add = [&](const char* id, sg::Category cat, bool hidden=false) {
        sg::NodeSpec s; s.id=id; s.name=id; s.cat=cat; s.hidden=hidden;
        r.add(s,[&](const sg::NodeSpec& sp)->std::unique_ptr<sg::Node>{called=&sp;return {};});
    };
    add("svf",sg::Category::Filter); add("ladder",sg::Category::Filter);
    add("distortion",sg::Category::Shaper); add("waveshaper",sg::Category::Shaper);
    add("saw",sg::Category::Osc); add("sine",sg::Category::Osc);
    add("spectral_osc",sg::Category::Spectral); add("resynth",sg::Category::Spectral);
    add("old",sg::Category::Filter,true);
    r.addUniversalFamilies();
    int visible=0, variants=0;
    for(auto& t:r.all()) if(!t->universalFamily.empty()) {
        ++variants; visible+=!t->spec.hidden;
        r.create(t->spec.id);
        if(called != &r.find(t->nativeEngine)->spec) return 1;
    }
    if(visible!=4 || variants!=8 || !r.find("old") || r.find("universal_filter__old")) return 2;
    std::cout << "PASS: four visible families, eight aliases, original factory/spec identity preserved\n";
}
