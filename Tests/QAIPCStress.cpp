// Standalone Windows transport tests; no JUCE dependency required.
#define JUCE_WINDOWS 1
#define NOMINMAX
#include <windows.h>
#include <string>
#include <thread>
#include <vector>
#include <iostream>
#include <chrono>
namespace juce { struct String { std::wstring value; const wchar_t* toWideCharPointer() const { return value.c_str(); } }; }
#include "../Source/UI/QAOverlappedPipe.h"
using sgui::QAOverlappedPipe;
static juce::String name(int n) { return {L"ogqa-stress-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(n)}; }
int main() {
    for (int i=0; i<200; ++i) {
        QAOverlappedPipe server, client;
        auto id=name(i);
        if (!server.createNewPipe(id,true) || !client.openExisting(id)) return 1;
        std::vector<char> sent(1024*1024, static_cast<char>(i)), received(sent.size());
        int written=0;
        std::thread writer([&]{ written=client.write(sent.data(),static_cast<int>(sent.size()),5000); });
        int read=server.read(received.data(),static_cast<int>(received.size()),5000);
        writer.join();
        if (written != static_cast<int>(sent.size()) || read != written || sent != received) return 2;
        char byte=0; int result=0;
        auto start=std::chrono::steady_clock::now();
        std::thread reader([&]{ result=server.read(&byte,1,10000); });
        Sleep(10); server.cancel(); reader.join();
        if (result != -1 || std::chrono::steady_clock::now()-start > std::chrono::seconds(2)) return 3;
    }
    { QAOverlappedPipe server; if (!server.createNewPipe(name(201),true)) return 4;
      char b; if (server.read(&b,1,50) != -1) return 5; }
    { QAOverlappedPipe server; if (!server.createNewPipe(name(202),true)) return 6;
      { QAOverlappedPipe client; if (!client.openExisting(name(202))) return 7; }
      char b; if (server.read(&b,1,500) != -1) return 8; }
    std::cout << "PASS: 200 large transfers and cancellations, connect timeout, disconnect\n";
}
