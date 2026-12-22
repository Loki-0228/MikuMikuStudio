#pragma once
#include <functional>

namespace mikumikustudio {
class MMDApp;

// Called only at a safe UI boundary. The returned one-shot disk writer owns
// its bytes and must never send save receipts or re-enter plugin callbacks.
std::function<bool()> FreezeCrashSnapshot(MMDApp*, const wchar_t* destination, bool& effects, bool replacing);
}
