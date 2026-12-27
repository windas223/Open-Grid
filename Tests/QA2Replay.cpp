// Feed a legacy TXT log on stdin. Reclassifies existing evidence only.
// A legacy pass cannot prove that the new sequence tests succeeded.
#include "../Source/Core/SGQA2.h"
#include <iostream>
#include <map>
#include <sstream>
int main(){
    using namespace sg;
    std::map<std::string,int> counts;
    std::string line,phase,id;
    bench::Report report;
    bool active=false;
    auto finish=[&]{
        if(!active)return;
        ++counts[phase+" "+qa2::evaluate(report,phase=="TIMING",false,phase=="TIMING" && line.rfind("WARN ",0)==0)];
        active=false;report={};
    };
    while(std::getline(std::cin,line)){
        if(line.rfind("ANALYSIS ",0)==0||line.rfind("TIMING ",0)==0){
            finish();std::istringstream(line)>>phase>>id;active=true;
        }else if(active && line.rfind("  ",0)!=0 && !line.empty() && line[0]!='[' && line.rfind("BENCH:",0)!=0)finish();
        if(active && (line.rfind("  PASS  ",0)==0 || line.rfind("  WARN  ",0)==0 || line.rfind("  FAIL  ",0)==0))
            report.add("",line.substr(8,line.find(':',8)-8),"",line[2]=='P'?bench::Pass:line[2]=='W'?bench::Warn:bench::Fail);
        if(line.rfind("WARN STRUCTURE ",0)==0 && line.find("0 failed, 0 warned, 1 skipped; 0 findings")!=std::string::npos)
            ++counts[std::string("UI ")+qa2::layout(1,0,0,1)];
    }
    finish();
    for(const auto& item:counts) std::cout<<item.first<<" "<<item.second<<"\n";
}
