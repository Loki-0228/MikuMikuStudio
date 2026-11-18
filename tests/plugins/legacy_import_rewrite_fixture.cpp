#include <windows.h>
extern "C" __declspec(dllimport) int NamedValue(int);
extern "C" __declspec(dllimport) int OrdinalValue(int);
extern "C" __declspec(dllexport) int InvokeNamed(int value) { return NamedValue(value); }
extern "C" __declspec(dllexport) int InvokeOrdinal(int value) { return OrdinalValue(value); }
extern "C" __declspec(dllexport) DWORD InvokePid() { return GetCurrentProcessId(); }
extern "C" __declspec(dllexport) int FixtureReplacement(int value) { return value + 900; }
