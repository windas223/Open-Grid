#pragma once
// Code assistance for modules: completion, signature and hover help, and a live linter
// that finds mistakes while you type (before the compiler runs), and plain-language explanations of compiler
// errors with "did you mean" suggestions. Pure C++ (no JUCE) so it is tested headless.
#include "SGCppNode.h"
#include <string>
#include <vector>

namespace sg::assist
{
enum class Kind { Input, Output, Param, Field, Member, Function, Macro, Keyword, Type, Local, Constant };
const char* kindName (Kind k);

struct Item
{
    std::string label;      // shown in the list
    std::string insert;     // text inserted (may add "(" or "[i]")
    std::string detail;     // type / range / description
    Kind kind = Kind::Local;
};

struct Completion
{
    int start = 0;                          // offset where the typed prefix starts (replace from here to the caret)
    std::string prefix, object;             // "Cut" and "p" for "p.Cut|"
    std::vector<Item> items;
};

// The pieces of a C++ module the assistant knows about (parsed from the source).
struct CppModel
{
    sg::cpp::Decl decl;
    struct Var { std::string name, type; int line = 0; };
    std::vector<Var> voice;                 // members of struct Voice
    std::vector<Var> locals;                // variables declared anywhere (name + type)
    std::vector<Var> functions;             // user functions (name + signature)
    // names the process() parameters use (default v ctx in out p n)
    std::string vName = "v", ctxName = "ctx", inName = "in", outName = "out", pName = "p", nName = "n";
    bool hasVoice = false, hasProcess = false;
    int processLine = 0;
};
CppModel analyseCpp (const std::string& src);

Completion completeCpp (const std::string& src, int caret, bool force, bool includeHostApis = false);
// Lower is better; supports exact/prefix matches and forgiving in-order fuzzy matches.
int matchScore (const std::string& prefix, const std::string& candidate);
// one line of help for the caret: the signature of the call being typed, or what the word under the caret is
std::string helpCpp (const std::string& src, int caret);
// what the identifier at this offset is (hover tooltip); empty if nothing known
std::string hoverCpp (const std::string& src, int offset);

// Live linter: mistakes found without the compiler (instant, while typing). Errors and warnings with lines.
std::vector<sg::cpp::Diag> lintCpp (const std::string& src);
// Rewrites a compiler message into "what went wrong" + a fix, with suggestions from the module's names.
std::string explainCpp (const std::string& compilerMessage, const std::string& src);
// Merge linter results, explained compiler errors and the SG_ declaration errors; one entry per line+message.
std::vector<sg::cpp::Diag> diagnoseCpp (const std::string& src, const std::vector<sg::cpp::Diag>& compilerOrDecl);

// Script: "what went wrong" hints for the Spectra Script compiler messages.
std::string explainScript (const std::string& message);

int editDistance (const std::string& a, const std::string& b);
std::string closest (const std::string& word, const std::vector<std::string>& candidates);   // "" if none close
} // namespace sg::assist
