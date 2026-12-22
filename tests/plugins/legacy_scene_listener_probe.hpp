#pragma once
#include <Windows.h>

// Test-only handoff. The host reads/writes fields only across the events.
struct ListenerProbe {
    HANDLE request = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE finish = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const void* root = nullptr;
    const void* model = nullptr;
    const void* bones = nullptr;
    int frame = 0;
    float camera = 0, bone = 0;
    bool checkRevoked = false, revoked = false;
    wchar_t project[256]{};
    ~ListenerProbe() {
        CloseHandle(request);
        CloseHandle(finish);
        CloseHandle(ready);
    }
};
