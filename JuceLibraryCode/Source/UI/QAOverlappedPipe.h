#pragma once
#if JUCE_WINDOWS
#include <windows.h>
#include <atomic>
#include <algorithm>
#include <mutex>
#include <string>

namespace sgui {
// One outstanding operation per endpoint. Cancellation is permanent; recreate
// the worker and both endpoints after a failed or cancelled transaction.
class QAOverlappedPipe {
public:
    QAOverlappedPipe() : stopped(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~QAOverlappedPipe() { cancel(); if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); if (stopped) CloseHandle(stopped); }
    QAOverlappedPipe(const QAOverlappedPipe&) = delete;
    QAOverlappedPipe& operator=(const QAOverlappedPipe&) = delete;
    bool createNewPipe(const juce::String& name, bool) {
        if (!stopped) return false;
        auto path = pipePath(name);
        handle = CreateNamedPipeW(path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, nullptr);
        server = true; return handle != INVALID_HANDLE_VALUE;
    }
    bool openExisting(const juce::String& name) {
        if (!stopped) return false;
        auto path = pipePath(name);
        handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        connected = handle != INVALID_HANDLE_VALUE; return connected;
    }
    void cancel() noexcept { if (stopped) SetEvent(stopped); }
    int read(void* data, int bytes, int timeout) { return transfer(data, bytes, timeout, false); }
    int write(const void* data, int bytes, int timeout) { return transfer(const_cast<void*>(data), bytes, timeout, true); }
private:
    HANDLE handle = INVALID_HANDLE_VALUE, stopped = nullptr;
    bool server = false, connected = false;
    std::mutex serial;
    static std::wstring pipePath(const juce::String& name) { return L"\\\\.\\pipe\\" + std::wstring(name.toWideCharPointer()); }
    struct Operation {
        OVERLAPPED ov{};
        Operation() { ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); }
        ~Operation() { if (ov.hEvent) CloseHandle(ov.hEvent); }
    };
    DWORD remaining(ULONGLONG deadline) const {
        if (deadline == 0) return INFINITE;
        auto now = GetTickCount64(); return now >= deadline ? 0 : static_cast<DWORD>(deadline - now);
    }
    bool complete(Operation& op, DWORD& count, ULONGLONG deadline) {
        HANDLE events[] = {stopped, op.ov.hEvent};
        if (WaitForMultipleObjects(2, events, FALSE, remaining(deadline)) == WAIT_OBJECT_0 + 1)
            return GetOverlappedResult(handle, &op.ov, &count, FALSE) != FALSE;
        CancelIoEx(handle, &op.ov);
        // Drain before freeing OVERLAPPED or caller buffer, including races with completion.
        GetOverlappedResult(handle, &op.ov, &count, TRUE);
        return false;
    }
    bool connect(ULONGLONG deadline) {
        if (connected) return true;
        if (!server) return false;
        Operation op; if (!op.ov.hEvent) return false;
        if (ConnectNamedPipe(handle, &op.ov)) return connected = true;
        auto error = GetLastError();
        if (error == ERROR_PIPE_CONNECTED) return connected = true;
        DWORD count = 0;
        return connected = (error == ERROR_IO_PENDING && complete(op, count, deadline));
    }
    int transfer(void* data, int bytes, int timeout, bool writing) {
        std::lock_guard<std::mutex> lock(serial);
        if (!stopped || handle == INVALID_HANDLE_VALUE || bytes < 0 || WaitForSingleObject(stopped, 0) != WAIT_TIMEOUT) return -1;
        const ULONGLONG deadline = timeout < 0 ? 0 : GetTickCount64() + static_cast<unsigned>(timeout);
        if (!connect(deadline)) { cancel(); return -1; }
        int total = 0;
        while (total < bytes) {
            if (WaitForSingleObject(stopped, 0) != WAIT_TIMEOUT) return -1;
            Operation op; if (!op.ov.hEvent) { cancel(); return -1; }
            DWORD count = 0, chunk = static_cast<DWORD>((std::min)(bytes-total, 65536));
            auto* p = static_cast<char*>(data) + total;
            BOOL ok = writing ? WriteFile(handle, p, chunk, &count, &op.ov) : ReadFile(handle, p, chunk, &count, &op.ov);
            if (!ok && (GetLastError() != ERROR_IO_PENDING || !complete(op, count, deadline))) { cancel(); return -1; }
            if (!count) { cancel(); return -1; }
            total += static_cast<int>(count);
        }
        return total;
    }
};
}
#else
namespace sgui { class QAOverlappedPipe : public juce::NamedPipe { public: void cancel() { close(); } }; }
#endif
