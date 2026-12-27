#include "../Source/UI/ModuleControlPolicy.h"
#include <iostream>
int main()
{
    int count=0, errors=0;
    for (const auto& t : sg::Registry::get().all())
    {
        const auto& s=t->spec;
        ++count;
        std::cout << s.id << "\tIN";
        for (const auto& p:s.ins)
        {
            const bool primary=sgui::modulecontrols::primaryInput(s,p);
            std::cout << "|" << p.name << (p.autoMod?" (mod)":"") << (primary?"*":"");
            if (p.name.empty() || (p.autoMod && (p.param<0 || p.param>=(int)s.params.size()))) ++errors;
            for (const auto& out:s.outs)
                if (p.autoMod && p.name==out.name && !primary) ++errors;
        }
        std::cout << "\tOUT";
        for (const auto& p:s.outs)
        {
            std::cout << "|" << p.name;
            if (p.name.empty() || p.autoMod || p.param>=0) ++errors;
        }
        std::cout << "\n";
    }
    std::cerr << count << " specs, " << errors << " errors\n";
    return !count || errors;
}
