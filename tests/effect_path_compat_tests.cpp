// Execute the same path/IAT bodies without loading or distributing MME.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
namespace {
HANDLE faultFile = INVALID_HANDLE_VALUE;
bool failRestore = false, failRead = false;
unsigned partialReads = 0, restoreFailures = 0;
BOOL WINAPI TestAssignmentSetPointer(HANDLE, LARGE_INTEGER, PLARGE_INTEGER, DWORD);
BOOL WINAPI TestAssignmentRead(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
}
#define SetFilePointerEx TestAssignmentSetPointer
#define ReadFile TestAssignmentRead
#include "../src/exports/effect_paths.cpp"
#undef ReadFile
#undef SetFilePointerEx
#include "../src/render/legacy_mme_offscreen_history.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <new>

// This fixture has no host load operation or progress window.
namespace mikumikustudio::progress_dialog {
MmsHandle ActiveLoadHandle() noexcept { return 0; }
void ReportLoadSubstep(const wchar_t*, const wchar_t*, uint64_t, uint64_t, float, bool) noexcept {}
}
namespace mikumikustudio::plugins {
static LegacyMmeStartupStatus fixtureMmeStatus;
const LegacyMmeStartupStatus& LegacyMmeStatus() noexcept {
    return fixtureMmeStatus;
}
}
namespace mikumikustudio::effect_compile_cache {
bool TryCreateEffect(void*, IDirect3DDevice9*, LPCWSTR, const void*, const void*,
                     DWORD, void*, void**, void**, HRESULT&) noexcept { return false; }
bool TryCreatePrepared(void*, IDirect3DDevice9*, LPCWSTR, const void*, DWORD,
                       void*, void**, void**, HRESULT&) noexcept { return false; }
void PrepareProject(void*, std::vector<std::wstring>, std::vector<std::wstring>, bool, HWND, UINT) noexcept {}
void CancelProject() noexcept {}
bool ProjectPending() noexcept { return false; }
}
namespace mikumikustudio::legacy_mmd_plugin {
HRESULT CompileEffectFile(EffectFileArguments& args, EffectFileBody body, void* context) {
    return body(args, context);
}
HRESULT CallEffectCompiler(EffectFileArguments& args, EffectFileBody body, void* context) {
    return body(args, context);
}
}

namespace {
thread_local bool failAllocation = false;
thread_local int allocationFailureAfter = -1;
unsigned traces = 0;
wchar_t tracedPath[32768]{}, compilerPath[32768]{};
char compiledBytes[64]{};
DWORD compiledLength = 0;
BOOL WINAPI TestAssignmentSetPointer(HANDLE file, LARGE_INTEGER distance, PLARGE_INTEGER position, DWORD origin) {
    if (file == faultFile && failRestore && origin == FILE_BEGIN && distance.QuadPart == 7) {
        ++restoreFailures; failRestore = false; SetLastError(ERROR_SEEK); return FALSE;
    }
    return SetFilePointerEx(file, distance, position, origin);
}
BOOL WINAPI TestAssignmentRead(HANDLE file, LPVOID bytes, DWORD count, LPDWORD read, LPOVERLAPPED overlapped) {
    if (file == faultFile && failRead) {
        ++partialReads; failRead = false;
        const BOOL result = ReadFile(file, bytes, count ? 1 : 0, read, overlapped);
        if (!result) return result;
        SetLastError(ERROR_CRC); return FALSE;
    }
    return ReadFile(file, bytes, count, read, overlapped);
}
}
void* operator new(std::size_t size) {
    if (failAllocation || allocationFailureAfter == 0) throw std::bad_alloc();
    if (allocationFailureAfter > 0) --allocationFailureAfter;
    if (auto* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
namespace mikumikustudio::runtime_log {
void Write(const char*, ...) noexcept { ++traces; SetLastError(8811); }
void WritePath(const char*, const wchar_t* path) noexcept {
    ++traces; wcscpy_s(tracedPath, path ? path : L""); SetLastError(8812);
}
}
namespace {
using namespace mikumikustudio;
unsigned checks = 0;
void Check(bool ok, const char* message) {
    ++checks;
    if (!ok) { std::fprintf(stderr, "FAIL: %s (error=%lu)\n", message, GetLastError()); std::exit(1); }
}
void Write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary); out << text;
    Check(bool(out), "create owned path fixture");
}
std::string Bytes(const fs::path& file) {
    std::ifstream in(file, std::ios::binary); return {std::istreambuf_iterator<char>(in), {}};
}
std::string NativeBytes(const fs::path& file) {
    std::string value;
    Check(text_encoding::EncodeExact(file.c_str(), GetACP(), value), "encode exact native path for API fixture");
    return value;
}
std::string Read(const char* path) {
    HANDLE file = OpenEffectFile(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "open existing effect through compatibility API");
    std::array<char, 64> bytes{}; DWORD count = 0;
    Check(ReadFile(file, bytes.data(), DWORD(bytes.size()), &count, nullptr) != FALSE, "read actual resolved file");
    CloseHandle(file); return {bytes.data(), count};
}
void LongManagedPreferences(const fs::path& root) {
    const auto alias = root / L"legacy-cache-ini" / L"MMEffect.ini";
    const auto settings = root / std::wstring(125, L'a') / std::wstring(125, L'b') / L"MMEffect.ini";
    const fs::path nativeSettings = win32_file_path::Extended(settings);
    Check(settings.native().size() > MAX_PATH, "managed preferences exceed the Win32 path limit");
    Write(alias, "cache decoy");
    Write(nativeSettings, "initial");
    auto& status = plugins::fixtureMmeStatus;
    status.directory = alias.parent_path();
    status.settingsFile = settings;
    status.loaded = true;
    const auto ansi = NativeBytes(alias);
    Check(EffectFileAttributes(ansi.c_str()) != INVALID_FILE_ATTRIBUTES && Read(ansi.c_str()) == "initial",
        "legacy ANSI attributes and read use the same long managed file");
    const HANDLE file = OpenEffectFileW(alias.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "wide hook opens the long managed file for overwrite");
    constexpr char saved[] = "saved";
    DWORD written = 0;
    const bool writeOk = WriteFile(file, saved, DWORD(sizeof(saved) - 1), &written, nullptr) &&
        written == sizeof(saved) - 1;
    CloseHandle(file);
    Check(writeOk && Read(ansi.c_str()) == saved && Bytes(nativeSettings) == saved && Bytes(alias) == "cache decoy",
        "writing the managed preferences leaves the cache path untouched");
    status = {};
}
void ProjectSuffixPaths(const fs::path& root) {
    for (const auto* suffix : {L".pmm", L".pmm1", L".PmM1111", L".pmm-recovery"}) {
        const auto project = root / (std::wstring(L"suffix") + suffix);
        const auto expected = root / (L"suffix.emm" + std::wstring(suffix).substr(4));
        Check(pmm_paths::IsProject(project) && pmm_paths::Effect(project) == expected,
            "PMM filename suffix pairs with the same EMM suffix without selecting a format version");
    }
    for (const auto* suffix : {L".emm", L".emm1", L".EmM1111", L".emm-recovery"}) {
        const auto effect = root / (std::wstring(L"explicit") + suffix);
        Check(pmm_paths::IsEffect(effect) && !pmm_paths::IsProject(effect) && pmm_paths::Effect(effect) == effect,
            "an explicitly chosen EMM retains its exact suffix and spelling");
    }
    Check(!pmm_paths::IsProject(root / L"folder.pmm" / L"picture.png") &&
        !pmm_paths::IsProject(root / L"scene.pmm1.txt") && !pmm_paths::IsEffect(root / L"scene.emm1.fx"),
        "only the final extension routes project and assignment files");
}
void ProjectNotificationAliases(const fs::path& root) {
    const auto folder = root / (L"notification-alias-" + std::to_wstring(GetCurrentProcessId()));
    const auto project = folder / L"scene.pmm1";
    const auto effect = pmm_paths::Effect(project);
    const auto baseEffect = folder / L"scene.emm";
    const auto local = folder / L"notification-effects" / L"assigned.fx";
    const auto legacy = root / L"notification-effects" / L"assigned.fx";
    const std::string assignment = "[Effect]\nPmd1=notification-effects/assigned.fx\n";
    Write(project, "PMM suffix routing fixture"); Write(effect, assignment);
    Write(baseEffect, "base-effect-must-stay"); Write(local, "version-project"); Write(legacy, "version-exe");
    const auto before = projectAliases.size();
    const auto baseProject = folder / L"scene.pmm";
    SetLastError(6611);
    Check(EffectProjectNotificationPath(baseProject.c_str()) == baseProject.wstring() && GetLastError() == 6611 &&
        projectAliases.size() == before, "plain PMM notifications use their own path without consuming an alias");
    SetLastError(6612);
    Check(EffectProjectNotificationPath(nullptr).empty() && EffectProjectNotificationPath(L"").empty() && GetLastError() == 6612,
        "empty notification input neither registers an alias nor changes last error");
    SetLastError(6613);
    const fs::path notification = EffectProjectNotificationPath(project.c_str());
    const DWORD preparedError = GetLastError();
    auto virtualEffect = notification; virtualEffect.replace_extension(L".emm");
    Check(!notification.empty() && notification.extension() == L".pmm" && notification.parent_path() == folder &&
        projectAliases.size() == before + 1 && preparedError == 6613 && !fs::exists(notification) && !fs::exists(virtualEffect),
        "versioned project registers one absent virtual PMM and EMM without materializing either file");
    const auto alternate = folder / L"." / project.filename();
    SetLastError(6614);
    Check(EffectProjectNotificationPath(alternate.c_str()) == notification.wstring() && GetLastError() == 6614 &&
        projectAliases.size() == before + 1, "repeated normalized project notifications reuse the same stable alias");
    SetLastError(6615);
    Check(EffectProjectNotificationPath(effect.c_str()) == effect.wstring() && GetLastError() == 6615 &&
        projectAliases.size() == before + 1, "explicit versioned EMM notification remains its exact file");
    const auto alias = NativeBytes(virtualEffect), expanded = NativeBytes(legacy);
    PrepareEffectProjectPaths(project.c_str());
    Check(Read(expanded.c_str()) == "version-project", "PMM1 preparation uses EMM1 relative assignments");
    PrepareEffectProjectPaths(effect.c_str());
    Check(Read(expanded.c_str()) == "version-project", "explicit EMM1 preparation keeps its own assignment suffix");
    PrepareEffectProjectPaths(nullptr);
    Check(Read(expanded.c_str()) == "version-exe", "workspace reset still retires only relative assignments");
    Check(Read(alias.c_str()) == assignment && Read(expanded.c_str()) == "version-project",
        "queued notification alias survives reset and parsing the actual EMM1 restores its relative effects");
    Check(EffectFileAttributes(alias.c_str()) == GetFileAttributesW(effect.c_str()),
        "registered virtual EMM attributes describe its exact retained file");
    HANDLE file = OpenEffectFile(alias.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "mapped EMM1 can be opened exclusively for a same-handle cursor check");
    LARGE_INTEGER zero{}, seven{}, position{}; seven.QuadPart = 7;
    Check(SetFilePointerEx(file, zero, &position, FILE_CURRENT) && position.QuadPart == 0 &&
        SetFilePointerEx(file, seven, nullptr, FILE_BEGIN), "mapped EMM1 begins at byte zero and permits a nonzero cursor");
    SetLastError(6616);
    Check(TrackAssignmentRead(file, true, FILE_ATTRIBUTE_NORMAL) == file && GetLastError() == 6616 &&
        SetFilePointerEx(file, zero, &position, FILE_CURRENT) && position.QuadPart == 7,
        "versioned same-handle parsing preserves caller cursor and last error");
    CloseHandle(file);
    std::array<wchar_t, 32768> converted{};
    SetLastError(6617);
    Check(DecodeEffectPath(CP_ACP, 0, alias.c_str(), -1, converted.data(), int(converted.size())) > 0 &&
        fs::path(converted.data()) == virtualEffect && GetLastError() == 6617,
        "generic byte conversion preserves the virtual spelling rather than applying a write alias");
    file = CreateFileW(converted.data(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND && Bytes(effect) == assignment,
        "ordinary wide opens remain outside the MMEffect ANSI import mapping");
    file = OpenEffectFile(alias.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "explicitly registered notification permits native MME to create its EMM1");
    DWORD written = 0;
    Check(WriteFile(file, "mapped-save", 11, &written, nullptr) && written == 11, "write native MME bytes to registered destination");
    CloseHandle(file);
    Check(Bytes(effect) == "mapped-save" && Bytes(baseEffect) == "base-effect-must-stay" && !fs::exists(virtualEffect),
        "registered write changes only the retained EMM and never the base EMM or virtual filename");
    Write(effect, assignment);
    const auto unregistered = folder / L"~mms-unregistered.emm";
    Write(unregistered, "unregistered"); const auto unregisteredBytes = NativeBytes(unregistered);
    file = OpenEffectFile(unregisteredBytes.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE && WriteFile(file, "native", 6, &written, nullptr) && written == 6,
        "an unregistered lookalike remains an ordinary native write"); CloseHandle(file);
    Check(Bytes(unregistered) == "native" && Bytes(effect) == assignment && Bytes(baseEffect) == "base-effect-must-stay",
        "lookalike virtual names cannot redirect writes to any project EMM");
    HANDLE locked = CreateFileW(effect.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(locked != INVALID_HANDLE_VALUE, "lock retained EMM against a registered read");
    file = OpenEffectFile(alias.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION,
        "a registered read preserves its destination sharing failure instead of falling back"); CloseHandle(locked);
    const auto unallocatedProject = folder / L"unallocated.pmm11";
    failAllocation = true; SetLastError(6618);
    const auto unavailable = EffectProjectNotificationPath(unallocatedProject.c_str());
    const DWORD unavailableError = GetLastError(); failAllocation = false;
    Check(unavailable.empty() && unavailableError == 6618 && projectAliases.size() == before + 1,
        "allocation failure returns an empty notification without publishing a partial alias or changing last error");
    for (const DWORD access : {DWORD(GENERIC_READ), DWORD(GENERIC_WRITE)}) {
        failAllocation = true;
        file = OpenEffectFile(alias.c_str(), access, 0, nullptr, access == GENERIC_READ ? OPEN_EXISTING : CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        const DWORD error = GetLastError(); failAllocation = false;
        Check(file == INVALID_HANDLE_VALUE && error == ERROR_NOT_ENOUGH_MEMORY && Bytes(effect) == assignment &&
            !fs::exists(virtualEffect), "failed mapped-read or mapped-write allocation cannot access a physical virtual file");
    }
    failAllocation = true;
    const auto failedAttributes = EffectFileAttributes(alias.c_str());
    const DWORD attributesError = GetLastError(); failAllocation = false;
    Check(failedAttributes == INVALID_FILE_ATTRIBUTES && attributesError == ERROR_NOT_ENOUGH_MEMORY,
        "failed exact alias allocation retains the Win32 attribute error contract");
    Write(virtualEffect, "unrelated-virtual-file");
    for (const DWORD access : {DWORD(GENERIC_READ), DWORD(GENERIC_WRITE)}) {
        file = OpenEffectFile(alias.c_str(), access, 0, nullptr, access == GENERIC_READ ? OPEN_EXISTING : CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_EXISTS,
            "a real file occupying a registered virtual EMM refuses both reads and writes");
    }
    Check(EffectFileAttributes(alias.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_EXISTS &&
        Bytes(virtualEffect) == "unrelated-virtual-file" && Bytes(effect) == assignment,
        "virtual EMM conflict preserves both the real occupant and retained effects");
    const fs::path replacement = EffectProjectNotificationPath(project.c_str());
    Check(!replacement.empty() && replacement != notification && projectAliases.size() == before + 2,
        "collision recovery publishes a new alias without retargeting a queued old alias");
    Check(DeleteFileW(virtualEffect.c_str()) != FALSE, "remove only this test's colliding EMM file");
    Write(notification, "unrelated-virtual-project");
    file = OpenEffectFile(alias.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_EXISTS && Bytes(effect) == assignment &&
        Bytes(notification) == "unrelated-virtual-project", "a real virtual-PMM occupant also prevents derived EMM writes");
    Check(DeleteFileW(notification.c_str()) != FALSE && Read(alias.c_str()) == assignment,
        "an original queued alias still resolves its original EMM after the external collision is removed");
    const auto nextSequence = projectAliasSequence + 1;
    const auto collisionName = [&](std::uint64_t sequence, const wchar_t* extension) {
        return folder / (L"~mms-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(sequence) + extension);
    };
    const auto occupiedPmm = collisionName(nextSequence, L".pmm"), occupiedEmm = collisionName(nextSequence + 1, L".emm");
    Write(occupiedPmm, "existing-pmm"); Write(occupiedEmm, "existing-emm");
    const fs::path afterCollisions = EffectProjectNotificationPath((folder / L"other.pmm111").c_str());
    auto afterCollisionEffect = afterCollisions; afterCollisionEffect.replace_extension(L".emm");
    Check(!afterCollisions.empty() && afterCollisions != occupiedPmm && afterCollisionEffect != occupiedEmm &&
        Bytes(occupiedPmm) == "existing-pmm" && Bytes(occupiedEmm) == "existing-emm",
        "alias registration skips existing PMM and EMM spellings without changing either occupant");
    Write(folder / L"other.emm111", "independent-other-version");
    Check(Read(NativeBytes(afterCollisionEffect).c_str()) == "independent-other-version" && Read(alias.c_str()) == assignment,
        "separately queued suffix notifications retain distinct original EMM destinations");
    Check(DeleteFileW(occupiedPmm.c_str()) && DeleteFileW(occupiedEmm.c_str()), "remove only owned initial-collision fixtures");
    const auto retained = projectAliases.size();
    // White-box capacity injection avoids thousands of disk probes while the
    // public boundary still executes its real refusal and stable-reuse paths.
    while (projectAliases.size() < kMaxProjectAliases) {
        const auto number = std::to_wstring(projectAliases.size());
        projectAliases.push_back({folder / (L"~mms-capacity-" + number + L".emm"), folder / (L"capacity-" + number + L".emm1")});
    }
    SetLastError(6619);
    const auto full = EffectProjectNotificationPath((folder / L"over-capacity.pmm1").c_str());
    const DWORD fullError = GetLastError();
    Check(full.empty() && fullError == 6619 && projectAliases.size() == kMaxProjectAliases &&
        EffectProjectNotificationPath(project.c_str()) == notification.wstring(),
        "full alias capacity refuses new registrations but preserves a previously queued stable mapping");
    projectAliases.resize(retained);
    const auto sequence = projectAliasSequence;
    projectAliasSequence = std::numeric_limits<std::uint64_t>::max();
    const auto exhaustedProject = folder / L"sequence-exhausted.pmm1";
    SetLastError(6620);
    const auto exhausted = EffectProjectNotificationPath(exhaustedProject.c_str());
    const DWORD exhaustedError = GetLastError();
    Check(exhausted.empty() && exhaustedError == 6620 && projectAliases.size() == retained &&
        projectAliasSequence == std::numeric_limits<std::uint64_t>::max(),
        "exhausted alias sequence fails without wrapping into an earlier queued identity");
    projectAliasSequence = sequence;
    PrepareEffectProjectPaths(nullptr);
}
void AssignmentPaths(const fs::path& root) {
    const auto project = root / L"projects" / L"scene.pmm";
    auto emm = project; emm.replace_extension(L".emm");
    const auto local = project.parent_path() / L"effects" / L"assigned.fx";
    const auto legacy = root / L"effects" / L"assigned.fx";
    Write(local, "project-red"); Write(legacy, "exe-green");
    const std::string assignment = "[Info]\r\nVersion = 3\r\n[Effect]\r\nPmd1 = \"effects/assigned.fx\"\r\n";
    Write(emm, assignment);
    fs::create_directory(root / L"browse"); fs::current_path(root / L"browse");
    SetLastError(4411); PrepareEffectProjectPaths(project.c_str());
    Check(GetLastError() == 4411, "project preparation preserves caller last error");
    const auto path = NativeBytes(legacy);
    Check(Read(path.c_str()) == "project-red", "project-relative file precedes an existing exe-relative file");
    PrepareEffectProjectPaths((root / L"another-model.pmx").c_str());
    Check(Read(path.c_str()) == "project-red", "model notification does not replace project-relative aliases");
    Check(EffectFileAttributes(path.c_str()) != INVALID_FILE_ATTRIBUTES, "attribute probe sees project-relative effect");
    std::array<wchar_t, 32768> converted{};
    const int size = DecodeEffectPath(CP_ACP, 0, path.c_str(), -1, nullptr, 0);
    Check(size == int(legacy.native().size() + 1), "generic conversion retains the original path and terminator");
    SetLastError(4422);
    Check(DecodeEffectPath(CP_ACP, 0, path.c_str(), -1, converted.data(), int(converted.size())) == size &&
        fs::path(converted.data()) == legacy && GetLastError() == 4422, "generic conversion repairs encoding without applying project aliases");
    Check(DecodeEffectPath(CP_ACP, 0, path.c_str(), -1, converted.data(), size - 1) == 0 && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
        "conversion retains insufficient-buffer contract");
    Check(DecodeEffectPath(CP_ACP, 0, path.c_str(), -1, converted.data(), -1) == 0 && GetLastError() == ERROR_INVALID_PARAMETER,
        "conversion rejects negative capacity");
    alignas(wchar_t) std::array<char, 2048> overlapping{};
    for (int capacity : {1, 1024}) {
        std::strcpy(overlapping.data(), path.c_str());
        const auto original = MultiByteToWideChar(CP_ACP, 0, overlapping.data(), -1,
            reinterpret_cast<wchar_t*>(overlapping.data()), capacity);
        const auto error = GetLastError();
        std::strcpy(overlapping.data(), path.c_str());
        Check(original == 0 && DecodeEffectPath(CP_ACP, 0, overlapping.data(), -1,
            reinterpret_cast<wchar_t*>(overlapping.data()), capacity) == original && GetLastError() == error,
            "mapped conversion retains native same-address invalid-parameter result");
    }
    Check(DecodeEffectPath(CP_ACP, 0, overlapping.data(), -1, reinterpret_cast<wchar_t*>(overlapping.data()), 0) == size,
        "same-address size query remains permitted without writing output");
    for (DWORD access : {DWORD(GENERIC_WRITE), DWORD(GENERIC_READ | GENERIC_WRITE), DWORD(FILE_APPEND_DATA)}) {
        HANDLE file = OpenEffectFile(path.c_str(), access, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(file != INVALID_HANDLE_VALUE, "write-access open retains native target");
        LARGE_INTEGER end{}; SetFilePointerEx(file, end, nullptr, FILE_END); DWORD count = 0;
        Check(WriteFile(file, "+", 1, &count, nullptr) && count == 1, "write native target"); CloseHandle(file);
        Check(Bytes(local) == "project-red", "write requests never use read alias");
    }
    HANDLE disposable = OpenEffectFile(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    Check(disposable != INVALID_HANDLE_VALUE, "open delete-on-close native fixture"); CloseHandle(disposable);
    Check(!fs::exists(legacy) && Bytes(local) == "project-red", "delete-on-close is never classified as a read-only alias request");
    Write(legacy, "exe-green");
    Check(DecodeEffectPath(CP_ACP, 0, path.c_str(), -1, converted.data(), int(converted.size())) == size,
        "restore a complete generic conversion after argument failure checks");
    HANDLE wideWrite = CreateFileW(converted.data(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(wideWrite != INVALID_HANDLE_VALUE, "wide write after generic conversion opens the original file");
    DWORD written = 0;
    Check(WriteFile(wideWrite, "native", 6, &written, nullptr) && written == 6, "write actual converted wide filename");
    CloseHandle(wideWrite);
    Check(Bytes(local) == "project-red" && Bytes(legacy).find("native") == 0,
        "generic conversion followed by wide write cannot write through the project alias");
    Check(DeleteFileW(converted.data()) && !fs::exists(legacy) && Bytes(local) == "project-red",
        "generic conversion followed by wide deletion only deletes the original file");
    Write(legacy, "exe-green");
    HANDLE locked = CreateFileW(local.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(locked != INVALID_HANDLE_VALUE, "exclusively lock project effect while different EXE effect exists");
    HANDLE refused = OpenEffectFile(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(refused == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION,
        "locked project alias retains its failure instead of reading the EXE effect");
    CloseHandle(locked);
    const auto missing = NativeBytes(root / L"absent.fx");
    GetFileAttributesA(missing.c_str()); const DWORD missingError = GetLastError();
    Check(EffectFileAttributes(missing.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == missingError,
        "missing attribute retains native failure code");
    failAllocation = true;
    HANDLE file = OpenEffectFile(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    failAllocation = false;
    Check(file != INVALID_HANDLE_VALUE, "allocation failure cannot escape the native open wrapper"); CloseHandle(file);
    failAllocation = true; PrepareEffectProjectPaths(project.c_str()); failAllocation = false;
    Check(Read(path.c_str()) == "exe-green", "failed new project preparation retires old aliases");
    PrepareEffectProjectPaths(project.c_str());
    const auto emmPath = NativeBytes(emm);
    PrepareEffectProjectPaths(nullptr);
    Check(Read(path.c_str()) == "exe-green", "workspace reset retires relative aliases");
    file = OpenEffectFile(emmPath.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "native MME menu can open its EMM exclusively");
    LARGE_INTEGER zero{}, position{}, saved{}; saved.QuadPart = 7;
    Check(SetFilePointerEx(file, zero, &position, FILE_CURRENT) && position.QuadPart == 0,
        "exclusive EMM probe returns the newly opened handle at its initial cursor");
    Check(SetFilePointerEx(file, saved, nullptr, FILE_BEGIN), "set a nonzero native EMM cursor");
    SetLastError(4433);
    Check(TrackAssignmentRead(file, true, FILE_ATTRIBUTE_NORMAL) == file && GetLastError() == 4433 &&
        SetFilePointerEx(file, zero, &position, FILE_CURRENT) && position.QuadPart == 7,
        "same-handle EMM parser preserves a nonzero cursor and incoming last error");
    char nextByte = 0; DWORD read = 0;
    Check(ReadFile(file, &nextByte, 1, &read, nullptr) && read == 1 && nextByte == assignment[7],
        "caller consumes the next original byte after compatibility parsing");
    CloseHandle(file);
    Check(Read(path.c_str()) == "project-red", "direct EMM reads install aliases from its actual directory");
    Check(Bytes(emm) == assignment, "compatibility never rewrites assignment contents");
    file = CreateFileW(emm.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE && SetFilePointerEx(file, saved, nullptr, FILE_BEGIN),
        "prepare an exclusively owned EMM for partial-read failure");
    faultFile = file; failRead = true; SetLastError(4444);
    Check(TrackAssignmentRead(file, true, FILE_ATTRIBUTE_NORMAL) == file && GetLastError() == 4444 && partialReads == 1 &&
        SetFilePointerEx(file, zero, &position, FILE_CURRENT) && position.QuadPart == 7,
        "a partial failed read keeps the native handle cursor and original last error");
    faultFile = INVALID_HANDLE_VALUE; CloseHandle(file);
    Check(Read(path.c_str()) == "exe-green", "partial EMM reads never publish partial or stale aliases");
    PrepareEffectProjectPaths(project.c_str());
    file = CreateFileW(emm.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE && SetFilePointerEx(file, saved, nullptr, FILE_BEGIN),
        "prepare EMM cursor restoration failure");
    faultFile = file; failRestore = true;
    Check(TrackAssignmentRead(file, true, FILE_ATTRIBUTE_NORMAL) == INVALID_HANDLE_VALUE &&
        GetLastError() == ERROR_SEEK && restoreFailures == 1,
        "failed cursor restoration refuses the modified successful handle with its actual error");
    BY_HANDLE_FILE_INFORMATION information{};
    Check(!GetFileInformationByHandle(file, &information) && GetLastError() == ERROR_INVALID_HANDLE,
        "cursor restoration failure closes its private handle exactly once");
    faultFile = INVALID_HANDLE_VALUE;
    Check(Read(path.c_str()) == "exe-green", "failed cursor restoration does not publish an assignment");
    PrepareEffectProjectPaths(project.c_str());
    file = OpenEffectFile(emmPath.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    Check(file != INVALID_HANDLE_VALUE && GetFileInformationByHandle(file, &information),
        "asynchronous EMM opens retain a usable native handle without synchronous probing");
    CloseHandle(file);
    Check(Read(path.c_str()) == "exe-green", "a newly selected asynchronous EMM cannot retain another assignment");
    PrepareEffectProjectPaths((root / L"no-sidecar.pmm").c_str());
    Check(Read(path.c_str()) == "exe-green", "opening a project without EMM cannot retain previous aliases");
    for (const auto& sample : {std::pair<UINT, const wchar_t*>{932, L"ソフト"}, {936, L"中文效果"}, {65001, L"中文效果"}}) {
        const auto relative = fs::path(sample.second) / L"assigned.fx";
        Write(project.parent_path() / relative, "encoded-blue");
        std::string encoded; Check(text_encoding::EncodeExact(relative.c_str(), sample.first, encoded), "encode exact foreign EMM path");
        Write(emm, "[Effect]\nPmd1 = " + encoded + "\n"); PrepareEffectProjectPaths(project.c_str());
        const auto absolute = root / relative;
        Check(text_encoding::EncodeExact(absolute.c_str(), sample.first, encoded), "encode MME expanded path");
        Check(Read(encoded.c_str()) == "encoded-blue", "foreign path and CP932 trail separator resolve against project directory");
    }
    Write(emm, "[Effect]\nPmd1 = effects/assigned.fx\n"); PrepareEffectProjectPaths(project.c_str());
    Write(emm, std::string(16 * 1024 * 1024 + 1, 'x')); PrepareEffectProjectPaths(project.c_str());
    Check(Read(path.c_str()) == "exe-green", "oversized assignment is bounded and does not preserve aliases");
    file = CreateFileW(emm.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE && SetFilePointerEx(file, saved, nullptr, FILE_BEGIN), "open an oversized EMM handle");
    SetLastError(4455);
    Check(TrackAssignmentRead(file, true, FILE_ATTRIBUTE_NORMAL) == file && GetLastError() == 4455 &&
        SetFilePointerEx(file, zero, &position, FILE_CURRENT) && position.QuadPart == 7,
        "oversized same-handle assignments leave the native cursor and last error intact");
    CloseHandle(file);
    SetLastError(4466);
    Check(TrackAssignmentRead(INVALID_HANDLE_VALUE, true, FILE_ATTRIBUTE_NORMAL) == INVALID_HANDLE_VALUE && GetLastError() == 4466,
        "failed native opens are not parsed or given a replacement error");
    PrepareEffectProjectPaths(nullptr);
}
HRESULT WINAPI CreateMock(IDirect3DDevice9*, LPCWSTR, const void*, const void*, DWORD, void*, void** effect, void**) {
    Check(GetLastError() == 5533, "effect diagnostics restore incoming error before calling original compiler");
    if (effect) *effect = reinterpret_cast<void*>(0x1234);
    SetLastError(5544); return E_FAIL;
}
HRESULT WINAPI ReadCompilerMock(IDirect3DDevice9*, LPCWSTR filename, const void*, const void*, DWORD, void*, void**, void**) {
    Check(GetLastError() == 5533, "compiler redirection retains incoming last error");
    wcscpy_s(compilerPath, filename ? filename : L"");
    compiledLength = 0;
    HANDLE file = CreateFileW(filename, GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
    const bool read = ReadFile(file, compiledBytes, sizeof(compiledBytes), &compiledLength, nullptr) != FALSE;
    const DWORD error = read ? 5544 : GetLastError();
    CloseHandle(file); SetLastError(error);
    return read ? S_OK : HRESULT_FROM_WIN32(error);
}
void CompilerDiagnostics(const fs::path& root) {
    std::array<void*, 107> table{};
    for (auto& slot : table) slot = reinterpret_cast<void*>(&CreateMock);
    void* object = table.data(); void* effect = nullptr;
    originalEffectFile.store(&CreateMock);
    const unsigned before = traces; SetLastError(5533);
    Check(TraceEffectFile(reinterpret_cast<IDirect3DDevice9*>(&object), L"fixture.fx", nullptr, nullptr, 0,
        &object, &effect, nullptr) == E_FAIL && effect == reinterpret_cast<void*>(0x1234) && GetLastError() == 5544,
        "effect diagnostics preserve original HRESULT output and last error");
    Check(traces >= before + 14, "effect file and device/pool dispatch targets are traced");
    auto* guard = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS);
    Check(guard != nullptr, "reserve unreadable dispatch object");
    SetLastError(5533);
    Check(TraceEffectFile(reinterpret_cast<IDirect3DDevice9*>(guard), nullptr, nullptr, nullptr, 0,
        guard, nullptr, nullptr) == E_FAIL && GetLastError() == 5544, "unreadable device and pool diagnostics do not dereference them");
    originalEffectFile.store(nullptr);
    Check(TraceEffectFile(nullptr, nullptr, nullptr, nullptr, 0, nullptr, static_cast<void**>(guard), nullptr) == E_NOINTERFACE,
        "missing compiler and unreadable output slot do not crash diagnostics");
    VirtualFree(guard, 0, MEM_RELEASE);
    const auto project = root / L"compiler" / L"scene.pmm";
    auto emm = project; emm.replace_extension(L".emm");
    const auto local = project.parent_path() / L"effects" / L"compile.fx";
    const auto legacy = root / L"effects" / L"compile.fx";
    Write(local, "compile-project"); Write(legacy, "compile-exe");
    Write(emm, "[Effect]\nPmd1=effects/compile.fx\n");
    PrepareEffectProjectPaths(project.c_str());
    originalEffectFile.store(&ReadCompilerMock);
    SetLastError(5533);
    Check(TraceEffectFile(nullptr, legacy.c_str(), nullptr, nullptr, 0, nullptr, nullptr, nullptr) == S_OK &&
        GetLastError() == 5544 && fs::path(compilerPath) == local && fs::path(tracedPath) == local &&
        std::string(compiledBytes, compiledLength) == "compile-project",
        "known read-only effect compilation receives and traces the exact project-relative file");
    HANDLE locked = CreateFileW(local.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(locked != INVALID_HANDLE_VALUE, "lock project compiler input while the EXE input remains readable");
    SetLastError(5533);
    Check(TraceEffectFile(nullptr, legacy.c_str(), nullptr, nullptr, 0, nullptr, nullptr, nullptr) ==
        HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) && GetLastError() == ERROR_SHARING_VIOLATION &&
        fs::path(compilerPath) == local && fs::path(tracedPath) == local,
        "compiler retains its original sharing HRESULT and target without falling back to a different effect");
    CloseHandle(locked);
    for (const auto& sample : {std::pair<UINT, const wchar_t*>{932, L"ソフト"}, {936, L"中文编译"}, {65001, L"中文编译"}}) {
        const auto relative = fs::path(sample.second) / L"foreign.fx";
        const auto localForeign = project.parent_path() / relative;
        const auto legacyForeign = root / relative;
        Write(localForeign, "foreign-project");
        Check(!fs::exists(legacyForeign), "foreign compiler fixture exists only inside the project directory");
        std::string assignment, encoded;
        Check(text_encoding::EncodeExact(relative.c_str(), sample.first, assignment) &&
            text_encoding::EncodeExact(legacyForeign.c_str(), sample.first, encoded),
            "encode foreign EMM and compiler paths in the same source code page");
        Write(emm, "[Effect]\nPmd1=" + assignment + "\n");
        PrepareEffectProjectPaths(project.c_str());
        std::array<wchar_t, 32768> converted{};
        SetLastError(5533);
        Check(DecodeEffectPath(CP_ACP, 0, encoded.c_str(), -1, converted.data(), int(converted.size())) > 0 &&
            GetLastError() == 5533 && fs::path(converted.data()) == legacyForeign,
            "project-only foreign assignment repairs code page without changing the generic filename");
        SetLastError(5533);
        Check(TraceEffectFile(nullptr, converted.data(), nullptr, nullptr, 0, nullptr, nullptr, nullptr) == S_OK &&
            GetLastError() == 5544 && fs::path(compilerPath) == localForeign && fs::path(tracedPath) == localForeign &&
            std::string(compiledBytes, compiledLength) == "foreign-project",
            "generic decode and read-only compilation compose for a project-only foreign path");
    }
    Write(emm, "[Effect]\nPmd1=effects/compile.fx\n"); PrepareEffectProjectPaths(project.c_str());
    failAllocation = true; SetLastError(5533);
    const auto allocationFallback = TraceEffectFile(nullptr, legacy.c_str(), nullptr, nullptr, 0, nullptr, nullptr, nullptr);
    failAllocation = false;
    Check(allocationFallback == S_OK && GetLastError() == 5544 && fs::path(compilerPath) == legacy &&
        fs::path(tracedPath) == legacy && std::string(compiledBytes, compiledLength) == "compile-exe",
        "failed path preparation keeps the original compiler input HRESULT and last error");
    originalEffectFile.store(nullptr); PrepareEffectProjectPaths(nullptr);
}
// GetFullPathNameA is a native ANSI API whose Win32 edge contract must survive
// the compatibility entry. These helpers observe the whole output buffer with
// guards, the return value, LastError and the lpFilePart position. The expected
// identity comes from the real files and the actual EMM fixture below, never
// from the wrapper's own result.
constexpr DWORD kFullPathIncomingError = 0x2710;
constexpr std::size_t kFullPathGuardBytes = 16;
constexpr char kFullPathSentinel = '\x5A';
struct FullPathCase { DWORD capacity; bool nullBuffer; };
struct FullPathObservation {
    std::vector<char> storage;
    DWORD returned = 0;
    DWORD error = 0;
    bool partRequested = false;
    bool partNull = false;
    bool partInside = false;
    std::size_t partOffset = 0;
};
using FullPathApi = DWORD(WINAPI*)(LPCSTR, DWORD, LPSTR, LPSTR*);
DWORD WINAPI ThirdPartyFullPathNameA(LPCSTR, DWORD, LPSTR, LPSTR*) {
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED); return 0;
}
FullPathObservation ObserveFullPath(FullPathApi api, const char* input, DWORD capacity,
                                    bool nullBuffer, bool requestPart,
                                    bool allocationFault = false) {
    FullPathObservation observed;
    const std::size_t bufferBytes = nullBuffer ? 0 : static_cast<std::size_t>(capacity);
    observed.storage.assign(kFullPathGuardBytes + bufferBytes + kFullPathGuardBytes,
                            kFullPathSentinel);
    LPSTR buffer = nullBuffer ? nullptr : observed.storage.data() + kFullPathGuardBytes;
    LPSTR part = nullptr;
    observed.partRequested = requestPart;
    SetLastError(kFullPathIncomingError);
    if (allocationFault) failAllocation = true;
    observed.returned = api(input, capacity, buffer, requestPart ? &part : nullptr);
    if (allocationFault) failAllocation = false;
    observed.error = GetLastError();
    observed.partNull = part == nullptr;
    if (part) {
        const ULONG_PTR base = reinterpret_cast<ULONG_PTR>(buffer);
        const ULONG_PTR value = reinterpret_cast<ULONG_PTR>(part);
        if (buffer && value >= base && value - base <= bufferBytes) {
            observed.partInside = true;
            observed.partOffset = static_cast<std::size_t>(value - base);
        }
    }
    return observed;
}
std::string FullPathText(FullPathApi api, const char* input) {
    std::vector<char> buffer(32768, kFullPathSentinel);
    SetLastError(kFullPathIncomingError);
    const DWORD returned = api(input, static_cast<DWORD>(buffer.size()), buffer.data(), nullptr);
    std::size_t length = 0;
    while (length < buffer.size() && buffer[length] != '\0') ++length;
    if (!returned || length == buffer.size()) return {};
    return std::string(buffer.data(), length);
}
bool SameFullPathText(const std::string& ansi, const fs::path& expected) {
    std::wstring decoded;
    return text_encoding::Decode(ansi.c_str(), GetACP(), decoded) &&
        _wcsicmp(fs::path(decoded).lexically_normal().c_str(),
                 expected.lexically_normal().c_str()) == 0;
}
void CheckFullPathContract(const char* label, const char* input, const char* expectedSource,
                           bool allocationFault = false) {
    SetLastError(kFullPathIncomingError);
    const DWORD required = ::GetFullPathNameA(expectedSource, 0, nullptr, nullptr);
    std::array<FullPathCase, 5> probes{};
    std::size_t count = 0;
    probes[count++] = {0, true};
    probes[count++] = {1, false};
    if (required > 1) probes[count++] = {required - 1, false};
    if (required) probes[count++] = {required, false};
    probes[count++] = {required + 32, false};
    for (std::size_t index = 0; index < count; ++index) {
        const FullPathCase& probe = probes[index];
        const FullPathObservation expected = ObserveFullPath(&::GetFullPathNameA, expectedSource,
            probe.capacity, probe.nullBuffer, !probe.nullBuffer);
        const FullPathObservation actual = ObserveFullPath(&EffectFullPathNameA, input,
            probe.capacity, probe.nullBuffer, !probe.nullBuffer, allocationFault);
        char message[256];
        std::snprintf(message, sizeof(message),
            "GetFullPathNameA contract [%s] capacity=%lu%s preserves the native return length",
            label, static_cast<unsigned long>(probe.capacity),
            probe.nullBuffer ? " null buffer" : "");
        Check(actual.returned == expected.returned, message);
        std::snprintf(message, sizeof(message),
            "GetFullPathNameA contract [%s] capacity=%lu%s preserves the native LastError",
            label, static_cast<unsigned long>(probe.capacity),
            probe.nullBuffer ? " null buffer" : "");
        Check(actual.error == expected.error, message);
        std::snprintf(message, sizeof(message),
            "GetFullPathNameA contract [%s] capacity=%lu%s preserves the native lpFilePart position",
            label, static_cast<unsigned long>(probe.capacity),
            probe.nullBuffer ? " null buffer" : "");
        Check(actual.partRequested == expected.partRequested && actual.partNull == expected.partNull &&
            actual.partInside == expected.partInside && actual.partOffset == expected.partOffset, message);
        std::snprintf(message, sizeof(message),
            "GetFullPathNameA contract [%s] capacity=%lu%s preserves the whole output buffer",
            label, static_cast<unsigned long>(probe.capacity),
            probe.nullBuffer ? " null buffer" : "");
        Check(actual.storage == expected.storage, message);
    }
}
// The mapped identity is defined by the real project/EXE files and the real EMM
// assignment. Native GetFullPathNameA is the only reference for buffer sizing,
// output text, LastError and lpFilePart.
void FullPathNameCompatibility(const fs::path& root) {
    const auto savedCwd = fs::current_path();
    PrepareEffectProjectPaths(nullptr);
    const auto fixture = root / (L"fullpath-fixture-" + std::to_wstring(GetCurrentProcessId()));
    const auto projectDirectory = fixture / L"project";
    const auto project = projectDirectory / L"scene.pmm";
    auto emm = project; emm.replace_extension(L".emm");
    const auto otherDirectory = fixture / L"other";
    const fs::path relative = fs::path(L"effects") / L"name.fx";
    const auto legacy = root / relative;
    const auto local = projectDirectory / relative;
    const auto otherLegacy = otherDirectory / relative;
    const auto goneRelative = fs::path(L"effects") / L"gone.fx";
    const auto legacyMissing = root / goneRelative;
    const auto directoryRelative = fs::path(L"effects") / L"namdir.fx";
    const auto localDirectory = projectDirectory / directoryRelative;
    const auto legacyDirectory = root / directoryRelative;
    Write(legacy, "exe-name"); Write(local, "project-name"); Write(otherLegacy, "other-name");
    Write(legacyMissing, "exe-gone"); Write(legacyDirectory, "exe-namdir");
    fs::create_directories(localDirectory);
    Write(emm, "[Effect]\nPmd1=effects\\name.fx\nPmd2=effects\\gone.fx\nPmd3=effects\\namdir.fx\n");
    Check(fs::exists(legacy) && fs::exists(local) && Bytes(legacy) == "exe-name" &&
        Bytes(local) == "project-name",
        "same-named project and EXE effects both exist with distinct bytes");
    const std::string legacyBytes = NativeBytes(legacy);
    const std::string localBytes = NativeBytes(local);
    const std::string otherBytes = NativeBytes(otherLegacy);
    const std::string legacyMissingBytes = NativeBytes(legacyMissing);
    const std::string legacyDirectoryBytes = NativeBytes(legacyDirectory);
    const std::string relativeInput = "effects\\name.fx";
    CheckFullPathContract("no mapping", legacyBytes.c_str(), legacyBytes.c_str());
    fs::current_path(root);
    const std::string legacyExpanded = FullPathText(&::GetFullPathNameA, relativeInput.c_str());
    Check(SameFullPathText(legacyExpanded, legacy),
        "native expansion of the legacy relative spelling names the EXE fixture");
    CheckFullPathContract("no mapping relative", relativeInput.c_str(), relativeInput.c_str());
    PrepareEffectProjectPaths(project.c_str());
    Check(Read(legacyExpanded.c_str()) == "project-name",
        "the real EMM mapping reads the project effect instead of the EXE effect");
    const std::string mappedByNative = FullPathText(&::GetFullPathNameA, localBytes.c_str());
    const std::string mappedByWrapper = FullPathText(&EffectFullPathNameA, legacyExpanded.c_str());
    Check(!mappedByNative.empty() && mappedByWrapper == mappedByNative,
        "mapped legacy absolute path returns the native project full path");
    Check(SameFullPathText(mappedByWrapper, local) && !SameFullPathText(mappedByWrapper, legacy),
        "mapped legacy absolute path names the project effect, not the same-named EXE effect");
    CheckFullPathContract("mapped absolute", legacyExpanded.c_str(), localBytes.c_str());
    CheckFullPathContract("mapped relative", relativeInput.c_str(), localBytes.c_str());
    fs::current_path(otherDirectory);
    const std::string otherExpanded = FullPathText(&::GetFullPathNameA, relativeInput.c_str());
    Check(SameFullPathText(otherExpanded, otherLegacy),
        "the other cwd natively expands the same relative spelling to its own effect");
    const std::string otherNative = FullPathText(&::GetFullPathNameA, relativeInput.c_str());
    const std::string otherWrapper = FullPathText(&EffectFullPathNameA, relativeInput.c_str());
    Check(otherWrapper == otherNative && SameFullPathText(otherWrapper, otherLegacy) &&
        !SameFullPathText(otherWrapper, local),
        "another cwd keeps its own native expansion instead of guessing the EXE effect");
    CheckFullPathContract("other cwd relative", relativeInput.c_str(), relativeInput.c_str());
    CheckFullPathContract("absolute non-alias", otherBytes.c_str(), otherBytes.c_str());
    CheckFullPathContract("missing mapped local", legacyMissingBytes.c_str(), legacyMissingBytes.c_str());
    CheckFullPathContract("directory mapped local", legacyDirectoryBytes.c_str(), legacyDirectoryBytes.c_str());
    const std::string unrelatedBytes = NativeBytes(fixture / L"unrelated.fx");
    CheckFullPathContract("unrelated absolute", unrelatedBytes.c_str(), unrelatedBytes.c_str());
    CheckFullPathContract("empty input", "", "");
    CheckFullPathContract("allocation fallback", legacyExpanded.c_str(), legacyExpanded.c_str(), true);
    Check(!failAllocation, "allocation fault injection is cleared before assertions");
    PrepareEffectProjectPaths(nullptr);
    const std::string clearedNative = FullPathText(&::GetFullPathNameA, legacyExpanded.c_str());
    const std::string clearedWrapper = FullPathText(&EffectFullPathNameA, legacyExpanded.c_str());
    Check(clearedWrapper == clearedNative && SameFullPathText(clearedWrapper, legacy),
        "cleared EMM mapping stops redirecting the former legacy path");
    CheckFullPathContract("cleared mapping", legacyExpanded.c_str(), legacyExpanded.c_str());
    fs::current_path(savedCwd);
    PrepareEffectProjectPaths(nullptr);
}
// Targets the active ACP cannot spell are persisted as strict UTF-8 bytes. That
// branch has its own byte contract, so its expected text comes from the real
// fixture path through the strict encoder, never from an ANSI expansion of the
// wrapper's own result. The guarded probes observe the returned byte count, the
// terminator, both canary regions, lpFilePart and LastError independently.
std::wstring NormalizedWidePath(const fs::path& path) {
    std::vector<wchar_t> buffer(32768);
    const DWORD length = ::GetFullPathNameW(path.c_str(), static_cast<DWORD>(buffer.size()),
                                            buffer.data(), nullptr);
    Check(length > 0 && length < static_cast<DWORD>(buffer.size()),
        "native wide normalization resolves an owned fixture path");
    return std::wstring(buffer.data(), length);
}
bool StrictUtf8Path(const fs::path& path, std::wstring& normalized, std::string& bytes) {
    normalized = NormalizedWidePath(path);
    return text_encoding::EncodeExact(normalized.c_str(), CP_UTF8, bytes);
}
struct Utf8FullPathCase { DWORD capacity; bool nullBuffer; };
struct Utf8FullPathObservation {
    std::vector<char> storage;
    DWORD returned = 0;
    DWORD error = 0;
    bool partUnchanged = false;
    bool partInside = false;
    std::size_t partOffset = 0;
};
Utf8FullPathObservation ObserveUtf8FullPath(const char* input, DWORD capacity,
                                            bool nullBuffer, bool requestPart) {
    static char partSentinel = '\x7A';
    Utf8FullPathObservation observed;
    const std::size_t bufferBytes = nullBuffer ? 0 : static_cast<std::size_t>(capacity);
    observed.storage.assign(kFullPathGuardBytes + bufferBytes + kFullPathGuardBytes,
                            kFullPathSentinel);
    LPSTR buffer = nullBuffer ? nullptr : observed.storage.data() + kFullPathGuardBytes;
    LPSTR part = &partSentinel;
    SetLastError(kFullPathIncomingError);
    observed.returned = EffectFullPathNameA(input, capacity, buffer,
                                            requestPart ? &part : nullptr);
    observed.error = GetLastError();
    observed.partUnchanged = part == &partSentinel;
    if (buffer && !observed.partUnchanged) {
        const ULONG_PTR base = reinterpret_cast<ULONG_PTR>(buffer);
        const ULONG_PTR value = reinterpret_cast<ULONG_PTR>(part);
        if (value >= base && value - base <= bufferBytes) {
            observed.partInside = true;
            observed.partOffset = static_cast<std::size_t>(value - base);
        }
    }
    return observed;
}
void CheckUtf8FullPathContract(const char* label, const char* input, const fs::path& target) {
    std::wstring targetWide;
    std::string expected;
    Check(StrictUtf8Path(target, targetWide, expected),
        "the real fixture target has an exact strict UTF-8 reference");
    std::string acp;
    if (text_encoding::EncodeExact(targetWide.c_str(), GetACP(), acp)) {
        std::printf("NOTE GetFullPathNameA UTF-8 contract [%s]: ACP %u can spell the target; "
                    "the persisted UTF-8 branch is not constructible on this host.\n",
                    label, static_cast<unsigned>(GetACP()));
        return;
    }
    const DWORD required = static_cast<DWORD>(expected.size() + 1);
    std::size_t expectedPart = 0;
    for (std::size_t index = expected.size(); index > 0; --index) {
        if (expected[index - 1] == '\\' || expected[index - 1] == '/') {
            expectedPart = index;
            break;
        }
    }
    std::array<Utf8FullPathCase, 6> probes{};
    std::size_t count = 0;
    probes[count++] = {0, true};
    probes[count++] = {0, false};
    probes[count++] = {1, false};
    if (required > 1) probes[count++] = {required - 1, false};
    probes[count++] = {required, false};
    probes[count++] = {required + 32, false};
    for (const bool requestPart : {false, true}) {
        for (std::size_t index = 0; index < count; ++index) {
            const Utf8FullPathCase& probe = probes[index];
            const std::size_t bufferBytes = probe.nullBuffer
                ? 0 : static_cast<std::size_t>(probe.capacity);
            std::vector<char> expectedStorage(
                kFullPathGuardBytes + bufferBytes + kFullPathGuardBytes, kFullPathSentinel);
            const bool writes = !probe.nullBuffer && probe.capacity >= required;
            if (writes) {
                std::memcpy(expectedStorage.data() + kFullPathGuardBytes, expected.data(),
                            expected.size());
                expectedStorage[kFullPathGuardBytes + expected.size()] = '\0';
            }
            const Utf8FullPathObservation actual = ObserveUtf8FullPath(
                input, probe.capacity, probe.nullBuffer, requestPart);
            char message[320];
            std::snprintf(message, sizeof(message),
                "UTF-8 full path contract [%s] capacity=%lu%s part=%s preserves the byte return length",
                label, static_cast<unsigned long>(probe.capacity),
                probe.nullBuffer ? " null buffer" : "", requestPart ? "yes" : "no");
            Check(actual.returned == (writes ? static_cast<DWORD>(expected.size()) : required),
                message);
            std::snprintf(message, sizeof(message),
                "UTF-8 full path contract [%s] capacity=%lu%s part=%s keeps the LastError sentinel",
                label, static_cast<unsigned long>(probe.capacity),
                probe.nullBuffer ? " null buffer" : "", requestPart ? "yes" : "no");
            Check(actual.error == kFullPathIncomingError, message);
            std::snprintf(message, sizeof(message),
                "UTF-8 full path contract [%s] capacity=%lu%s part=%s keeps the whole guarded buffer",
                label, static_cast<unsigned long>(probe.capacity),
                probe.nullBuffer ? " null buffer" : "", requestPart ? "yes" : "no");
            Check(actual.storage == expectedStorage, message);
            if (!writes) {
                if (requestPart) {
                    std::snprintf(message, sizeof(message),
                        "UTF-8 full path contract [%s] capacity=%lu%s part=%s leaves lpFilePart unchanged",
                        label, static_cast<unsigned long>(probe.capacity),
                        probe.nullBuffer ? " null buffer" : "", requestPart ? "yes" : "no");
                    Check(actual.partUnchanged, message);
                }
                continue;
            }
            if (requestPart) {
                std::snprintf(message, sizeof(message),
                    "UTF-8 full path contract [%s] capacity=%lu%s part=%s writes the exact byte offset",
                    label, static_cast<unsigned long>(probe.capacity),
                    probe.nullBuffer ? " null buffer" : "", requestPart ? "yes" : "no");
                Check(!actual.partUnchanged && actual.partInside &&
                    actual.partOffset == expectedPart, message);
            }
        }
    }
}
// A mapped project target the active ACP cannot name is persisted as its real
// UTF-8 absolute path. Native expansion of the legacy input names the
// same-named EXE file instead, so that ANSI spelling is not a valid reference
// for the result. If every probe character is representable the branch is not
// constructible and the fact is recorded instead of fabricating bad bytes.
void FullPathNameLosslessEncoding(const fs::path& root) {
    const wchar_t* const candidates[] = {L"\U0001F600", L"\u4E2D", L"\u0416"};
    const wchar_t* unencodable = nullptr;
    for (const wchar_t* candidate : candidates) {
        std::string encoded;
        if (!text_encoding::EncodeExact(candidate, GetACP(), encoded)) {
            unencodable = candidate; break;
        }
    }
    if (!unencodable) {
        std::printf("NOTE GetFullPathNameA: ACP %u losslessly encodes every probe character; "
                    "the persisted UTF-8 local fallback cannot be constructed on this host.\n",
                    static_cast<unsigned>(GetACP()));
        return;
    }
    const auto projectDirectory = root /
        (std::wstring(L"fullpath-acp-") + std::to_wstring(GetCurrentProcessId())) /
        std::wstring(unencodable);
    const auto project = projectDirectory / L"scene.pmm";
    auto emm = project; emm.replace_extension(L".emm");
    const fs::path relative = fs::path(L"effects") / L"name.fx";
    const auto legacy = root / relative;
    const auto local = projectDirectory / relative;
    Write(legacy, "acp-exe");
    Write(local, "acp-project");
    Write(emm, "[Effect]\nPmd1=effects\\name.fx\n");
    PrepareEffectProjectPaths(project.c_str());
    const std::string legacyBytes = NativeBytes(legacy);
    std::string encoded;
    Check(!text_encoding::EncodeExact(local.c_str(), GetACP(), encoded),
        "the mapped project path has no lossless ACP spelling");
    const std::string legacyContent = Read(legacyBytes.c_str());
    Check(legacyContent == "acp-project" && legacyContent != Bytes(legacy) &&
        Bytes(legacy) == "acp-exe" && Bytes(local) == "acp-project",
        "the real EMM mapping reads the project effect, not the same-named EXE effect");
    const std::wstring localWide = NormalizedWidePath(local);
    std::string expectedUtf8;
    Check(text_encoding::EncodeExact(localWide.c_str(), CP_UTF8, expectedUtf8),
        "the real mapped target has an exact UTF-8 reference");
    const std::string nativeText = FullPathText(&::GetFullPathNameA, legacyBytes.c_str());
    const std::string wrapperText = FullPathText(&EffectFullPathNameA, legacyBytes.c_str());
    Check(!nativeText.empty() && wrapperText != nativeText,
        "an unencodable project target is not reported as the native legacy spelling");
    const std::wstring legacyWide = NormalizedWidePath(legacy);
    std::wstring decodedWrapper;
    Check(wrapperText == expectedUtf8 &&
        text_encoding::Decode(wrapperText.c_str(), CP_UTF8, decodedWrapper) &&
        _wcsicmp(decodedWrapper.c_str(), localWide.c_str()) == 0 &&
        _wcsicmp(decodedWrapper.c_str(), legacyWide.c_str()) != 0,
        "the result strictly decodes as UTF-8 to the actual project target");
    HANDLE opened = CreateFileW(decodedWrapper.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(opened != INVALID_HANDLE_VALUE, "the strict UTF-8 result opens the real project file");
    std::array<char, 64> actualBytes{}; DWORD actualRead = 0;
    Check(ReadFile(opened, actualBytes.data(), DWORD(actualBytes.size()), &actualRead, nullptr) != FALSE,
        "read the file named by the strict UTF-8 result");
    CloseHandle(opened);
    Check(std::string(actualBytes.data(), actualRead) == "acp-project" &&
        Bytes(legacy) == "acp-exe",
        "the strict UTF-8 result does not designate the same-named EXE file");
    CheckUtf8FullPathContract("unencodable local", legacyBytes.c_str(), local);
    PrepareEffectProjectPaths(nullptr);
}
// A relative EMM assignment can carry names the active ACP cannot spell. The
// original bytes must be decoded before any ANSI expansion; otherwise the
// stored UTF-8 bytes are replaced and the assignment identity is lost.
void FullPathNameUtf8SourceAndRecovery(const fs::path& root) {
    const auto savedCwd = fs::current_path();
    PrepareEffectProjectPaths(nullptr);
    const std::wstring name = L"\U0001F9CA\U00020000\U000010FF.fx";
    const fs::path relative = fs::path(L"effects") / name;
    std::string acpRelative;
    if (text_encoding::EncodeExact(relative.c_str(), GetACP(), acpRelative)) {
        std::printf("NOTE GetFullPathNameA UTF-8 source: ACP %u can encode the probe names; "
                    "the ANSI-extension regression cannot be constructed on this host.\n",
                    static_cast<unsigned>(GetACP()));
        return;
    }
    const auto fixture = root / (L"fullpath-utf8-source-" + std::to_wstring(GetCurrentProcessId()));
    const auto projectDirectory = fixture / L"project";
    const auto project = projectDirectory / L"scene.pmm";
    auto emm = project; emm.replace_extension(L".emm");
    const auto local = projectDirectory / relative;
    const auto legacy = root / relative;
    Write(local, "nonacp-project");
    Write(legacy, "nonacp-exe");
    std::string encodedRelative;
    Check(text_encoding::EncodeExact(relative.c_str(), CP_UTF8, encodedRelative),
        "encode the non-ACP relative assignment as strict UTF-8");
    // Do not assume every probe character makes the ACP reject these bytes:
    // U+1F9CA and U+20000 still decode as different ACP text on this host,
    // while the U+10FF spelling is the one the native decoder rejects. Record
    // the actual per-character outcome instead of encoding a guess as a fact.
    const wchar_t* const probes[] = {L"\U0001F9CA", L"\U00020000", L"\U000010FF"};
    const unsigned long probePoints[] = {0x1F9CAul, 0x20000ul, 0x10FFul};
    for (std::size_t index = 0; index < 3; ++index) {
        std::string probeBytes;
        Check(text_encoding::EncodeExact(probes[index], CP_UTF8, probeBytes),
            "encode a probe character as strict UTF-8");
        std::wstring reading;
        const bool readable = text_encoding::Decode(probeBytes.c_str(), GetACP(), reading);
        Check(!readable || _wcsicmp(reading.c_str(), probes[index]) != 0,
            "the ACP reading of a probe can never reproduce the real character");
        std::printf("NOTE GetFullPathNameA UTF-8 source: U+%04lX UTF-8 bytes under ACP %u are %s.\n",
            probePoints[index], static_cast<unsigned>(GetACP()),
            readable ? "decoded to a different name" : "rejected");
    }
    if (GetACP() == 936) {
        std::wstring rejected;
        Check(!text_encoding::Decode(encodedRelative.c_str(), GetACP(), rejected),
            "the full UTF-8 assignment name is rejected by ACP936 at its U+10FF bytes");
    } else {
        std::printf("NOTE GetFullPathNameA UTF-8 source: ACP %u is not 936; the U+10FF "
                    "rejection precondition is recorded but not exercised.\n",
                    static_cast<unsigned>(GetACP()));
    }
    Write(emm, "[Effect]\nPmd1=" + encodedRelative + "\n");
    PrepareEffectProjectPaths(project.c_str());
    std::string legacyUtf8;
    Check(text_encoding::EncodeExact(legacy.c_str(), CP_UTF8, legacyUtf8),
        "encode the legacy module-relative expansion as strict UTF-8");
    const std::string mappedContent = Read(legacyUtf8.c_str());
    Check(mappedContent == "nonacp-project" && mappedContent != "nonacp-exe" &&
        Bytes(legacy) == "nonacp-exe" && Bytes(local) == "nonacp-project",
        "the UTF-8 assignment source resolves the non-ACP project effect, not the EXE effect");
    std::wstring localWide;
    std::string expectedUtf8;
    Check(StrictUtf8Path(local, localWide, expectedUtf8),
        "the non-ACP project target has an exact UTF-8 reference");
    const std::wstring legacyWide = NormalizedWidePath(legacy);
    const std::string nativeText = FullPathText(&::GetFullPathNameA, legacyUtf8.c_str());
    const std::string wrapperText = FullPathText(&EffectFullPathNameA, legacyUtf8.c_str());
    std::wstring decodedWrapper;
    Check(wrapperText == expectedUtf8 &&
        text_encoding::Decode(wrapperText.c_str(), CP_UTF8, decodedWrapper) &&
        _wcsicmp(decodedWrapper.c_str(), localWide.c_str()) == 0 &&
        _wcsicmp(decodedWrapper.c_str(), legacyWide.c_str()) != 0 &&
        !SameFullPathText(nativeText, local),
        "non-ACP assignment names are decoded first and returned as the real UTF-8 path");
    CheckUtf8FullPathContract("non-acp assignment source", legacyUtf8.c_str(), local);
    // A restarted process has no assignment. Its persisted UTF-8 absolute path
    // must still open the same file, even when the process directory moved.
    const auto unrelated = fixture / L"unrelated-cwd";
    fs::create_directories(unrelated);
    fs::current_path(unrelated);
    PrepareEffectProjectPaths(nullptr);
    const std::string recovered = FullPathText(&EffectFullPathNameA, wrapperText.c_str());
    Check(!recovered.empty() && recovered == wrapperText,
        "a persisted UTF-8 absolute path survives removal of the EMM assignment");
    const std::string recoveredContent = Read(recovered.c_str());
    Check(recoveredContent == "nonacp-project" && recoveredContent != Bytes(legacy),
        "the recovered UTF-8 path reads the same project file without any mapping");
    CheckUtf8FullPathContract("persisted utf8 recovery", recovered.c_str(), local);
    // A relative UTF-8 source must normalize against the real process directory
    // rather than an inferred former EXE directory.
    const auto cwdRoot = fixture / L"cwd";
    const fs::path cwdRelative = fs::path(L"child") / L"\U0001F600-cwd.fx";
    const auto cwdFile = cwdRoot / cwdRelative;
    const auto exeGuess = root / cwdRelative;
    Write(cwdFile, "cwd-file");
    Write(exeGuess, "exe-guess");
    fs::current_path(cwdRoot);
    std::string cwdInput;
    Check(text_encoding::EncodeExact(cwdRelative.c_str(), CP_UTF8, cwdInput),
        "encode the relative UTF-8 source against the process directory");
    const std::string cwdWrapper = FullPathText(&EffectFullPathNameA, cwdInput.c_str());
    const std::wstring cwdFileWide = NormalizedWidePath(cwdFile);
    const std::wstring exeGuessWide = NormalizedWidePath(exeGuess);
    std::wstring cwdDecoded;
    Check(text_encoding::Decode(cwdWrapper.c_str(), CP_UTF8, cwdDecoded) &&
        _wcsicmp(cwdDecoded.c_str(), cwdFileWide.c_str()) == 0 &&
        _wcsicmp(cwdDecoded.c_str(), exeGuessWide.c_str()) != 0,
        "relative UTF-8 input normalizes against the real cwd, not the old EXE directory");
    Check(Read(cwdInput.c_str()) == "cwd-file" && Bytes(exeGuess) == "exe-guess",
        "cwd-relative resolution keeps the EXE-directory namesake untouched");
    CheckUtf8FullPathContract("relative utf8 cwd", cwdInput.c_str(), cwdFile);
    fs::current_path(savedCwd);
    PrepareEffectProjectPaths(nullptr);
}
// With no assignment, a strict UTF-8 spelling may only change the result when
// it names an existing regular file. Missing, directory, invalid and
// allocation-failure inputs keep the exact native ANSI behavior.
void FullPathNameDirectUtf8(const fs::path& root) {
    PrepareEffectProjectPaths(nullptr);
    const auto fixture = root / (L"fullpath-direct-" + std::to_wstring(GetCurrentProcessId()));
    const auto file = fixture / L"\U0001F600-direct.fx";
    Write(file, "direct-utf8");
    std::string fileBytes;
    Check(text_encoding::EncodeExact(file.c_str(), CP_UTF8, fileBytes),
        "encode the unmapped UTF-8 fixture as strict UTF-8");
    std::string acpFile;
    if (text_encoding::EncodeExact(file.c_str(), GetACP(), acpFile)) {
        std::printf("NOTE GetFullPathNameA direct UTF-8: ACP %u can spell the probe file; "
                    "the unmapped strict UTF-8 branch is not constructible on this host.\n",
                    static_cast<unsigned>(GetACP()));
    } else {
        Check(Read(fileBytes.c_str()) == "direct-utf8",
            "an unmapped strict UTF-8 spelling opens its existing regular file");
        std::wstring fileWide;
        std::string expectedUtf8;
        Check(StrictUtf8Path(file, fileWide, expectedUtf8),
            "the unmapped UTF-8 fixture has an exact UTF-8 reference");
        const std::string wrapperText = FullPathText(&EffectFullPathNameA, fileBytes.c_str());
        std::wstring decoded;
        Check(wrapperText == expectedUtf8 &&
            text_encoding::Decode(wrapperText.c_str(), CP_UTF8, decoded) &&
            _wcsicmp(decoded.c_str(), fileWide.c_str()) == 0,
            "an existing regular UTF-8 file keeps its real UTF-8 absolute path");
        CheckUtf8FullPathContract("unmapped utf8 file", fileBytes.c_str(), file);
    }
    const auto missing = fixture / L"\U0001F600-missing.fx";
    std::string missingBytes;
    Check(text_encoding::EncodeExact(missing.c_str(), CP_UTF8, missingBytes),
        "encode the unmapped UTF-8 missing fixture");
    Check(!fs::exists(missing), "the unmapped UTF-8 missing fixture stays absent");
    CheckFullPathContract("unmapped utf8 missing", missingBytes.c_str(), missingBytes.c_str());
    const auto directory = fixture / L"\U0001F600-directory.fx";
    fs::create_directories(directory);
    std::string directoryBytes;
    Check(text_encoding::EncodeExact(directory.c_str(), CP_UTF8, directoryBytes),
        "encode the unmapped UTF-8 directory fixture");
    CheckFullPathContract("unmapped utf8 directory", directoryBytes.c_str(), directoryBytes.c_str());
    std::string invalid;
    Check(text_encoding::EncodeExact(fixture.c_str(), CP_UTF8, invalid),
        "encode the invalid UTF-8 fixture prefix");
    invalid += "\\invalid-";
    invalid.push_back(static_cast<char>(0xF0));
    invalid += ".fx";
    std::wstring invalidDecoded;
    Check(!text_encoding::Decode(invalid.c_str(), CP_UTF8, invalidDecoded),
        "the invalid UTF-8 fixture input is really invalid");
    CheckFullPathContract("unmapped invalid utf8", invalid.c_str(), invalid.c_str());
    CheckFullPathContract("invalid null input", nullptr, nullptr);
    CheckFullPathContract("unmapped utf8 allocation fallback", fileBytes.c_str(),
        fileBytes.c_str(), true);
    Check(!failAllocation, "direct UTF-8 allocation fault injection is cleared");
    PrepareEffectProjectPaths(nullptr);
}
// The UTF-8 fallback must never claim bytes that already name an existing file
// under the active ACP. When the same bytes are valid in both encodings, the
// native ACP file wins even though another UTF-8 file has the same bytes.
void FullPathNameAcpSourcePriority(const fs::path& root) {
    PrepareEffectProjectPaths(nullptr);
    const std::string shared = "\xC3\xA9";
    std::wstring utf8Name, acpName;
    if (!text_encoding::Decode(shared.c_str(), CP_UTF8, utf8Name) ||
        !text_encoding::Decode(shared.c_str(), GetACP(), acpName) ||
        _wcsicmp(utf8Name.c_str(), acpName.c_str()) == 0) {
        std::printf("NOTE GetFullPathNameA ACP priority: ACP %u does not split the probe bytes "
                    "into two different names; the fixture cannot be constructed.\n",
                    static_cast<unsigned>(GetACP()));
        return;
    }
    const auto fileName = [](const std::wstring& value) {
        if (value.empty()) return false;
        for (const wchar_t character : value)
            if (character < 0x20 || character == L'\\' || character == L'/' ||
                character == L':' || character == L'*' || character == L'?' ||
                character == L'"' || character == L'<' || character == L'>' ||
                character == L'|')
                return false;
        return true;
    };
    std::string rootAcp, rootUtf8;
    if (!fileName(utf8Name) || !fileName(acpName) ||
        !text_encoding::EncodeExact(root.c_str(), GetACP(), rootAcp) ||
        !text_encoding::EncodeExact(root.c_str(), CP_UTF8, rootUtf8) ||
        rootAcp != rootUtf8) {
        std::printf("NOTE GetFullPathNameA ACP priority: ACP %u cannot build the two-file "
                    "fixture under this executable directory; the fact is recorded here.\n",
                    static_cast<unsigned>(GetACP()));
        return;
    }
    const auto fixture = root / (L"fullpath-acp-priority-" + std::to_wstring(GetCurrentProcessId()));
    const auto acpPath = fixture / (acpName + L".fx");
    const auto utf8Path = fixture / (utf8Name + L".fx");
    if (_wcsicmp(acpPath.c_str(), utf8Path.c_str()) == 0) {
        std::printf("NOTE GetFullPathNameA ACP priority: ACP %u resolves both interpretations "
                    "to one spelling; the fixture cannot be constructed.\n",
                    static_cast<unsigned>(GetACP()));
        return;
    }
    Write(acpPath, "acp-wins");
    Write(utf8Path, "utf8-loses");
    const std::string directoryBytes = rootAcp + "\\fullpath-acp-priority-" +
        std::to_string(GetCurrentProcessId());
    const std::string input = directoryBytes + "\\" + shared + ".fx";
    std::wstring acpDecoded, utf8Decoded;
    Check(text_encoding::Decode(input.c_str(), GetACP(), acpDecoded) &&
        _wcsicmp(fs::path(acpDecoded).lexically_normal().c_str(),
                 acpPath.lexically_normal().c_str()) == 0,
        "the shared bytes name the ACP fixture file");
    Check(text_encoding::Decode(input.c_str(), CP_UTF8, utf8Decoded) &&
        _wcsicmp(fs::path(utf8Decoded).lexically_normal().c_str(),
                 utf8Path.lexically_normal().c_str()) == 0,
        "the same shared bytes name a different UTF-8 fixture file");
    Check(Bytes(acpPath) == "acp-wins" && Bytes(utf8Path) == "utf8-loses",
        "the two real same-byte fixture files stay distinct");
    std::printf("NOTE GetFullPathNameA ACP priority: ACP %u constructs two real files from "
                "the same bytes; the ACP file must win.\n",
                static_cast<unsigned>(GetACP()));
    CheckFullPathContract("acp priority", input.c_str(), input.c_str());
    const std::string nativeText = FullPathText(&::GetFullPathNameA, input.c_str());
    const std::string wrapperText = FullPathText(&EffectFullPathNameA, input.c_str());
    Check(wrapperText == nativeText && SameFullPathText(wrapperText, acpPath) &&
        !SameFullPathText(wrapperText, utf8Path),
        "an existing ACP file takes priority over a different UTF-8 namesake");
    Check(Read(input.c_str()) == "acp-wins" && Bytes(utf8Path) == "utf8-loses",
        "the compatibility open also keeps the native ACP file instead of the namesake");
    PrepareEffectProjectPaths(nullptr);
}

void JapaneseAssignmentPaths(const fs::path& root) {
    if (GetACP() != 932) {
        std::printf("NOTE Japanese assignment collision needs ACP=932 (current ACP=%u).\n", GetACP());
        return;
    }
    const auto prefix = L"native-cp932-" + std::to_wstring(GetCurrentProcessId());
    const auto relative = fs::path(prefix) / L"\u52B9\u679C" / L"\u8868" / L"assigned.fx";
    const auto project = root / prefix / L"project" / L"scene.pmm";
    const auto emm = pmm_paths::Effect(project);
    const auto native = root / relative;
    const auto projectNative = project.parent_path() / relative;
    const auto source = NativeBytes(relative);
    Check(source.find("\x95\x5c") != std::string::npos,
        "Japanese folder contains a DBCS trail byte identical to a Windows separator");
    std::wstring foreignRelative;
    Check(text_encoding::Decode(source.c_str(), 936, foreignRelative) &&
        fs::path(foreignRelative) == fs::path(prefix) / L"\u5CA0\u58E5" / L"\u661E" / L"assigned.fx",
        "the same bytes name a different nested path in CP936");
    const auto projectForeign = project.parent_path() / fs::path(foreignRelative);
    const auto input = NativeBytes(native);
    Write(emm, "[Effect]\r\nPmd1 = " + source + "\r\n");
    Write(native, "native-japanese");
    Write(projectForeign, "foreign-project");
    PrepareEffectProjectPaths(project.c_str());

    const auto compareNativeConversion = [&](UINT codePage) {
        std::array<wchar_t, 32768> expected{}, actual{};
        SetLastError(6149);
        const int expectedSize = ::MultiByteToWideChar(codePage, 0, input.c_str(), -1,
            expected.data(), static_cast<int>(expected.size()));
        const DWORD expectedError = GetLastError();
        SetLastError(6149);
        const int actualSize = DecodeEffectPath(codePage, 0, input.c_str(), -1,
            actual.data(), static_cast<int>(actual.size()));
        Check(expectedSize > 0 && expectedSize == actualSize && GetLastError() == expectedError &&
            actual == expected, "valid native or explicitly encoded Japanese bytes are not reinterpreted");
    };
    compareNativeConversion(CP_ACP);
    Check(Read(input.c_str()) == "native-japanese",
        "native Japanese effect wins over an unrelated alternate-encoding EMM mapping");
    CheckFullPathContract("native Japanese assignment collision", input.c_str(), input.c_str());

    Write(projectNative, "native-project");
    Check(Read(input.c_str()) == "native-project",
        "same-encoding EMM keeps intentional project-relative precedence");
    const auto mapped = FullPathText(&EffectFullPathNameA, input.c_str());
    Check(SameFullPathText(mapped, projectNative),
        "full path keeps the native Japanese project effect when the assignment resolves");
    Check(fs::remove(projectNative) && fs::remove(native), "remove only owned Japanese fixture files");
    fs::create_directory(native);
    const DWORD attributes = EffectFileAttributes(input.c_str());
    Check(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY),
        "an existing Japanese directory cannot become an alternate-encoding regular file");
    CheckFullPathContract("native Japanese directory collision", input.c_str(), input.c_str());

    Check(fs::remove(native), "remove the owned native Japanese directory competitor");
    Check(Read(input.c_str()) == "foreign-project",
        "the confirmed CP936 project assignment remains a fallback when the native path is missing");
    std::array<wchar_t, 32768> converted{};
    Check(DecodeEffectPath(CP_ACP, 0, input.c_str(), -1, converted.data(), static_cast<int>(converted.size())) > 0 &&
        fs::path(converted.data()) == root / fs::path(foreignRelative),
        "implicit ACP still repairs a verified foreign assignment without substituting its project path");
    compareNativeConversion(932);
    compareNativeConversion(CP_THREAD_ACP);
    PrepareEffectProjectPaths(nullptr);

    // An EMM written in China can name the exact same shared characters with
    // different bytes. Japanese Windows may mis-segment those bytes too.
    const auto chineseWriterTarget = root / prefix / L"\u65E5\u672C" / L"\u8868" / L"shared.fx";
    const auto japaneseBytes = NativeBytes(chineseWriterTarget);
    std::string chineseBytes;
    Check(text_encoding::EncodeExact(chineseWriterTarget.c_str(), 936, chineseBytes) &&
        chineseBytes != japaneseBytes, "CP936 and CP932 spell the same Unicode effect path differently");
    Write(chineseWriterTarget, "same-unicode-chinese-writer");
    Check(GetFileAttributesA(chineseBytes.c_str()) == INVALID_FILE_ATTRIBUTES,
        "the CP936 bytes do not already name a native Japanese file");
    Check(Read(japaneseBytes.c_str()) == "same-unicode-chinese-writer" &&
          Read(chineseBytes.c_str()) == "same-unicode-chinese-writer",
        "both file spellings open the same nested Japanese effect");
    Check(SameFullPathText(FullPathText(&EffectFullPathNameA, chineseBytes.c_str()), chineseWriterTarget),
        "full path resolves original CP936 bytes before a lossy ANSI expansion");
    Check(DecodeEffectPath(CP_ACP, 0, chineseBytes.c_str(), -1, converted.data(),
        static_cast<int>(converted.size())) > 0 && fs::path(converted.data()) == chineseWriterTarget,
        "implicit conversion recovers the absolute CP936 filename on Japanese Windows");
}

struct ProjectionDirectoryFixture {
    enum class Fault { None, Zero, TooLarge, MissingNul, EmbeddedNul, ShortBuffer, BadAlloc, Exception };
    std::wstring parent = L"C:\\" + std::wstring(100, L'\u9577');
    std::wstring shortened = L"C:\\LONGPA~1";
    std::wstring longOriginal = parent, longShort = parent;
    unsigned calls = 0, shortCalls = 0, longCalls = 0, failStep = 0;
    Fault fault = Fault::None;
    bool wrongInput = false;
    DWORD Read(const std::wstring& value, wchar_t* output, DWORD capacity) {
        ++calls; SetLastError(7781);
        const auto count = static_cast<DWORD>(value.size());
        const auto active = calls == failStep ? fault : Fault::None;
        if (active == Fault::Zero) return 0;
        if (active == Fault::TooLarge) return 32769;
        if (active == Fault::BadAlloc) throw std::bad_alloc();
        if (active == Fault::Exception) throw 1;
        if (!output || !capacity) return count + 1;
        if (active == Fault::ShortBuffer || capacity <= count) return capacity;
        std::wmemcpy(output, value.c_str(), count + 1);
        if (active == Fault::MissingNul) output[count] = L'X';
        if (active == Fault::EmbeddedNul && count > 1) output[1] = L'\0';
        return count;
    }
    DWORD Short(const wchar_t* source, wchar_t* output, DWORD capacity) {
        ++shortCalls;
        if (parent != source) { wrongInput = true; return 0; }
        return Read(shortened, output, capacity);
    }
    DWORD Long(const wchar_t* source, wchar_t* output, DWORD capacity) {
        ++longCalls;
        if (shortened == source) return Read(longShort, output, capacity);
        if (parent == source) return Read(longOriginal, output, capacity);
        wrongInput = true; return 0;
    }
};

void ProjectFilenameEncoding() {
    namespace codec = legacy_path_encoding;
    const std::wstring leaf = L"\u539F\u59CB_\U00020BB7\U0001F642.pmx";
    const std::string oldBytes = "previous complete encoded path";
    const std::wstring oldSpelling = L"previous complete wide spelling";
    ProjectionDirectoryFixture fixture;
    const auto source = fixture.parent + L"\\" + leaf;
    const auto projected = fixture.shortened + L"\\" + leaf;
    std::string expected, sourceBytes;
    Check(codec::Encode(projected.c_str(), 4096, expected) && expected.size() < 256 &&
        codec::Encode(source.c_str(), 4096, sourceBytes) && sourceBytes.size() >= 256,
        "projection fixture exceeds legacy capacity only before shortening its parent");
    std::string bytes = oldBytes; std::wstring spelling = oldSpelling;
    DWORD failure = ERROR_INVALID_NAME;
    SetLastError(7782);
    Check(codec::detail::ProjectFilenameWithProvider(source.c_str(), 256, bytes, &spelling, fixture, &failure) &&
        bytes == expected && spelling == projected && GetLastError() == 7782 &&
        failure == ERROR_SUCCESS && fixture.calls == 6 && fixture.shortCalls == 2 && fixture.longCalls == 4 && !fixture.wrongInput,
        "projection verifies both parent expansions and preserves the complete Unicode leaf");
    Check(fs::path(spelling).filename().native() == leaf,
        "projection does not substitute an 8.3 basename or discard Unicode");
    for (const auto* extension : {L".fx", L".emd"}) {
        auto derived = fs::path(spelling); derived.replace_extension(extension);
        auto originalLeaf = fs::path(leaf); originalLeaf.replace_extension(extension);
        Check(derived.filename() == originalLeaf && derived.parent_path().native() == fixture.shortened,
            "derived effects and assignments retain the original model stem");
    }
    {
        ProjectionDirectoryFixture fit;
        const std::wstring original = L"C:\\small\\original.pmx";
        std::string direct; Check(codec::Encode(original.c_str(), 256, direct), "encode direct projection fixture");
        bytes = oldBytes; spelling = oldSpelling; SetLastError(7783);
        Check(codec::detail::ProjectFilenameWithProvider(original.c_str(), 256, bytes, &spelling, fit) &&
            bytes == direct && spelling == original && !fit.calls && GetLastError() == 7783,
            "an already fitting filename never queries or substitutes its parent");
        bytes = oldBytes; spelling = oldSpelling;
        Check(codec::ProjectFilename(original.c_str(), 256, bytes, &spelling) && bytes == direct && spelling == original,
            "the public projection entry retains an already fitting original path");
        bytes = oldBytes;
        Check(codec::ProjectFilename(original.c_str(), 256, bytes) && bytes == direct,
            "projection permits omitting its owned wide spelling output");
        bytes = oldBytes; spelling = oldSpelling; failure = ERROR_INVALID_NAME; SetLastError(7787);
        Check(codec::ProjectFilename(original.c_str(), 256, bytes, &spelling, &failure) &&
            bytes == direct && spelling == original && failure == ERROR_SUCCESS && GetLastError() == 7787,
            "public projection reports success independently from its two text outputs");
        bytes = oldBytes; spelling = oldSpelling; failure = ERROR_SUCCESS; SetLastError(7788);
        Check(!codec::ProjectFilename(nullptr, 256, bytes, &spelling, &failure) &&
            bytes == oldBytes && spelling == oldSpelling && failure == ERROR_INVALID_NAME && GetLastError() == 7788,
            "public projection reports invalid paths without changing text outputs or LastError");
        bytes = oldBytes; failure = ERROR_INVALID_NAME; SetLastError(7789);
        Check(codec::ProjectFilename(original.c_str(), 256, bytes, nullptr, &failure) &&
            bytes == direct && failure == ERROR_SUCCESS && GetLastError() == 7789,
            "public projection permits diagnostic status without requesting a wide spelling");
        bytes = oldBytes; spelling = oldSpelling; failure = ERROR_SUCCESS; SetLastError(7790);
        failAllocation = true;
        const bool memoryResult = codec::ProjectFilename(original.c_str(), 256, bytes, &spelling, &failure);
        failAllocation = false;
        Check(!memoryResult && bytes == oldBytes && spelling == oldSpelling &&
            failure == ERROR_NOT_ENOUGH_MEMORY && GetLastError() == 7790,
            "public projection distinguishes allocation failure while preserving text and LastError");
    }
    {
        ProjectionDirectoryFixture exact;
        bytes = oldBytes; spelling = oldSpelling;
        Check(codec::detail::ProjectFilenameWithProvider(source.c_str(), expected.size() + 1, bytes, &spelling, exact) &&
            bytes == expected && spelling == projected,
            "projected capacity includes exactly one terminating NUL");
        ProjectionDirectoryFixture shortBuffer;
        bytes = oldBytes; spelling = oldSpelling;
        Check(!codec::detail::ProjectFilenameWithProvider(source.c_str(), expected.size(), bytes, &spelling, shortBuffer) &&
            bytes == oldBytes && spelling == oldSpelling,
            "short projected capacity leaves both caller outputs untouched");
    }
    const auto rejects = [&](ProjectionDirectoryFixture& provider, const wchar_t* input, std::size_t capacity,
                             DWORD expectedFailure = ERROR_INVALID_NAME) {
        bytes = oldBytes; spelling = oldSpelling; failure = ERROR_SUCCESS; SetLastError(7784);
        const bool result = codec::detail::ProjectFilenameWithProvider(input, capacity, bytes, &spelling, provider, &failure);
        Check(!result && bytes == oldBytes && spelling == oldSpelling && GetLastError() == 7784 &&
            !provider.wrongInput && failure == expectedFailure,
            "a rejected projection reports its cause and preserves both complete outputs and LastError");
    };
    for (const auto mode : {ProjectionDirectoryFixture::Fault::Zero, ProjectionDirectoryFixture::Fault::BadAlloc,
                           ProjectionDirectoryFixture::Fault::Exception}) {
        for (unsigned step = 1; step <= 6; ++step) {
            ProjectionDirectoryFixture broken; broken.fault = mode; broken.failStep = step;
            rejects(broken, source.c_str(), 256, mode == ProjectionDirectoryFixture::Fault::BadAlloc ?
                ERROR_NOT_ENOUGH_MEMORY : ERROR_INVALID_NAME);
        }
    }
    for (const auto mode : {ProjectionDirectoryFixture::Fault::MissingNul, ProjectionDirectoryFixture::Fault::EmbeddedNul,
                           ProjectionDirectoryFixture::Fault::ShortBuffer}) {
        for (unsigned step : {2u, 4u, 6u}) {
            ProjectionDirectoryFixture broken; broken.fault = mode; broken.failStep = step;
            rejects(broken, source.c_str(), 256);
        }
    }
    for (unsigned step : {1u, 3u, 5u}) {
        ProjectionDirectoryFixture broken; broken.fault = ProjectionDirectoryFixture::Fault::TooLarge; broken.failStep = step;
        rejects(broken, source.c_str(), 256);
    }
    {
        ProjectionDirectoryFixture mismatch; mismatch.longShort += L"_different";
        rejects(mismatch, source.c_str(), 256);
        ProjectionDirectoryFixture relativeShort; relativeShort.shortened = L"LONGPA~1";
        rejects(relativeShort, source.c_str(), 256);
        ProjectionDirectoryFixture relativeLong; relativeLong.longShort = relativeLong.longOriginal = L"relative";
        rejects(relativeLong, source.c_str(), 256);
        ProjectionDirectoryFixture prefixOnly; prefixOnly.longShort += L"\\child";
        rejects(prefixOnly, source.c_str(), 256);
        ProjectionDirectoryFixture noLeaf;
        const auto directory = noLeaf.parent + L"\\";
        rejects(noLeaf, directory.c_str(), 32);
        ProjectionDirectoryFixture relative;
        const auto relativeSource = std::wstring(150, L'\u9577') + L"\\" + leaf;
        rejects(relative, relativeSource.c_str(), 256);
        ProjectionDirectoryFixture nullSource; rejects(nullSource, nullptr, 256);
        ProjectionDirectoryFixture noCapacity; rejects(noCapacity, source.c_str(), 0);
        ProjectionDirectoryFixture longLeaf;
        const auto oversizedLeaf = longLeaf.parent + L"\\" + std::wstring(150, L'\u9577') + L".pmx";
        rejects(longLeaf, oversizedLeaf.c_str(), 256);
        ProjectionDirectoryFixture invalidLeaf;
        const auto invalidSource = invalidLeaf.parent + L"\\bad_" + wchar_t(0xD800) + L".pmx";
        rejects(invalidLeaf, invalidSource.c_str(), 256);
    }
    {
        ProjectionDirectoryFixture caseOnly; caseOnly.longShort[0] = L'c';
        bytes = oldBytes; spelling = oldSpelling;
        Check(codec::detail::ProjectFilenameWithProvider(source.c_str(), 256, bytes, &spelling, caseOnly) && bytes == expected,
            "verified full parent spellings permit only ordinal case differences");
        ProjectionDirectoryFixture aliasInput;
        spelling = source; bytes = oldBytes;
        Check(codec::detail::ProjectFilenameWithProvider(spelling.c_str(), 256, bytes, &spelling, aliasInput) &&
            bytes == expected && spelling == projected,
            "an input borrowed from the spelling output remains valid until atomic publication");
        ProjectionDirectoryFixture other;
        const auto otherLeaf = L"other_" + leaf;
        const auto otherSource = other.parent + L"\\" + otherLeaf;
        std::string otherExpected;
        Check(codec::Encode((other.shortened + L"\\" + otherLeaf).c_str(), 256, otherExpected),
            "encode second leaf projection fixture");
        Check(codec::detail::ProjectFilenameWithProvider(otherSource.c_str(), 256, bytes, &spelling, other) &&
            bytes == otherExpected && bytes != expected && fs::path(spelling).filename().native() == otherLeaf,
            "different leaves in the same verified directory cannot collapse to one transport filename");
        ProjectionDirectoryFixture sameLeaf;
        sameLeaf.parent += L"_other"; sameLeaf.shortened = L"C:\\OTHERP~1";
        sameLeaf.longOriginal = sameLeaf.longShort = sameLeaf.parent;
        const auto sameLeafSource = sameLeaf.parent + L"\\" + leaf;
        std::string sameLeafExpected;
        Check(codec::Encode((sameLeaf.shortened + L"\\" + leaf).c_str(), 256, sameLeafExpected),
            "encode same basename in a distinct directory fixture");
        Check(codec::detail::ProjectFilenameWithProvider(sameLeafSource.c_str(), 256, bytes, &spelling, sameLeaf) &&
            bytes == sameLeafExpected && bytes != expected && fs::path(spelling).filename().native() == leaf,
            "identical basenames retain their independently verified parent identity");
        ProjectionDirectoryFixture noSpelling;
        bytes = oldBytes;
        Check(codec::detail::ProjectFilenameWithProvider(source.c_str(), 256, bytes, nullptr, noSpelling) && bytes == expected,
            "parent projection also works without requesting an owned wide spelling");
    }
    unsigned allocationFailures = 0; bool allocationSuccess = false;
    for (int failAfter = 0; failAfter < 256; ++failAfter) {
        ProjectionDirectoryFixture allocation;
        bytes = oldBytes; spelling = oldSpelling; failure = ERROR_INVALID_NAME; SetLastError(7785);
        allocationFailureAfter = failAfter;
        const bool result = codec::detail::ProjectFilenameWithProvider(source.c_str(), 256, bytes, &spelling, allocation, &failure);
        allocationFailureAfter = -1;
        if (result) {
            Check(bytes == expected && spelling == projected && GetLastError() == 7785 && failure == ERROR_SUCCESS,
                "projection publishes complete outputs after every fallible allocation has succeeded");
            allocationSuccess = true; break;
        }
        ++allocationFailures;
        Check(bytes == oldBytes && spelling == oldSpelling && GetLastError() == 7785 && failure == ERROR_NOT_ENOUGH_MEMORY,
            "allocation failure at any projection stage reports memory and retains both outputs and LastError");
    }
    Check(allocationFailures > 0 && allocationSuccess && allocationFailureAfter == -1,
        "projection allocation sweep reaches success and restores fault injection");
    allocationFailures = 0; allocationSuccess = false;
    for (int failAfter = 0; failAfter < 128; ++failAfter) {
        ProjectionDirectoryFixture allocation;
        bytes = oldBytes; spelling = oldSpelling; failure = ERROR_INVALID_NAME; SetLastError(7786);
        allocationFailureAfter = failAfter;
        const bool result = codec::detail::ProjectFilenameWithProvider(source.c_str(), 4096, bytes, &spelling, allocation, &failure);
        allocationFailureAfter = -1;
        if (result) {
            Check(bytes == sourceBytes && spelling == source && !allocation.calls && GetLastError() == 7786 &&
                failure == ERROR_SUCCESS,
                "a fitting original publishes its encoding and owned spelling together");
            allocationSuccess = true; break;
        }
        ++allocationFailures;
        Check(bytes == oldBytes && spelling == oldSpelling && GetLastError() == 7786 && failure == ERROR_NOT_ENOUGH_MEMORY,
            "failure while owning an original spelling reports memory and cannot publish only its encoded output");
    }
    Check(allocationFailures > 0 && allocationSuccess && allocationFailureAfter == -1,
        "original-path allocation sweep reaches success and restores fault injection");
}

void TaggedPathEncoding(const fs::path& root) {
    namespace codec = legacy_path_encoding;
    const auto marked = [](const std::wstring& value) {
        std::string encoded;
        Check(text_encoding::EncodeExact(value.c_str(), CP_UTF8, encoded), "encode independent tagged UTF-8 fixture");
        return std::string("\xEF\xBB\xBF") + encoded;
    };
    std::wstring decoded = L"unchanged";
    Check(codec::DecodeTagged("ordinary.pmx", decoded) == codec::TaggedPath::Unmarked && decoded == L"unchanged",
        "unmarked codec input does not change the output");
    const std::string invalid = std::string("\xEF\xBB\xBF") + "\xC0\xAF.pmx";
    Check(codec::DecodeTagged(invalid, decoded) == codec::TaggedPath::Invalid && decoded == L"unchanged",
        "invalid tagged UTF-8 cannot become an ANSI spelling");
    const auto embedded = marked(L"name.pmx") + std::string("\0trailing", 9);
    Check(codec::DecodeTagged(embedded, decoded) == codec::TaggedPath::Invalid && decoded == L"unchanged",
        "tagged codec rejects embedded NUL without changing the output");
    Check(codec::DecodeTagged(std::string_view("\xEF\xBB\xBF", 3), decoded) == codec::TaggedPath::Invalid && decoded == L"unchanged",
        "an empty tagged path is invalid");
    const std::wstring source = L"C:\\native\\\U0001F642.pmx";
    std::string encoded = "unchanged", exactAcp;
    Check(codec::Encode(source.c_str(), 1024, encoded), "encode a complete Unicode legacy path");
    if (text_encoding::EncodeExact(source.c_str(), GetACP(), exactAcp)) {
        Check(encoded == exactAcp, "an exact native code-page path preserves its bytes");
    } else {
        Check(codec::DecodeTagged(encoded, decoded) == codec::TaggedPath::Valid && decoded == source,
            "a non-ACP source uses an exact tagged UTF-8 roundtrip");
    }
    const auto complete = encoded;
    encoded = "unchanged";
    Check(!codec::Encode(source.c_str(), complete.size(), encoded) && encoded == "unchanged",
        "encoding capacity includes NUL and insufficient capacity leaves output unchanged");
    Check(codec::Encode(source.c_str(), complete.size() + 1, encoded) && encoded == complete,
        "encoding accepts the exact capacity including NUL");
    Check(!codec::Encode(source.c_str(), 0, encoded) && encoded == complete &&
        !codec::Encode(nullptr, 100, encoded) && encoded == complete,
        "invalid encoder arguments retain the last complete output");
    Check(codec::Encode(L"plain.pmx", 10, encoded) && encoded == "plain.pmx",
        "ASCII paths retain unmarked bytes at exact capacity");
    const wchar_t invalidWide[] = {L'x', wchar_t(0xD800), L'\0'};
    encoded = "unchanged";
    Check(!codec::Encode(invalidWide, 100, encoded) && encoded == "unchanged",
        "invalid UTF-16 cannot publish a replacement or partial encoding");
    const std::wstring leadingMarker = L"\uFEFFrelative.pmx";
    Check(codec::Encode(leadingMarker.c_str(), 100, encoded), "encode a literal leading BOM character");
    if (text_encoding::EncodeExact(leadingMarker.c_str(), GetACP(), exactAcp) && !text_encoding::HasUtf8Bom(exactAcp.c_str())) {
        Check(encoded == exactAcp, "a native literal BOM character can retain an unambiguous ACP spelling");
    } else {
        Check(codec::DecodeTagged(encoded, decoded) == codec::TaggedPath::Valid && decoded == leadingMarker,
            "a literal leading BOM character roundtrips without colliding with the encoding marker");
    }

    PrepareEffectProjectPaths(nullptr);
    const auto cwd = fs::current_path();
    const auto folder = root / (L"tagged-path-" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(folder);
    fs::current_path(folder);
    std::wstring nativeName, unicodeName;
    std::string shared = "\xC3\xA9";
    Check(text_encoding::Decode(shared.c_str(), CP_UTF8, unicodeName), "decode the independent Unicode fixture name");
    const bool nativeDecoded = text_encoding::Decode(shared.c_str(), GetACP(), nativeName);
    const auto validLeaf = [](const std::wstring& value) {
        return !value.empty() && value.find_first_of(L"\\/:*?\"<>|") == std::wstring::npos &&
            std::none_of(value.begin(), value.end(), [](wchar_t c) { return c < 0x20; });
    };
    const bool collision = nativeDecoded && validLeaf(nativeName) && nativeName != unicodeName;
    Check(collision || GetACP() == CP_UTF8,
        "a non-UTF8 ACP supplies a distinct legal filename for the exact same bytes");
    const auto relative = unicodeName + L".pmx";
    const auto target = folder / relative;
    const auto neighbor = folder / (collision ? nativeName + L".pmx" : L"unrelated.pmx");
    Write(target, "unicode-target"); Write(neighbor, "native-neighbor");
    const auto tag = marked(relative);
    Check(EffectFileAttributes(tag.c_str()) == GetFileAttributesW(target.c_str()) && Read(tag.c_str()) == "unicode-target",
        "tagged model metadata names the exact Unicode file while an ACP neighbor exists");
    if (collision) {
        Check(Read((shared + ".pmx").c_str()) == "native-neighbor",
            "unmarked bytes keep their existing ACP-file priority");
    }
    const HANDLE locked = CreateFileW(target.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(locked != INVALID_HANDLE_VALUE, "lock the actual tagged target");
    const HANDLE refused = OpenEffectFile(tag.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(refused == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION,
        "tagged read preserves the exact target sharing failure rather than opening a neighbor");
    CloseHandle(locked);
    HANDLE file = OpenEffectFile(tag.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "tagged write opens its explicitly decoded target");
    DWORD written = 0;
    Check(WriteFile(file, "tagged-write", 12, &written, nullptr) && written == 12, "write the tagged target");
    CloseHandle(file);
    Check(Bytes(target) == "tagged-write" && Bytes(neighbor) == "native-neighbor",
        "tagged writes leave the ACP neighbor unchanged");
    const auto literal = folder / L"alias.dat";
    const auto project = folder / L"project" / L"scene.pmm";
    const auto relativeAlias = folder.filename() / L"alias.dat";
    const auto mapped = project.parent_path() / relativeAlias;
    Write(literal, "literal-target"); Write(mapped, "project-alias");
    Write(pmm_paths::Effect(project), "[Object]\nPmd1=" + NativeBytes(relativeAlias) + "\n");
    PrepareEffectProjectPaths(project.c_str());
    const auto literalTag = marked(literal.native());
    Check(Read(NativeBytes(literal).c_str()) == "project-alias" && Read(literalTag.c_str()) == "literal-target",
        "explicit tagged reads bypass a real project-relative assignment mapping");
    file = OpenEffectFile(literalTag.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "tagged write bypasses the assignment target");
    CloseHandle(file);
    Check(Bytes(literal).empty() && Bytes(mapped) == "project-alias",
        "tagged truncation changes only the decoded file and leaves the assignment neighbor unchanged");
    std::wstring literalFull;
    const auto fullLiteralTag = FullPathText(&EffectFullPathNameA, literalTag.c_str());
    Check(codec::DecodeTagged(fullLiteralTag, literalFull) == codec::TaggedPath::Valid && fs::path(literalFull) == literal,
        "tagged full-path normalization does not substitute the project assignment target");
    PrepareEffectProjectPaths(nullptr);
    const auto created = folder / (unicodeName + L"-new.x");
    const auto createdTag = marked(created.filename().native());
    file = OpenEffectFile(createdTag.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "tagged accessory metadata can create a previously absent exact file");
    CloseHandle(file);
    Check(fs::is_regular_file(created) && Bytes(neighbor) == "native-neighbor",
        "tagged create is not restricted to FX or redirected by an existing file");
    if (collision) {
        const auto missingTag = marked(unicodeName + L"-absent.pmx");
        Write(folder / (nativeName + L"-absent.pmx"), "native-missing-decoy");
        file = OpenEffectFile(missingTag.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND,
            "an absent tagged Unicode path cannot fall back to a real ACP namesake");
    }

    std::array<wchar_t, 1024> wide{};
    const auto requiredWide = int(relative.size() + 1);
    for (DWORD flags : {DWORD(0), DWORD(MB_ERR_INVALID_CHARS)}) {
        SetLastError(7331);
        Check(DecodeEffectPath(CP_ACP, flags, tag.c_str(), -1, nullptr, 0) == requiredWide && GetLastError() == 7331,
            "tagged conversion size query includes NUL and preserves last error");
        wide.fill(L'Z'); SetLastError(7332);
        Check(DecodeEffectPath(CP_ACP, flags, tag.c_str(), -1, wide.data(), requiredWide) == requiredWide &&
            std::wstring(wide.data()) == relative && wide[requiredWide] == L'Z' && GetLastError() == 7332,
            "tagged conversion writes exactly the decoded characters and terminator");
        wide.fill(L'Z'); const auto before = wide;
        Check(DecodeEffectPath(CP_ACP, flags, tag.c_str(), -1, wide.data(), requiredWide - 1) == 0 &&
            GetLastError() == ERROR_INSUFFICIENT_BUFFER && wide == before,
            "short tagged conversion retains all caller output");
    }
    wide.fill(L'Z');
    Check(DecodeEffectPath(CP_ACP, 0, tag.data(), int(tag.size()), wide.data(), requiredWide) == requiredWide - 1 &&
        std::wstring(wide.data(), relative.size()) == relative && wide[relative.size()] == L'Z',
        "explicit non-NUL byte count does not invent a terminator");
    Check(DecodeEffectPath(CP_ACP, 0, tag.c_str(), int(tag.size() + 1), wide.data(), requiredWide) == requiredWide &&
        wide[relative.size()] == L'\0', "explicit byte count can include the one final NUL");
    wide.fill(L'Z'); const auto untouchedWide = wide;
    Check(DecodeEffectPath(CP_ACP, MB_PRECOMPOSED, tag.c_str(), -1, wide.data(), int(wide.size())) == 0 &&
        GetLastError() == ERROR_INVALID_FLAGS && wide == untouchedWide,
        "tagged conversion rejects flags unsupported by UTF-8 without ANSI fallback");
    for (UINT page : {UINT(CP_UTF8), UINT(932), UINT(CP_THREAD_ACP)}) {
        std::array<wchar_t, 1024> expected{}, actual{};
        SetLastError(7333);
        const int expectedSize = MultiByteToWideChar(page, 0, tag.c_str(), -1, expected.data(), int(expected.size()));
        const DWORD expectedError = GetLastError();
        SetLastError(7333);
        Check(DecodeEffectPath(page, 0, tag.c_str(), -1, actual.data(), int(actual.size())) == expectedSize &&
            actual == expected && GetLastError() == expectedError,
            "an explicit code page or thread ACP retains native conversion behavior");
    }
    Check(DecodeEffectPath(CP_ACP, 0, embedded.data(), int(embedded.size()), wide.data(), int(wide.size())) == 0 &&
        GetLastError() == ERROR_NO_UNICODE_TRANSLATION && wide == untouchedWide,
        "counted embedded NUL is a terminal tagged-path error");
    alignas(wchar_t) std::array<char, 2048> overlapping{};
    for (const std::size_t offset : {std::size_t(0), std::size_t(2)}) {
        overlapping.fill('Q'); std::memcpy(overlapping.data(), tag.c_str(), tag.size() + 1);
        const auto before = overlapping;
        Check(DecodeEffectPath(CP_ACP, 0, overlapping.data(), -1,
            reinterpret_cast<wchar_t*>(overlapping.data() + offset), 100) == 0 &&
            GetLastError() == ERROR_INVALID_PARAMETER && overlapping == before,
            "same-address and partial tagged conversion overlap fail without modifying input");
    }
    Check(DecodeEffectPath(CP_ACP, 0, overlapping.data(), -1,
        reinterpret_cast<wchar_t*>(overlapping.data()), 0) == requiredWide,
        "overlapping tagged size query remains read-only and valid");

    const auto fullWide = NormalizedWidePath(target);
    const auto full = marked(fullWide);
    const DWORD requiredBytes = DWORD(full.size() + 1);
    const auto leafOffset = full.find_last_of("\\/") + 1;
    for (DWORD capacity : {DWORD(0), DWORD(1), requiredBytes - 1, requiredBytes, requiredBytes + 16}) {
        const auto actual = ObserveUtf8FullPath(tag.c_str(), capacity, capacity == 0, true);
        const bool fits = capacity >= requiredBytes;
        auto expected = std::vector<char>(kFullPathGuardBytes + capacity + kFullPathGuardBytes, kFullPathSentinel);
        if (fits) std::memcpy(expected.data() + kFullPathGuardBytes, full.c_str(), requiredBytes);
        Check(actual.returned == (fits ? requiredBytes - 1 : requiredBytes) && actual.error == kFullPathIncomingError &&
            actual.storage == expected && (fits ? actual.partInside && actual.partOffset == leafOffset : actual.partUnchanged),
            "tagged full-path query, short and exact capacities preserve bytes, guards, part and last error");
    }
    std::array<char, 4096> fullStorage{};
    for (const std::size_t offset : {std::size_t(8), std::size_t(16)}) {
        fullStorage.fill('Q'); std::memcpy(fullStorage.data() + 16, tag.c_str(), tag.size() + 1);
        char* leaf = nullptr;
        SetLastError(7334);
        const auto count = EffectFullPathNameA(fullStorage.data() + 16, DWORD(fullStorage.size() - offset),
            fullStorage.data() + offset, &leaf);
        Check(count == full.size() && std::string(fullStorage.data() + offset) == full &&
            leaf == fullStorage.data() + offset + leafOffset && GetLastError() == 7334,
            "tagged full-path expansion safely supports in-place and partial overlap");
    }
    fullStorage.fill('Q'); std::memcpy(fullStorage.data(), tag.c_str(), tag.size() + 1);
    const auto shortOverlap = fullStorage; char* leaf = fullStorage.data() + 200;
    Check(EffectFullPathNameA(fullStorage.data(), requiredBytes - 1, fullStorage.data(), &leaf) == requiredBytes &&
        fullStorage == shortOverlap && leaf == fullStorage.data() + 200,
        "short overlapping full-path output leaves input and file-part untouched");
    Check(EffectFullPathNameA(tag.c_str(), 1, nullptr, &leaf) == 0 && GetLastError() == ERROR_INVALID_PARAMETER &&
        leaf == fullStorage.data() + 200, "tagged full-path rejects a null nonempty output buffer");
    const auto trailing = marked(L".\\");
    leaf = fullStorage.data();
    Check(EffectFullPathNameA(trailing.c_str(), DWORD(fullStorage.size()), fullStorage.data(), &leaf) > 0 && !leaf,
        "tagged full-path retains the native null file-part for a trailing separator");
    fullStorage.fill('Q'); const auto untouched = fullStorage;
    leaf = fullStorage.data() + 200;
    Check(EffectFileAttributes(invalid.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_NO_UNICODE_TRANSLATION,
        "invalid tagged attributes fail before ANSI lookup");
    for (DWORD access : {DWORD(GENERIC_READ), DWORD(GENERIC_WRITE)}) {
        Check(OpenEffectFile(invalid.c_str(), access, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr) ==
            INVALID_HANDLE_VALUE && GetLastError() == ERROR_NO_UNICODE_TRANSLATION,
            "invalid tagged read or write cannot open an ANSI replacement");
    }
    Check(EffectFullPathNameA(invalid.c_str(), DWORD(fullStorage.size()), fullStorage.data(), &leaf) == 0 &&
        GetLastError() == ERROR_NO_UNICODE_TRANSLATION && fullStorage == untouched && leaf == fullStorage.data() + 200,
        "invalid tagged full-path leaves buffer and file-part unchanged");
    Check(DecodeEffectPath(CP_ACP, 0, invalid.c_str(), -1, wide.data(), int(wide.size())) == 0 &&
        GetLastError() == ERROR_NO_UNICODE_TRANSLATION && wide == untouchedWide,
        "invalid tagged conversion leaves output unchanged");
    failAllocation = true;
    const auto allocationFailure = EffectFullPathNameA(tag.c_str(), DWORD(fullStorage.size()), fullStorage.data(), &leaf);
    const DWORD allocationError = GetLastError(); failAllocation = false;
    Check(allocationFailure == 0 && allocationError == ERROR_NOT_ENOUGH_MEMORY && fullStorage == untouched &&
        leaf == fullStorage.data() + 200, "tagged allocation failure is terminal and cannot fall back to ANSI");

    const auto fx = folder / (unicodeName + L".fx"); Write(fx, "tagged-effect");
    const auto assignmentFile = folder / L"tagged.emm";
    auto invalidFx = invalid; invalidFx.replace(invalidFx.size() - 4, 4, ".fx");
    Write(assignmentFile, "[Effect]\nPmd1=" + marked(fx.native()) + "\nPmd2=" + invalidFx + "\n");
    const auto table = ReadAssignmentTable(assignmentFile, INVALID_HANDLE_VALUE, nullptr, true);
    const auto normalized = project_relocation::NormalizeFile(fx.native());
    Check(table.references.size() == 1 && table.references.count(fs::path(normalized)) == 1,
        "assignment parsing accepts the exact tagged FX path and ignores invalid tagged bytes");
    Check(Bytes(neighbor) == "native-neighbor", "all tagged routing checks preserve the ACP neighbor bytes");
    fs::current_path(cwd);
    PrepareEffectProjectPaths(nullptr);
}

void ImportScope() {
    auto* image = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    Check(image != nullptr, "allocate original PE import fixture");
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(image); dos->e_magic = IMAGE_DOS_SIGNATURE; dos->e_lfanew = 0x100;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(image + 0x100); nt->Signature = IMAGE_NT_SIGNATURE;
    nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR_MAGIC; nt->OptionalHeader.SizeOfImage = 4096;
    nt->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT] = {0x300, 2 * sizeof(IMAGE_IMPORT_DESCRIPTOR)};
    auto* descriptor = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(image + 0x300);
    descriptor->Name = 0x400; descriptor->OriginalFirstThunk = 0x500; descriptor->FirstThunk = 0x600;
    std::strcpy(reinterpret_cast<char*>(image + 0x400), "user32.dll");
    auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(image + 0x500); names[0].u1.AddressOfData = 0x700;
    auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(image + 0x600); slots[0].u1.Function = reinterpret_cast<ULONG_PTR>(&CreateFileA);
    std::strcpy(reinterpret_cast<char*>(image + 0x700 + sizeof(WORD)), "CreateFileA");
    PatchImports(reinterpret_cast<HMODULE>(image));
    Check(slots[0].u1.Function == reinterpret_cast<ULONG_PTR>(&CreateFileA), "unrelated library imports are not patched");
    std::strcpy(reinterpret_cast<char*>(image + 0x400), "kernel32.dll");
    PatchImports(reinterpret_cast<HMODULE>(image));
    Check(slots[0].u1.Function == reinterpret_cast<ULONG_PTR>(&OpenEffectFile), "declared native effect file import receives compatibility callback");
    PatchImports(reinterpret_cast<HMODULE>(image));
    Check(slots[0].u1.Function == reinterpret_cast<ULONG_PTR>(&OpenEffectFile), "repeated install preserves existing hook");
    // Extend this same import fixture: GetFullPathNameA is replaced only in a
    // kernel32 slot that still holds the system function. A same-named import
    // from another DLL and an existing third-party slot stay untouched.
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].Size =
        static_cast<DWORD>(3 * sizeof(IMAGE_IMPORT_DESCRIPTOR));
    names[1].u1.AddressOfData = 0x720;
    slots[1].u1.Function = reinterpret_cast<ULONG_PTR>(&GetFullPathNameA);
    std::strcpy(reinterpret_cast<char*>(image + 0x720 + sizeof(WORD)), "GetFullPathNameA");
    auto* otherImport = descriptor + 1;
    otherImport->Name = 0x420; otherImport->OriginalFirstThunk = 0x540; otherImport->FirstThunk = 0x640;
    std::strcpy(reinterpret_cast<char*>(image + 0x420), "user32.dll");
    auto* otherNames = reinterpret_cast<IMAGE_THUNK_DATA*>(image + 0x540);
    auto* otherSlots = reinterpret_cast<IMAGE_THUNK_DATA*>(image + 0x640);
    otherNames[0].u1.AddressOfData = 0x750;
    otherSlots[0].u1.Function = reinterpret_cast<ULONG_PTR>(&GetFullPathNameA);
    std::strcpy(reinterpret_cast<char*>(image + 0x750 + sizeof(WORD)), "GetFullPathNameA");
    PatchImports(reinterpret_cast<HMODULE>(image));
    Check(slots[1].u1.Function == reinterpret_cast<ULONG_PTR>(&EffectFullPathNameA),
        "kernel32 GetFullPathNameA slot receives the compatibility callback");
    Check(otherSlots[0].u1.Function == reinterpret_cast<ULONG_PTR>(&GetFullPathNameA),
        "a same-named GetFullPathNameA import in another DLL is not patched");
    Check(slots[0].u1.Function == reinterpret_cast<ULONG_PTR>(&OpenEffectFile),
        "extending the fixture preserves the CreateFileA hook");
    PatchImports(reinterpret_cast<HMODULE>(image));
    Check(slots[1].u1.Function == reinterpret_cast<ULONG_PTR>(&EffectFullPathNameA) &&
        otherSlots[0].u1.Function == reinterpret_cast<ULONG_PTR>(&GetFullPathNameA),
        "repeated install preserves both GetFullPathNameA slots");
    slots[1].u1.Function = reinterpret_cast<ULONG_PTR>(&ThirdPartyFullPathNameA);
    PatchImports(reinterpret_cast<HMODULE>(image));
    Check(slots[1].u1.Function == reinterpret_cast<ULONG_PTR>(&ThirdPartyFullPathNameA),
        "an existing third-party GetFullPathNameA slot is never overwritten");
    VirtualFree(image, 0, MEM_RELEASE);
}
void ModuleFileNameForwarding() {
    Check(!plugins::LegacyMmeStatus().loaded, "unloaded legacy MME status drives module filename forwarding");
    const HMODULE modules[] = {nullptr, GetModuleHandleW(nullptr)};
    for (const HMODULE module : modules) {
        std::array<char, 32768> expected{}, forwarded{};
        const DWORD expectedLength = GetModuleFileNameA(module, expected.data(), DWORD(expected.size()));
        Check(expectedLength > 0 && expectedLength < expected.size(),
            "system module filename resolves the exact path into a large buffer");
        const DWORD forwardedLength = EffectModuleFileNameA(module, forwarded.data(), DWORD(forwarded.size()));
        Check(forwardedLength == expectedLength,
            "unloaded legacy MME forwards the system module filename return length");
        Check(std::memcmp(forwarded.data(), expected.data(), expectedLength + 1) == 0,
            "unloaded legacy MME forwards the exact system module filename path");
    }
}
}
static void ProjectRelocationPaths(const fs::path& root) {
    using namespace mikumikustudio;
    const auto old = root / L"prior-root", moved = root / L"moved-root";
    const auto original = old / L"Effects" / L"shared.fx";
    const auto restored = moved / L"Effects" / L"shared.fx";
    const auto relative = moved / L"Effects" / L"relative.fx";
    const auto project = old / L"Project" / L"sample.pmm";
    const auto emm = pmm_paths::Effect(project);
    const auto foreignProject = root / L"unrelated.pmm";
    const auto unassigned = old / L"Effects" / L"unassigned.fx";
    Write(restored, "confirmed effect");
    Write(relative, "confirmed relative effect");
    Write(moved / L"Effects" / L"unassigned.fx", "must not use this file");
    const std::string contents = "[Object]\nPmd1 = " + NativeBytes(unassigned) +
        "\n[Effect]\nPmd1 = " + NativeBytes(original) +
        "\n[Effect@MaterialMap]\nPmd1 = ..\\Effects\\relative.fx\n";
    Write(emm, contents);
    Write(pmm_paths::Effect(foreignProject), contents);

    auto roots = std::make_shared<project_relocation::RootMappings>();
    Check(roots->AddConfirmed((old / L"Models" / L"hero.pmx").native(),
                              (moved / L"Models" / L"hero.pmx").native()), "use the same root mapping as a successful model recovery");
    PrepareEffectProjectPaths(project.c_str());
    std::wstring resolved;
    Check(!RelocatedEffectPath(original.c_str(), resolved), "a parsed EMM alone cannot use tentative recovery mappings");
    PublishEffectProjectRelocation(project.c_str(), roots);
    Check(Read(NativeBytes(original).c_str()) == "confirmed effect", "the real read wrapper follows the EMM's relocated absolute effect");
    const auto legacyRelative = (root / L".." / L"Effects" / L"relative.fx").lexically_normal();
    Check(RelocatedEffectPath(legacyRelative.c_str(), resolved) && resolved == relative.native(),
          "the relative effect is anchored at its EMM before using the root mapping");
    Check(!RelocatedEffectPath(unassigned.c_str(), resolved), "an Object row cannot authorize arbitrary effect recovery");

    Write(original, "original recovered elsewhere");
    Check(Read(NativeBytes(original).c_str()) == "original recovered elsewhere", "an available original still wins over its relocated counterpart");
    Check(fs::remove(original), "remove only the owned original-effect fixture");
    PrepareEffectProjectPaths(foreignProject.c_str());
    Check(!RelocatedEffectPath(original.c_str(), resolved), "an unrelated EMM cannot use the current project's recovery mapping");
    PrepareEffectProjectPaths(project.c_str());
    roots.reset();
    Check(!RelocatedEffectPath(original.c_str(), resolved), "a retired project ticket cannot redirect delayed effect reads");
    Check(Bytes(emm) == contents, "effect recovery never rewrites the EMM source");
    PrepareEffectProjectPaths(nullptr);
}

void BakedMeshEffectAssignmentText() {
    namespace assignment = mikumikustudio::native_mesh::legacy_mme_assignment_text;
    const std::wstring path = L"D:\\models\\\u540d\u79f0API_\u65e5\u672c\U0001f642.pmx";
    std::string utf8;
    Check(text_encoding::EncodeExact(path.c_str(), CP_UTF8, utf8), "encode the real non-ACP object path without loss");
    const std::string tagged = "\xef\xbb\xbf" + utf8;
    const std::string objects = "[Object]\r\nPmd2 = \"" + tagged + "\"\r\nPmd20=" + tagged + "\r\n";
    const std::string document = "; original encoding and path bytes remain owned by MME\r\n" + objects +
        "[Effect]\r\n ; Pmd2=comment.fx\r\nPmd2 = body.fx \t\r\nPmd2[0]=material.fx\r\n"
        "Pmd2.show=false\r\nPmd2[0].show=true\r\nPmd20=twin.fx\r\n"
        "Pmd2[x]=unknown.fx\r\nPmd2[1]tail=unknown.fx\r\n"
        "[Effect@Reflection]\r\nOwner=Pmd20\r\n pMD2[3] \t= pass.fx\t\r\nPmd20=neighbor.fx\r\n"
        "[EffectExtra]\r\nPmd2=unrelated.fx\r\n[Unknown]\r\nPmd2=metadata";
    const std::string expected = "; original encoding and path bytes remain owned by MME\r\n" + objects +
        "[Effect]\r\n ; Pmd2=comment.fx\r\nPmd2 = none \t\r\nPmd2[0]=none\r\n"
        "Pmd2.show=false\r\nPmd2[0].show=true\r\nPmd20=twin.fx\r\n"
        "Pmd2[x]=unknown.fx\r\nPmd2[1]tail=unknown.fx\r\n"
        "[Effect@Reflection]\r\nOwner=Pmd20\r\n pMD2[3] \t= none\t\r\nPmd20=neighbor.fx\r\n"
        "[EffectExtra]\r\nPmd2=unrelated.fx\r\n[Unknown]\r\nPmd2=metadata";
    const std::vector<std::string> keys{"Pmd2"};
    const auto disabled = assignment::DisableEffects<char>(document, keys);
    Check(disabled == expected,
          "disable exact object and subset FX across passes without changing tagged paths, twins, visibility or metadata");
    std::wstring decoded;
    const auto stored = assignment::FindObject<char>(*disabled, "Pmd2");
    Check(stored && *stored == tagged && legacy_path_encoding::DecodeTagged(*stored, decoded) ==
          legacy_path_encoding::TaggedPath::Valid && decoded == path,
          "an ANSI EMM retains its explicit BOM UTF-8 object value and its exact Unicode meaning");
    Check(assignment::FindObject<char>(*disabled, "Pmd20") == tagged &&
          assignment::DisableEffects<char>(*disabled, keys) == disabled,
          "same-path instances use the supplied order key and disabling is idempotent");

    const std::wstring wide = L"\ufeff[Object]\nAcs1=\"D:\\\u9644\u4ef6_\u65e5\u672c\U0001f642.x\"\n"
        L"[Effect]\nAcs1[2] = \u53cd\u5c04.fx\nAcs1[2].show=false\n; keep this comment\n"
        L"[Effect@\u53cd\u5c04]\nAcs1=\u7279\u6548.fx\n[Other]\nAcs1=untouched";
    const std::wstring wideExpected = L"\ufeff[Object]\nAcs1=\"D:\\\u9644\u4ef6_\u65e5\u672c\U0001f642.x\"\n"
        L"[Effect]\nAcs1[2] = none\nAcs1[2].show=false\n; keep this comment\nAcs1=none\n"
        L"[Effect@\u53cd\u5c04]\nAcs1=none\n[Other]\nAcs1=untouched";
    Check(assignment::DisableEffects<wchar_t>(wide, {L"Acs1"}) == wideExpected,
          "retain UTF-16 BOM, Unicode and LF while adding a missing main object FX and preserving subset visibility");
    Check(assignment::DisableEffects<char>("[Object]\nPmd1=same.pmx\nPmd2=same.pmx\n"
          "[Effect@Pass]\nPmd2[0]=old.fx", {"Pmd2"}) ==
          "[Object]\nPmd1=same.pmx\nPmd2=same.pmx\n[Effect@Pass]\nPmd2[0]=none\n[Effect]\nPmd2=none\n",
          "a document without a main Effect receives only the selected instance's explicit none assignment");
    Check(assignment::DisableEffects<char>(document, {}) == document,
          "an empty disabled-object set leaves every original byte unchanged");

    const auto reject = [&](const std::string& input, const std::vector<std::string>& targets, const char* why) {
        const auto before = input;
        Check(!assignment::DisableEffects<char>(input, targets) && input == before, why);
    };
    reject(document, {"Pmd2", "Pmd404"}, "a missing later object rejects the complete edit without partial changes");
    reject(document, {"Pmd2", "pMD2"}, "duplicate case-insensitive target keys are rejected atomically");
    reject(document, {"Pmd2[0]"}, "a subset cannot be supplied as an object identity");
    reject("[Object]\nPmd2=a.pmx\nPmd2=b.pmx\n[Effect]\nPmd2=a.fx\n", keys,
           "ambiguous object rows cannot authorize disabling either instance");
    reject(document + "\n[Object]\nPmd2=other.pmx\n", keys, "duplicate Object sections are rejected");
    reject(document + "\n[Effect]\nPmd2=other.fx\n", keys, "duplicate main Effect sections are rejected");
    reject(document + "\n[Other] ; trailing comment\nPmd2=metadata\n", keys,
           "an ambiguous unknown-section heading rejects the complete edit without treating metadata as FX");
    reject(objects + "[Effect] ;comment\nPmd2=original.fx\n", keys,
           "an ambiguous main-section heading rejects the complete edit without appending a duplicate main section");
    std::string full = "[Object]\nPmd2=a.pmx\n[Effect]\n;";
    full.append(4 * 1024 * 1024 - full.size(), 'x');
    reject(full, keys, "a required default row that exceeds the document budget rejects the entire edit");

    std::optional<std::string> published{"previous complete assignments"};
    bool allocationFailed = false;
    failAllocation = true;
    try { published = assignment::DisableEffects<char>(document, keys); }
    catch (const std::bad_alloc&) { allocationFailed = true; }
    failAllocation = false;
    Check(allocationFailed && published == "previous complete assignments" && document != expected,
          "allocation failure cannot publish a partially edited assignment document");
}

void AccessoryAssignmentHistoryText() {
    namespace assignment = mikumikustudio::native_mesh::legacy_mme_assignment_text;
    const std::string old = "[Object]\r\nAcs1 = one.x\r\nAcs10 = one.x\r\n\r\n[Effect]\r\n"
        "Acs1 = original.fx\r\nAcs1[2].show = false\r\nAcs10 = untouched.fx\r\n"
        "[Effect@Reflection]\r\nOwner = Acs1\r\nAcs1 = pass.fx\r\n";
    const auto retained = assignment::Capture<char>(old, "Acs1");
    Check(retained && retained->size() == 2 && assignment::FindObject<char>(old, "aCS1") == "one.x",
          "retain the selected object and subset visibility with duplicate paths and a longer ordinal");
    const std::string current = "[Object]\r\nAcs1 = one.x\r\nAcs10 = one.x\r\nAcs3 = one.x\r\n[Effect]\r\n"
        "Acs10 = current-neighbor.fx\r\nAcs3 = none\r\nAcs3[1].show = true\r\nAcs1 = another.fx\r\n"
        "[Effect@Reflection]\r\nOwner = Acs1\r\nAcs1 = current-pass.fx\r\n";
    const auto patched = assignment::Merge<char>(current, "Acs3", *retained);
    Check(patched == "[Object]\r\nAcs1 = one.x\r\nAcs10 = one.x\r\nAcs3 = one.x\r\n[Effect]\r\n"
          "Acs10 = current-neighbor.fx\r\nAcs3 = original.fx\r\nAcs3[2].show = false\r\nAcs1 = another.fx\r\n"
          "[Effect@Reflection]\r\nOwner = Acs1\r\nAcs1 = current-pass.fx\r\n",
          "rebase preserved rows and retain current neighboring assignments and the entire offscreen section");
    Check(!assignment::Capture<char>(old + "[Effect]\r\n", "Acs1"), "refuse ambiguous duplicate main sections");
    const std::wstring wide = L"\ufeff[Object]\nAcs1=wide.x\n[Effect]\nAcs1=\u624b\u5de5.fx";
    const auto wideRows = assignment::Capture<wchar_t>(wide, L"Acs1");
    Check(wideRows && assignment::FindObject<wchar_t>(wide, L"Acs1") == L"wide.x" &&
          assignment::Merge<wchar_t>(wide, L"Acs1", *wideRows) == wide,
          "preserve wide path bytes, UTF-16 BOM, LF and un-terminated final row");
}

void AccessoryOffscreenAssignmentHistoryText() {
    namespace assignment = mikumikustudio::native_mesh::legacy_mme_assignment_text;
    const assignment::StableObjectId restored{1, 1}, neighbor{1, 2}, replacement{1, 3};
    const assignment::EffectObjects<char> originalIds{{"Acs1", restored}, {"Acs2", neighbor}};
    const assignment::EffectObjects<char> liveIds{{"Acs7", restored}, {"Acs3", neighbor}, {"Acs2", replacement}};
    const std::string original = "[Effect]\nAcs1 = root.fx\nAcs2 = neighbor.fx\n"
        "[Effect@Shared]\nOwner = Acs1\nAcs2[0] = child.fx\nAcs2[0].show = false\n"
        "[Effect@Shared(1)]\nOwner = Acs2\nAcs1 = target.fx\nAcs2 = old-self.fx\n"
        "[Effect@Leaf]\nOwner = Acs2[0]@Shared\nAcs1 = leaf.fx\n";
    const std::string live = "[Effect]\nAcs7 = root.fx\nAcs3 = neighbor.fx\n"
        "[Effect@Shared]\nOwner = Acs3\nAcs7 = none\nAcs3 = edited-self.fx\n"
        "[Effect@Shared(1)]\nOwner = Acs7\nAcs2 = new-object.fx\nAcs3[0] = none\n"
        "[Effect@Leaf]\nOwner = Acs3[0]@Shared(1)\nAcs7 = none\n";
    const auto first = assignment::MergeOffscreen<char>(original, live, originalIds, liveIds, restored);
    Check(first && first->find("Owner = Acs3\nAcs7 = target.fx\nAcs3 = edited-self.fx") != std::string::npos &&
          first->find("Owner = Acs7\nAcs2 = new-object.fx\nAcs3[0] = child.fx\nAcs3[0].show = false") != std::string::npos,
          "match renumbered same-name passes by owner, preserve unrelated edits and a replacement object");
    Check(first->find("Owner = Acs3[0]@Shared(1)\nAcs7 = none") != std::string::npos,
          "delay nested assignments until the FX that defines the child is restored");
    const auto second = assignment::MergeOffscreen<char>(original, *first, originalIds, liveIds, restored);
    Check(second && second->find("Owner = Acs3[0]@Shared(1)\nAcs7 = leaf.fx") != std::string::npos &&
          assignment::MergeOffscreen<char>(original, *second, originalIds, liveIds, restored) == second,
          "restore and converge on nested material owner assignments");
    auto changedFx = live;
    changedFx.replace(changedFx.find("neighbor.fx"), std::strlen("neighbor.fx"), "different.fx");
    const auto changed = assignment::MergeOffscreen<char>(original, changedFx, originalIds, liveIds, restored);
    Check(changed && changed->find("Owner = Acs3\nAcs7 = none\nAcs3 = edited-self.fx") != std::string::npos,
          "leave a same-name pass from a different defining FX as edited");
}

void ModelAssignmentHistoryText() {
    namespace assignment = mikumikustudio::native_mesh::legacy_mme_assignment_text;
    const assignment::StableObjectId model{7, 1}, twin{7, 2}, replacement{7, 3}, accessory{7, 4};
    const assignment::EffectObjects<wchar_t> oldIds{{L"Acs1", accessory}, {L"Pmd2", model}, {L"Pmd3", twin}};
    const assignment::EffectObjects<wchar_t> liveIds{
        {L"Pmd1", twin}, {L"Pmd2", replacement}, {L"Pmd3", model}, {L"Acs4", accessory}};
    const std::wstring old = L"[Object]\nAcs1=light.x\nPmd2=tree.pmx\nPmd3=tree.pmx\n"
        L"[Effect]\nPmd2=body.fx\nPmd2[1]=\u679d.fx\nPmd2[1].show=false\nPmd3=twin.fx\nAcs1=light.fx\n"
        L"[Effect@Map]\nOwner=Pmd2[1]\nAcs1[0]=shadow.fx\nPmd3=branch.fx\n"
        L"[Effect@Map(1)]\nOwner=Acs1\nPmd2[2]=target.fx\nPmd3=old-twin.fx\n";
    const std::wstring objects = L"\ufeff[Object]\nPmd1=tree.pmx\nPmd2=tree.pmx\nPmd3=tree.pmx\nAcs4=light.x\n";
    const std::wstring pages =
        L"[Effect@Map]\nOwner=Acs4\nPmd3[2]=none\nPmd1=edited-twin.fx\n"
        L"[Effect@Map(1)]\nOwner=Pmd3[1]\nAcs4[0]=none\nPmd1=none\nPmd2=new-object.fx\n";
    const std::wstring live = objects + L"[Effect]\nPmd1=edited.fx\nPmd2=new.fx\n"
        L"Pmd3=none\nPmd3[0].show=true\nAcs4=light.fx\n" + pages;
    const std::wstring expectedMain = objects + L"[Effect]\nPmd1=edited.fx\nPmd2=new.fx\n"
        L"Pmd3=body.fx\nPmd3[1]=\u679d.fx\nPmd3[1].show=false\nAcs4=light.fx\n";

    const auto rows = assignment::Capture<wchar_t>(old, L"Pmd2");
    Check(rows && rows->size() == 3, "capture the model, material FX and hidden subset");
    const auto main = assignment::Merge<wchar_t>(live, L"Pmd3", *rows);
    Check(main == expectedMain + pages, "restore only the renumbered model among three instances of the same PMX");

    const auto merged = assignment::MergeOffscreen<wchar_t>(old, *main, oldIds, liveIds, model);
    Check(merged == expectedMain +
        L"[Effect@Map]\nOwner=Acs4\nPmd3[2]=target.fx\nPmd1=edited-twin.fx\n"
        L"[Effect@Map(1)]\nOwner=Pmd3[1]\nAcs4[0]=shadow.fx\nPmd1=branch.fx\nPmd2=new-object.fx\n",
        "resolve swapped page names by model material or accessory owner and rebase only their retained targets");
    auto withoutModel = liveIds;
    withoutModel.erase(L"Pmd3");
    Check(assignment::MergeOffscreen<wchar_t>(old, live, oldIds, withoutModel, model) == live,
          "a replacement at the saved ordinal and a same-source twin cannot stand in for the absent model");
}

void ModelOffscreenRegistrationHistoryText() {
    namespace assignment = mikumikustudio::native_mesh::legacy_mme_assignment_text;
    const assignment::StableObjectId model{8, 1}, neighbor{8, 2};
    const assignment::EffectObjects<char> oldIds{{"Pmd1", model}, {"Pmd2", neighbor}};
    const assignment::EffectObjects<char> liveIds{{"Pmd3", model}, {"Pmd4", neighbor}};
    const std::string before = "[Effect]\nPmd1[0]=root.fx\nPmd2=neighbor.fx\n"
        "[Effect@Layer]\nOwner=Pmd1[0]\nPmd2[1]=child.fx\n"
        "[Effect@Leaf]\nOwner=Pmd2[1]@Layer\nPmd1[1].show=false\n";
    const std::string main = "[Effect]\nPmd3[0]=root.fx\nPmd4=neighbor.fx\n";
    const std::string layer = "[Effect@Layer(1)]\nOwner=Pmd3[0]\nPmd4[1]=child.fx\n";
    const std::string leaf = "[Effect@Leaf(2)]\nOwner=Pmd4[1]@Layer(1)\nPmd3[1].show=false\n";

    const auto check = [&](const std::string& saved, const std::string& live,
                           const assignment::EffectObjects<char>& currentIds, bool expected, const char* why) {
        assignment::OffscreenRegistration progress{0, !expected};
        const auto merged = assignment::MergeOffscreen<char>(saved, live, oldIds, currentIds, model, &progress);
        Check(merged == live && progress.awaiting == expected, why);
    };
    check(before, main, liveIds, true, "wait for a restored PMX material's root page before the first registration");
    check(before, main + layer, liveIds, true, "wait for a child page declared by the restored parent material binding");
    check(before, main + layer + leaf, liveIds, false, "finish when both renumbered levels and their rows are present");
    check(before, "[Effect]\nPmd3[0]=different.fx\nPmd4=neighbor.fx\n", liveIds, false,
          "a different defining material effect cannot register the saved root");
    check(before, main + layer + "[Effect@Layer(2)]\nOwner=Pmd3[0]\nPmd4[1]=child.fx\n", liveIds, false,
          "two live pages with the same structural owner make the parent and its descendants ambiguous");
    check(before, main + layer + layer, liveIds, false,
          "duplicate live headings cannot be resolved by waiting for registration");
    const assignment::EffectObjects<char> onlyModel{{"Pmd3", model}};
    check(before, "[Effect]\nPmd3[0]=root.fx\n[Effect@Layer]\nOwner=Pmd3[0]\n", onlyModel, false,
          "the child belonging to a retired model cannot register");
    check("[Effect]\nPmd2=neighbor.fx\n[Effect@Other]\nOwner=Pmd2\nPmd2.show=false\n", main, liveIds, false,
          "an absent neighboring page without a captured row for the restored PMX needs no registration");
    check("[Effect]\nPmd2=neighbor.fx\n[Effect@Other]\nOwner=Pmd2\nPmd1[0].show=false\n", main, liveIds, true,
          "wait for an external owner's page with a hidden material on the restored PMX");
    check("[Effect]\nPmd1[0]=none\n[Effect@Unpinned]\nOwner=Pmd1[0]\nPmd2.show=false\n",
          "[Effect]\nPmd3[0]=none\n", liveIds, false, "an implicit FX cannot prove a missing page will register");
    check("[Effect]\nPmd1[0]=main_default\n[Effect@Unpinned]\nOwner=Pmd1[0]\nPmd2.show=false\n",
          "[Effect]\nPmd3[0]=main_default\n", liveIds, false, "main_default is not a declaring FX path");
}

void DeepModelOffscreenHistoryText() {
    namespace assignment = mikumikustudio::native_mesh::legacy_mme_assignment_text;
    const assignment::StableObjectId model{9, 1};
    const assignment::EffectObjects<char> oldIds{{"Pmd1", model}}, liveIds{{"Pmd5", model}};
    constexpr std::size_t depth = 12;
    const auto page = [](std::size_t level, const std::string& owner) {
        const auto parent = level ? "@Layer" + std::to_string(level - 1) : std::string{};
        return "[Effect@Layer" + std::to_string(level) + "]\nOwner=" + owner + "[1]" + parent + "\n";
    };
    const auto row = [depth](std::size_t level, const std::string& owner) {
        if (level + 1 == depth) return owner + "[1].show=false\n";
        return owner + "[1]=layer" + std::to_string(level + 1) + ".fx\n";
    };
    std::string saved = "[Effect]\nPmd1[1]=layer0.fx\n";
    for (std::size_t level = 0; level < depth; ++level)
        saved += page(level, "Pmd1") + row(level, "Pmd1");

    std::string live = "[Effect]\nPmd5[1]=layer0.fx\n";
    assignment::OffscreenRegistration progress;
    const auto merge = [&] { return assignment::MergeOffscreen<char>(saved, live, oldIds, liveIds, model, &progress); };
    for (std::size_t level = 0; level < depth; ++level) {
        const auto pending = merge();
        Check(pending == live && progress.awaiting && progress.matched == level,
              "restored material is ready for its next registration round");
        live += page(level, "Pmd5");
        const auto changed = merge();
        live += row(level, "Pmd5");
        Check(changed == live && progress.matched == level + 1,
              "each newly registered page receives the saved binding that defines its child");
    }
    const auto done = merge();
    Check(done == live && !progress.awaiting && progress.matched == depth,
          "twelve registered model material passes converge after restoring the final hidden row");
}

void ForeignDirectoryResourceResolution(const fs::path& root) {
    const auto savedCwd = fs::current_path();
    struct RestoreCwd {
        fs::path path;
        ~RestoreCwd() { std::error_code ec; fs::current_path(path, ec); }
    } restore{savedCwd};

    const auto scratch = root / L"foreign_dir_resource_probe";
    std::error_code ec;
    fs::remove_all(scratch, ec);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { std::error_code e; fs::remove_all(path, e); }
    } cleanup{scratch};

    // 1. Shift-JIS (CP932) directory spelling passed to SetCurrentDirectoryA
    //    (matching MME FUN_18000ea80: _chdir(fx_dir) -> _fullpath("curve0.png") -> _access_s).
    const auto sjisDir = scratch / L"PostMovie\u6539\u5909" / L"\u30C6\u30B9\u30C8";
    fs::create_directories(sjisDir);
    const auto curveFile = sjisDir / L"curve0.png";
    { std::ofstream out(curveFile, std::ios::binary); out << "png"; }

    std::string sjisBytes;
    if (text_encoding::EncodeExact(sjisDir.c_str(), 932u, sjisBytes)) {
        Check(EffectSetCurrentDirectoryA(sjisBytes.c_str()) != FALSE,
              "SetCurrentDirectoryA accepts CP932 effect directory");
        Check(_wcsicmp(fs::current_path().c_str(), sjisDir.c_str()) == 0,
              "CWD switched to actual CP932 Unicode directory");
        char resolved[1024]{};
        const DWORD n = EffectFullPathNameA("curve0.png", DWORD(sizeof(resolved)), resolved, nullptr);
        Check(n > 0 && n < sizeof(resolved), "GetFullPathNameA resolves relative texture in CP932 directory");
        Check(EffectFileAttributes(resolved) != INVALID_FILE_ATTRIBUTES,
              "GetFileAttributesA finds relative texture resolved from CP932 directory");
        wchar_t wide[1024]{};
        const int wn = DecodeEffectPath(CP_ACP, 0, resolved, -1, wide, int(std::size(wide)));
        Check(wn > 0 && _wcsicmp(wide, curveFile.c_str()) == 0,
              "MultiByteToWideChar decodes relative texture path to exact Unicode file");
        fs::current_path(savedCwd);
    }

    // 2. Non-ACP Unicode directory (e.g. Hangul/Greek outside CP932/CP936/CP1252):
    //    GetCurrentDirectoryA returns UTF-8, GetFullPathNameA preserves UTF-8 for
    //    ASCII relative files, and SetCurrentDirectoryA restores the UTF-8 directory.
    const auto unicodeDir = scratch / L"PostMovie_\uD55C\uAE00_\u03A9";
    fs::create_directories(unicodeDir);
    const auto maskFile = unicodeDir / L"mask.png";
    { std::ofstream out(maskFile, std::ios::binary); out << "png"; }

    std::string utf8Dir;
    Check(text_encoding::EncodeExact(unicodeDir.c_str(), CP_UTF8, utf8Dir), "UTF-8 encode unicode dir");
    Check(EffectSetCurrentDirectoryA(utf8Dir.c_str()) != FALSE,
          "SetCurrentDirectoryA accepts UTF-8 effect directory");
    Check(_wcsicmp(fs::current_path().c_str(), unicodeDir.c_str()) == 0,
          "CWD switched to non-ACP Unicode directory");
    const DWORD needed = EffectCurrentDirectoryA(0, nullptr);
    Check(needed > 1, "GetCurrentDirectoryA reports required UTF-8 buffer size");
    std::string cwdBuf(needed, '\0');
    const DWORD got = EffectCurrentDirectoryA(needed, cwdBuf.data());
    Check(got == needed - 1 && cwdBuf.find('?') == std::string::npos,
          "GetCurrentDirectoryA preserves non-ACP CWD without '?' loss");
    char resolvedMask[1024]{};
    const DWORD mn = EffectFullPathNameA("mask.png", DWORD(sizeof(resolvedMask)), resolvedMask, nullptr);
    Check(mn > 0 && mn < sizeof(resolvedMask) && std::strchr(resolvedMask, '?') == nullptr,
          "GetFullPathNameA preserves non-ACP CWD for ASCII relative texture");
    Check(EffectFileAttributes(resolvedMask) != INVALID_FILE_ATTRIBUTES,
          "GetFileAttributesA finds ASCII texture inside non-ACP directory");
    fs::current_path(savedCwd);
    Check(EffectSetCurrentDirectoryA(cwdBuf.c_str()) != FALSE &&
          _wcsicmp(fs::current_path().c_str(), unicodeDir.c_str()) == 0,
          "SetCurrentDirectoryA restores UTF-8 CWD returned by GetCurrentDirectoryA");
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const auto root = ExecutableDirectory(); const auto cwd = fs::current_path();
    Check(!GetModuleHandleW(L"MMEffect.dll") && !GetModuleHandleW(L"MMHack.dll"), "no third-party MME module loaded");
    BakedMeshEffectAssignmentText();
    AccessoryAssignmentHistoryText();
    AccessoryOffscreenAssignmentHistoryText();
    ModelAssignmentHistoryText();
    ModelOffscreenRegistrationHistoryText();
    DeepModelOffscreenHistoryText();
    if (argc == 2 && std::strcmp(argv[1], "--assignment-history-text") == 0) {
        std::printf("PASS MME assignment history text: %u checks\n", checks);
        return 0;
    }
    if (argc == 2 && std::strcmp(argv[1], "--japanese-path-encoding") == 0) {
        std::printf("Effect path regression: ACP=%u\n", GetACP());
        Check(GetACP() == 932, "locale runner selected actual process ACP 932");
        JapaneseAssignmentPaths(root);
        std::printf("PASS Japanese effect path compatibility: %u checks\n", checks);
        return 0;
    }
    if (argc == 2 && std::strcmp(argv[1], "--tagged-path-encoding") == 0) {
        ProjectFilenameEncoding();
        TaggedPathEncoding(root);
        std::printf("PASS tagged legacy path encoding: %u checks\n", checks);
        return 0;
    }
    if (argc == 2 && std::strcmp(argv[1], "--project-filename-encoding") == 0) {
        ProjectFilenameEncoding();
        std::printf("PASS parent-only legacy filename projection: %u checks\n", checks);
        return 0;
    }
    ProjectFilenameEncoding(); TaggedPathEncoding(root);
    ProjectSuffixPaths(root); ProjectNotificationAliases(root);
    AssignmentPaths(root); CompilerDiagnostics(root);
    FullPathNameCompatibility(root); FullPathNameLosslessEncoding(root);
    FullPathNameUtf8SourceAndRecovery(root); FullPathNameDirectUtf8(root);
    FullPathNameAcpSourcePriority(root); JapaneseAssignmentPaths(root);
    ProjectRelocationPaths(root);
    ForeignDirectoryResourceResolution(root);
    ImportScope(); ModuleFileNameForwarding(); LongManagedPreferences(root);
    fs::current_path(cwd);
    Check(!GetModuleHandleW(L"MMEffect.dll") && !GetModuleHandleW(L"MMHack.dll"), "tests did not load optional third-party DLLs");
    std::printf("PASS effect path compatibility: %u checks\n", checks);
}
