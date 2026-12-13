#include "../Source/Core/SGDiscoveryRepair.h"
#include <cassert>
int main() {
 using sg::discovery::sourceRepair::missingSemicolon;
 std::string s="void f() {\n  double x = 1\n}\n";
 assert(missingSemicolon(s,2,"expected ';' after declaration"));
 assert(s=="void f() {\n  double x = 1;\n}\n");
 assert(!missingSemicolon(s,2,"expected ';' after declaration"));
 assert(!missingSemicolon(s,2,"runtime failure"));
 assert(!missingSemicolon(s,99,"expected ';' after declaration"));
 s="\n"; assert(!missingSemicolon(s,1,"expected ';' after declaration"));
 s="SG_PARAM(x,0,1,0)"; assert(!missingSemicolon(s,1,"expected ';' after declaration"));
}
