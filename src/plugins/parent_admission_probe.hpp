#pragma once
#include "mikumikustudio/isolated_test_desktop.hpp"
#include <cwchar>

namespace mikumikustudio::plugins::parent_admission_probe {
enum class Fault { None, Source, Scene, Frame, History, View };

inline Fault TakeArmedFault() noexcept {
    static thread_local bool consumed = false;
    if (!isolated_test_desktop::active || consumed) return Fault::None;
    wchar_t name[16]{};
    const auto length = GetEnvironmentVariableW(L"MMS_TEST_FACADE_PARENT_ADMISSION", name, 16);
    if (!length || length >= 16) return Fault::None;
    const struct { const wchar_t* name; Fault fault; } modes[] = {
        {L"source", Fault::Source}, {L"scene", Fault::Scene}, {L"frame", Fault::Frame},
        {L"history", Fault::History}, {L"view", Fault::View}
    };
    for (const auto& mode : modes) {
        if (std::wcscmp(mode.name, name)) continue;
        wchar_t arm[1024]{};
        const auto count = GetEnvironmentVariableW(L"MMS_TEST_FACADE_PARENT_ADMISSION_ARM", arm, 1024);
        if (!count || count >= 1024) break;
        const auto attributes = GetFileAttributesW(arm);
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) break;
        consumed = true;
        return mode.fault;
    }
    return Fault::None;
}

inline const char* Name(Fault fault) noexcept {
    switch (fault) {
    case Fault::Source: return "source";
    case Fault::Scene: return "scene";
    case Fault::Frame: return "frame";
    case Fault::History: return "history";
    case Fault::View: return "view";
    default: return "none";
    }
}

// Two nested scopes distinguish the final candidate's own source query from
// queries issued during preparation or by the journal's earlier admission gate.
struct Commit {
    inline static thread_local Commit* active = nullptr;
    const void* batch;
    Fault fault;
    Commit* previous;
    Commit(const void* owner, bool eligible) noexcept
        : batch(owner), fault(eligible ? TakeArmedFault() : Fault::None), previous(active) {
        if (fault != Fault::None) active = this;
    }
    ~Commit() { if (fault != Fault::None) active = previous; }
};

struct SourceQuery {
    inline static thread_local Fault fault = Fault::None;
    const Fault previous = fault;
    explicit SourceQuery(const void* batch) noexcept {
        fault = Commit::active && Commit::active->batch == batch ? Commit::active->fault : Fault::None;
    }
    ~SourceQuery() { fault = previous; }
};
}
