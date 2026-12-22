#include <Windows.h>
#include <mms/scene.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

// Only public native scene reads and public Facade exports are used here.
static_assert(sizeof(MmsSceneApiV1) == 112 && offsetof(MmsSceneApiV1, readName) == 88 &&
    offsetof(MmsSceneApiV1,readSourcePath)==96 && sizeof(MmsSceneSourcePathInfoV1)==16);
static_assert(sizeof(MmsSceneNameQueryV1) == 64 && sizeof(MmsSceneNameInfoV1) == 32);
namespace {
constexpr wchar_t windowClass[] = L"MMS.SceneName.Probe";
constexpr wchar_t readMessage[] = L"MMS.SceneName.Read.v1";
constexpr wchar_t propertyPrefix[] = L"MMS.SceneName.";
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
template<class T> bool Valid(const T& v) { return v.h.size == sizeof(T) && v.h.major == 1 && !v.h.minor; }
bool Same(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
bool Same(MmsObjectRef a, MmsObjectRef b) { return Same(a.id, b.id) && a.generation == b.generation; }
bool Empty(MmsId a) { return !a.lo && !a.hi; }
template<class F> MmsResult Boundary(F&& f) noexcept {
    try { return f(); } catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
    catch (...) { return MMS_E_FAILED; }
}
void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
std::wstring Wide(const std::string& value, unsigned page = CP_UTF8) {
    if (value.empty()) return {};
    const auto flags = page == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
    const int size = MultiByteToWideChar(page, flags, value.data(), int(value.size()), nullptr, 0);
    Check(size > 0, "text decode");
    std::wstring result(size, 0);
    Check(MultiByteToWideChar(page, flags, value.data(), int(value.size()), result.data(), size) == size, "text copy");
    return result;
}
void Set(HWND window, const wchar_t* name, std::uint64_t value) {
    wchar_t key[100]{}; swprintf_s(key, L"%s%s", propertyPrefix, name);
    if (value) Check(SetPropW(window, key, reinterpret_cast<HANDLE>(std::uintptr_t(value))) != FALSE, "property");
    else RemovePropW(window, key);
}
void Clear(HWND window) noexcept {
    if (!window) return;
    for (auto name : {L"Status", L"Checks", L"Generation", L"ModelIdLo", L"ModelIdHi", L"StaleRejected", L"GeneratedProxyVerified", L"NativeSourcePathVerified"}) {
        wchar_t key[100]{}; swprintf_s(key, L"%s%s", propertyPrefix, name); RemovePropW(window, key);
    }
}
struct ModelObservation {
    MmsResult describe = MMS_E_NOT_READY, read = MMS_E_NOT_READY;
    bool described = false, rowRead = false;
    MmsSceneObjectListV1 list{};
    MmsObjectRef object{};
};
struct Probe {
    MmsHostV1 host{};
    MmsSceneApiV1 scene{};
    DWORD thread = GetCurrentThreadId();
    HMODULE module = nullptr;
    HWND window = nullptr;
    UINT message = 0;
    bool registered = false, started = false, closing = false, busy = false;
    bool filenameDiagnosticLogged = false;
    unsigned checks = 0;
    MmsObjectRef original{}, previous{};
    std::vector<MmsId> originalElements;
    ModelObservation stage5Model;
    std::array<char, 960> stage5Pending{};
};
void Assert(Probe& p, bool ok, const char* message) { ++p.checks; Check(ok, message); }
void Log(Probe& p, const char* message) {
    if (p.host.log) p.host.log(p.host.context, 1, {message, std::strlen(message)});
}
void Stage5Pending(Probe& p, const char* reason, MmsObjectRef object, MmsResult result,
                   unsigned index = UINT32_MAX, unsigned language = UINT32_MAX, std::uint32_t alias = 0) noexcept {
    try {
        MmsSceneSourcePathInfoV1 source{Header<MmsSceneSourcePathInfoV1>()};
        const bool sourceCalled = !Empty(object.id) && object.generation && p.scene.readSourcePath;
        MmsResult sourceResult = MMS_E_NOT_READY;
        if (sourceCalled) sourceResult = Boundary([&] {
            return p.scene.readSourcePath(p.scene.context, object, &source, nullptr, 0);
        });
        const auto& model = p.stage5Model;
        char line[960]{};
        std::snprintf(line, sizeof(line),
            "scene-name-probe stage=5 pending reason=%s result=%d object=%016llx:%016llx generation=%llu "
            "previousObject=%016llx:%016llx previousGeneration=%llu "
            "modelDescribeCalled=%u modelDescribe=%d modelReadCalled=%u modelRead=%d listRevision=%llu models=%u accessories=%u "
            "sourceCalled=%u sourceResult=%d sourceHeader=%u/%u.%u sourceUtf8Bytes=%llu alias=%u index=%u language=%u",
            reason, int(result), static_cast<unsigned long long>(object.id.hi), static_cast<unsigned long long>(object.id.lo),
            static_cast<unsigned long long>(object.generation), static_cast<unsigned long long>(p.previous.id.hi),
            static_cast<unsigned long long>(p.previous.id.lo), static_cast<unsigned long long>(p.previous.generation),
            unsigned(model.described), int(model.describe), unsigned(model.rowRead), int(model.read),
            static_cast<unsigned long long>(model.list.revision), model.list.models, model.list.accessories,
            unsigned(sourceCalled), int(sourceResult), source.h.size, unsigned(source.h.major), unsigned(source.h.minor),
            static_cast<unsigned long long>(source.utf8Bytes), alias, index, language);
        if (std::strcmp(line, p.stage5Pending.data()) != 0) {
            strcpy_s(p.stage5Pending.data(), p.stage5Pending.size(), line);
            Log(p, line);
        }
    } catch (...) { /* Diagnostics cannot alter admission or pending results. */ }
}
void FilenameDiagnostic(Probe& p) {
    if (p.filenameDiagnosticLogged || !GetEnvironmentVariableW(L"MMS_TEST_FILENAME_DIAGNOSTIC", nullptr, 0)) return;
    const auto facade = GetModuleHandleW(L"MMDFacade.dll");
    using Filename = char*(__cdecl*)(int);
    const auto query = reinterpret_cast<Filename>(facade ? GetProcAddress(facade, "ExpGetPmdFilename") : nullptr);
    Check(query != nullptr, "filename diagnostic export missing");
    const char* value = query(0);
    const auto length = value ? strnlen_s(value, 256) : 0;
    constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    for (size_t i=0; i<length; ++i) {
        const auto byte = static_cast<unsigned char>(value[i]);
        hex.push_back(digits[byte>>4]); hex.push_back(digits[byte&15]);
    }
    char prefix[180]{};
    std::snprintf(prefix,sizeof(prefix),"legacy-filename-diagnostic acp=%u null=%u bytes=%zu unterminated=%u hex=",
        GetACP(),value?0u:1u,length,length==256?1u:0u);
    Log(p,(prefix+hex).c_str());
    p.filenameDiagnosticLogged=true;
}
void NameFailure(Probe& p, const char* operation, const MmsSceneNameQueryV1& query,
                 MmsResult actual, MmsResult expected, const MmsSceneNameInfoV1& info) {
    char line[640]{};
    std::snprintf(line, sizeof(line),
        "scene-name-probe name-failure operation=%s kind=%u index=%u language=%u form=%u result=%d expected=%d "
        "object=%016llx:%016llx generation=%llu expectedElement=%016llx:%016llx "
        "infoHeader=%u/%u.%u element=%016llx:%016llx utf8Bytes=%llu",
        operation, query.kind, query.index, query.language, query.form, int(actual), int(expected),
        static_cast<unsigned long long>(query.object.id.hi), static_cast<unsigned long long>(query.object.id.lo),
        static_cast<unsigned long long>(query.object.generation),
        static_cast<unsigned long long>(query.expectedElement.hi), static_cast<unsigned long long>(query.expectedElement.lo),
        info.h.size, unsigned(info.h.major), unsigned(info.h.minor),
        static_cast<unsigned long long>(info.element.hi), static_cast<unsigned long long>(info.element.lo),
        static_cast<unsigned long long>(info.utf8Bytes));
    Log(p, line);
}
MmsResult Model(Probe& p, bool present, MmsObjectRef& out, ModelObservation* observation = nullptr) {
    MmsSceneObjectListV1 list{Header<MmsSceneObjectListV1>()};
    const auto described = p.scene.describeLiveObjects(p.scene.context, &list);
    if (observation) { observation->described = true; observation->describe = described; observation->list = list; }
    if (described) return described;
    Assert(p, Valid(list) && list.revision && !list.accessories, "fixture object list");
    if (list.models != (present ? 1u : 0u)) return MMS_E_NOT_READY;
    if (!present) { out = {}; return MMS_OK; }
    MmsSceneLiveObjectV1 model{};
    const auto read = p.scene.readLiveObjects(p.scene.context, list.revision, MMS_OBJECT_MODEL, 0, 1, &model);
    if (observation) { observation->rowRead = true; observation->read = read; observation->object = model.object; }
    if (read) return read;
    Assert(p, Valid(model) && model.kind == MMS_OBJECT_MODEL && model.boneCount == 2 &&
        !Empty(model.object.id) && model.object.generation, "fixture native model");
    out = model.object; return MMS_OK;
}
std::string Name(Probe& p, MmsObjectRef object, unsigned kind, unsigned index,
                 unsigned language, unsigned form, MmsId& element) {
    MmsSceneNameQueryV1 query{Header<MmsSceneNameQueryV1>(), object, {}, kind, index, language, form};
    MmsSceneNameInfoV1 info{Header<MmsSceneNameInfoV1>()};
    const auto described = p.scene.readName(p.scene.context, &query, &info, nullptr, 0);
    if (described != MMS_OK) NameFailure(p, "describe", query, described, MMS_OK, info);
    Assert(p, described == MMS_OK, "name describe");
    const bool validInfo = Valid(info) && info.utf8Bytes <= MMS_SCENE_NAME_MAX_UTF8_BYTES;
    if (!validInfo) NameFailure(p, "describe-metadata", query, described, MMS_OK, info);
    Assert(p, validInfo, "name info");
    const bool validElement = kind == MMS_SCENE_NAME_RENDER_MATERIAL ? Empty(info.element) : !Empty(info.element);
    if (!validElement) NameFailure(p, "describe-element", query, described, MMS_OK, info);
    Assert(p, validElement, "name element identity");
    element = info.element;
    query.expectedElement = element;
    std::vector<char> buffer(size_t(info.utf8Bytes) + 3, char(0x5a));
    const auto original = info;
    const auto shortCopy = p.scene.readName(p.scene.context, &query, &info, buffer.data(), original.utf8Bytes);
    if (shortCopy != MMS_E_MEMORY) NameFailure(p, "short-copy", query, shortCopy, MMS_E_MEMORY, info);
    Assert(p, shortCopy == MMS_E_MEMORY, "insufficient capacity not rejected");
    const bool shortGuards = !std::memcmp(&info, &original, sizeof(info)) &&
        std::all_of(buffer.begin(), buffer.end(), [](char c) { return c == char(0x5a); });
    if (!shortGuards) NameFailure(p, "short-copy-canary", query, shortCopy, MMS_E_MEMORY, info);
    Assert(p, shortGuards, "capacity failure changed output");
    const auto copied = p.scene.readName(p.scene.context, &query, &info, buffer.data(), original.utf8Bytes + 1);
    if (copied != MMS_OK) NameFailure(p, "copy", query, copied, MMS_OK, info);
    Assert(p, copied == MMS_OK, "name copy");
    const bool copyGuards = !std::memcmp(&info, &original, sizeof(info)) &&
        buffer[size_t(original.utf8Bytes)] == 0 && buffer[size_t(original.utf8Bytes) + 1] == char(0x5a);
    if (!copyGuards) NameFailure(p, "copy-canary", query, copied, MMS_OK, info);
    Assert(p, copyGuards, "name copy guards");
    return {buffer.data(), size_t(info.utf8Bytes)};
}
void Reject(Probe& p, MmsSceneNameQueryV1 query, MmsResult expected) {
    MmsSceneNameInfoV1 out{Header<MmsSceneNameInfoV1>(), {0x123, 0x456}, 0x789};
    const auto before = out;
    std::array<char, 64> bytes; bytes.fill(char(0x6b));
    const auto result = p.scene.readName(p.scene.context, &query, &out, bytes.data(), bytes.size());
    if (result != expected) NameFailure(p, "reject", query, result, expected, out);
    Assert(p, result == expected, "name rejection status");
    const bool guards = !std::memcmp(&before, &out, sizeof(out)) &&
        std::all_of(bytes.begin(), bytes.end(), [](char c) { return c == char(0x6b); });
    if (!guards) NameFailure(p, "reject-canary", query, result, expected, out);
    Assert(p, guards, "rejected name changed output");
}
void SourcePath(Probe& p,MmsObjectRef object) {
    MmsSceneSourcePathInfoV1 info{Header<MmsSceneSourcePathInfoV1>()};
    const auto described=p.scene.readSourcePath(p.scene.context,object,&info,nullptr,0);
    if(described!=MMS_OK) {
        char line[160]{};std::snprintf(line,sizeof(line),"source-path-failure describe result=%d generation=%llu",int(described),
            static_cast<unsigned long long>(object.generation));Log(p,line);
    }
    Assert(p,described==MMS_OK && Valid(info) && info.utf8Bytes<=MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES,"source path describe");
    const auto before=info;
    std::vector<char> bytes(size_t(info.utf8Bytes)+2,char(0x5b));
    Assert(p,p.scene.readSourcePath(p.scene.context,object,&info,bytes.data(),info.utf8Bytes)==MMS_E_MEMORY,"source path short buffer");
    Assert(p,!std::memcmp(&before,&info,sizeof(info)) && std::all_of(bytes.begin(),bytes.end(),[](char x){return x==char(0x5b);}),"source path short buffer changed output");
    Assert(p,p.scene.readSourcePath(p.scene.context,object,&info,bytes.data(),before.utf8Bytes+1)==MMS_OK,"source path copy");
    Assert(p,!std::memcmp(&before,&info,sizeof(info)) && bytes[size_t(info.utf8Bytes)]==0 && bytes.back()==char(0x5b),"source path copy canary");
    const DWORD required=GetEnvironmentVariableW(L"MMS_TEST_EXPECTED_SOURCE_PATH",nullptr,0);
    Assert(p,required>1,"independent source path fixture missing");
    std::vector<wchar_t> expected(required);
    Assert(p,GetEnvironmentVariableW(L"MMS_TEST_EXPECTED_SOURCE_PATH",expected.data(),required)==required-1,"source path fixture read");
    const auto actual=Wide({bytes.data(),size_t(info.utf8Bytes)});
    Assert(p,CompareStringOrdinal(actual.c_str(),-1,expected.data(),-1,TRUE)==CSTR_EQUAL,"native source path differs from actual ordinary fixture");
    Set(p.window,L"NativeSourcePathVerified",1);
}
void Stale(Probe& p, MmsObjectRef object) {
    MmsSceneNameQueryV1 query{Header<MmsSceneNameQueryV1>(), object, {}, MMS_SCENE_NAME_BONE, 0,
        MMS_SCENE_NAME_PRIMARY, MMS_SCENE_NAME_RAW};
    MmsSceneNameInfoV1 info{Header<MmsSceneNameInfoV1>(), {0xabc, 0xdef}, 0x12};
    const auto before = info;
    char bytes[32]; std::memset(bytes, 0x4c, sizeof(bytes));
    const auto result = p.scene.readName(p.scene.context, &query, &info, bytes, sizeof(bytes));
    const bool rejected = (result == MMS_E_STALE || result == MMS_E_NOT_FOUND) &&
        !std::memcmp(&info, &before, sizeof(info)) &&
        std::all_of(std::begin(bytes), std::end(bytes), [](char c) { return c == char(0x4c); });
    if (!rejected) NameFailure(p, "retired-object-allows-stale-or-not-found", query, result, MMS_E_STALE, info);
    Assert(p, rejected, "retired object name was accepted");
    MmsSceneSourcePathInfoV1 path{Header<MmsSceneSourcePathInfoV1>(),0x123};
    const auto pathBefore=path;
    const auto pathResult=p.scene.readSourcePath(p.scene.context,object,&path,bytes,sizeof(bytes));
    Assert(p,(pathResult==MMS_E_STALE || pathResult==MMS_E_NOT_FOUND) && !std::memcmp(&path,&pathBefore,sizeof(path)) &&
        std::all_of(std::begin(bytes),std::end(bytes),[](char c){return c==char(0x4c);}),"retired source path was accepted or changed output");
}
void RejectOldTable(Probe& p) {
    std::array<unsigned char, sizeof(MmsSceneApiV1) + 32> bytes; bytes.fill(0xa5);
    constexpr char service[] = "mms.scene";
    Assert(p, p.host.queryService(p.host.context, {service, sizeof(service)-1}, 1, 0, 88, bytes.data()) == MMS_E_ARGUMENT,
        "old scene prefix accepted");
    Assert(p, std::all_of(bytes.begin(), bytes.end(), [](unsigned char c) { return c == 0xa5; }), "old scene prefix wrote output");
    Assert(p,p.host.queryService(p.host.context,{service,sizeof(service)-1},1,0,104,bytes.data())==MMS_E_ARGUMENT,"old104 scene prefix accepted");
    Assert(p,std::all_of(bytes.begin(),bytes.end(),[](unsigned char c){return c==0xa5;}),"old104 scene prefix changed output");
    Assert(p,p.host.queryService(p.host.context,{service,sizeof(service)-1},1,0,96,bytes.data())==MMS_E_ARGUMENT,"old96 scene prefix accepted");
    Assert(p,std::all_of(bytes.begin(),bytes.end(),[](unsigned char c){return c==0xa5;}),"old96 scene prefix changed output");
}
struct Expected { unsigned kind, index; std::string primary, alternate; };
std::vector<Expected> FixtureNames() {
    return {{MMS_SCENE_NAME_OBJECT, 0, u8"名前APIモデル🙂", "Native Name Model"},
        {MMS_SCENE_NAME_BONE, 0, u8"名前骨あ", "NameBoneAlpha"},
        {MMS_SCENE_NAME_BONE, 1, u8"名前骨い🙂", "NameBoneBeta"},
        {MMS_SCENE_NAME_MORPH, 0, u8"名前表情あ", "NameMorphAlpha"},
        {MMS_SCENE_NAME_MATERIAL, 0, u8"名前材質あ🙂", "NameMaterialAlpha"},
        {MMS_SCENE_NAME_MATERIAL, 1, "", ""},
        {MMS_SCENE_NAME_MATERIAL, 2, u8"長い材質_" + [] { std::string s; for (int i=0;i<600;++i) s += u8"名"; return s; }() + u8"🙂",
            "LongMaterial_" + std::string(600, 'x')}};
}
MmsResult CheckLegacy(Probe& p, const std::vector<Expected>& expected, MmsObjectRef object, bool diagnose) {
    FilenameDiagnostic(p);
    const auto module = GetModuleHandleW(L"MMDFacade.dll");
    using Id = std::uint32_t(__cdecl*)(int);
    using Name = char*(__cdecl*)(int, int);
    using Material = const wchar_t*(WINAPI*)(std::uint64_t, std::uint32_t, int);
    const auto id = reinterpret_cast<Id>(module ? GetProcAddress(module, "ExpGetPmdID") : nullptr);
    const auto bone = reinterpret_cast<Name>(module ? GetProcAddress(module, "ExpGetPmdBoneName") : nullptr);
    const auto morph = reinterpret_cast<Name>(module ? GetProcAddress(module, "ExpGetPmdMorphName") : nullptr);
    const auto material = reinterpret_cast<Material>(module ? GetProcAddress(module, "GetMaterialName") : nullptr);
    Assert(p, id && bone && morph && material, "Facade legacy exports missing");
    const auto alias = id(0); Assert(p, alias != 0, "Facade model ID missing");
    // These two names fit CP932; lossless full Unicode is tested by readName.
    const auto* boneText = bone(0, 0);
    Assert(p, boneText && Wide(boneText, 932) == Wide(expected[1].primary), "legacy bone identity name changed");
    const auto* morphText = morph(0, 0);
    Assert(p, morphText && Wide(morphText, 932) == Wide(expected[3].primary), "legacy morph identity name changed");
    for (unsigned index = 0; index < 3; ++index) for (unsigned english = 0; english < 2; ++english) {
        const auto& row = expected[4 + index];
        const auto wanted = Wide(english ? row.alternate : row.primary);
        const auto* text = material(alias, index, english);
        if (!text && !wanted.empty()) {
            if (diagnose) Stage5Pending(p, "legacy-source-material-null", object, MMS_E_NOT_READY, index, english, alias);
            return MMS_E_NOT_READY; // MME registers resources on a real render.
        }
        Assert(p, (text ? std::wstring(text) : std::wstring()) == wanted, "Facade material display name differs");
    }
    return MMS_OK;
}
MmsResult CheckGeneratedProxy(Probe& p, MmsObjectRef object) {
    // The authored PMX has only three source materials. An index-three name
    // can therefore come only from the actual current render proxy, not the
    // canonical-material fallback used by the ordinary source-name checks.
    MmsSceneNameQueryV1 query{Header<MmsSceneNameQueryV1>(), object, {},
        MMS_SCENE_NAME_MATERIAL, 3, MMS_SCENE_NAME_PRIMARY, MMS_SCENE_NAME_RAW};
    Reject(p, query, MMS_E_NOT_FOUND);
    query.kind = MMS_SCENE_NAME_RENDER_MATERIAL;
    query.expectedElement = {0xfeed, 0xbeef};
    Reject(p, query, MMS_E_UNSUPPORTED);
    query.expectedElement = {};
    MmsSceneNameInfoV1 info{Header<MmsSceneNameInfoV1>(), {0x123, 0x456}, 0x789};
    const auto before = info;
    const auto ready = p.scene.readName(p.scene.context, &query, &info, nullptr, 0);
    if (ready == MMS_E_NOT_FOUND || ready == MMS_E_NOT_READY) {
        // A normal repaint may not have consumed the newly reopened cache.
        // Keep the exact text/identity assertions below; only this explicit
        // read-only readiness query can defer the generated-material stage.
        const bool unchanged = !std::memcmp(&info, &before, sizeof(info));
        if (!unchanged) NameFailure(p, "generated-readiness-canary", query, ready, ready, info);
        Assert(p, unchanged, "pending generated proxy changed name output");
        Stage5Pending(p, "generated-native-render-material", object, ready, 3, MMS_SCENE_NAME_PRIMARY);
        return MMS_E_NOT_READY;
    }
    if (ready != MMS_OK) NameFailure(p, "generated-readiness", query, ready, MMS_OK, info);
    const bool validReadyInfo = ready == MMS_OK && Valid(info) && Empty(info.element) && info.utf8Bytes == 7;
    if (!validReadyInfo) NameFailure(p, "generated-readiness-info", query, ready, MMS_OK, info);
    Assert(p, validReadyInfo, "generated proxy name metadata differs");
    for (unsigned language = 0; language < 3; ++language) for (unsigned form = 0; form < 2; ++form) {
        MmsId element{};
        const auto value = Name(p, object, MMS_SCENE_NAME_RENDER_MATERIAL, 3, language, form, element);
        Assert(p, Empty(element) && value == "baked:3", "generated render material name differs");
    }
    const auto module = GetModuleHandleW(L"MMDFacade.dll");
    using Id = std::uint32_t(__cdecl*)(int);
    using Material = const wchar_t*(WINAPI*)(std::uint64_t, std::uint32_t, int);
    const auto id = reinterpret_cast<Id>(module ? GetProcAddress(module, "ExpGetPmdID") : nullptr);
    const auto material = reinterpret_cast<Material>(module ? GetProcAddress(module, "GetMaterialName") : nullptr);
    Assert(p, id && material, "generated material Facade exports missing");
    const auto alias = id(0);
    Assert(p, alias != 0, "generated material Facade model ID missing");
    for (int alternate = 0; alternate < 2; ++alternate) {
        const auto* label = material(alias, 3, alternate);
        if (!label) {
            Stage5Pending(p, "generated-legacy-render-material-null", object, MMS_E_NOT_READY, 3, unsigned(alternate), alias);
            return MMS_E_NOT_READY; // Wait for real MME resource registration.
        }
        Assert(p, std::wcscmp(label, L"baked:3") == 0, "Facade generated material name differs");
    }
    return MMS_OK;
}
MmsResult Read(Probe& p, unsigned stage) noexcept {
    return Boundary([&]() -> MmsResult {
      try {
        if (GetCurrentThreadId() != p.thread) return MMS_E_THREAD;
        if (p.closing || !p.started) return MMS_E_NOT_READY;
        if (p.busy) return MMS_E_BUSY;
        p.busy = true; struct Guard { bool& v; ~Guard() { v=false; } } guard{p.busy};
        Clear(p.window);
        RejectOldTable(p);
        MmsObjectRef object{};
        if (stage == 0 || stage == 2) {
            if (auto result = Model(p, false, object)) return result;
            if (stage == 2) { Assert(p, !Empty(p.original.id), "missing original model"); Stale(p, p.original); Set(p.window, L"StaleRejected", 1); }
        } else if (stage == 1 || stage == 3 || stage == 4 || stage == 5) {
            if (stage == 5) p.stage5Model = {};
            if (auto result = Model(p, true, object, stage == 5 ? &p.stage5Model : nullptr)) {
                if (stage == 5) {
                    const auto& observed = p.stage5Model;
                    const char* reason = observed.describe != MMS_OK ? "model-describe" :
                        !observed.rowRead ? "model-count" : "model-read";
                    Stage5Pending(p, reason, observed.object, result);
                }
                return result;
            }
            if (stage != 1 && Same(object, p.previous)) {
                if (stage == 5) Stage5Pending(p, "same-generation", object, MMS_E_NOT_READY);
                return MMS_E_NOT_READY;
            }
            SourcePath(p,object);
            const auto expected = FixtureNames();
            std::vector<MmsId> elements;
            for (const auto& row : expected) {
                MmsId first{};
                for (unsigned language = 0; language < 3; ++language) for (unsigned form = 0; form < 2; ++form) {
                    MmsId element{};
                    const auto value = Name(p, object, row.kind, row.index, language, form, element);
                    const auto& wanted = language == MMS_SCENE_NAME_ALTERNATE ? row.alternate : row.primary;
                    Assert(p, value == wanted, "native name differs from independent PMX fixture");
                    if (Empty(first)) first=element; else Assert(p, Same(first, element), "language or display changed element ID");
                }
                elements.push_back(first);
            }
            for (unsigned index = 0; index < 3; ++index) for (unsigned english = 0; english < 2; ++english) {
                MmsId element{};
                const auto value = Name(p, object, MMS_SCENE_NAME_RENDER_MATERIAL, index, english, MMS_SCENE_NAME_DISPLAY, element);
                Assert(p, Empty(element) && value == (english ? expected[4 + index].alternate : expected[4 + index].primary),
                    "unmodified rendered material name or ephemeral identity");
            }
            MmsSceneNameQueryV1 invalid{Header<MmsSceneNameQueryV1>(), object, {0xfeed, 0xbeef}, MMS_SCENE_NAME_BONE, 0, 0, 0};
            Reject(p, invalid, MMS_E_STALE);
            invalid.kind=MMS_SCENE_NAME_RENDER_MATERIAL; Reject(p, invalid, MMS_E_UNSUPPORTED);
            invalid.expectedElement={}; invalid.kind=99; Reject(p, invalid, MMS_E_ARGUMENT);
            invalid.kind=MMS_SCENE_NAME_BONE; invalid.index=999999; Reject(p, invalid, MMS_E_NOT_FOUND);
            invalid.index=0; invalid.form=99; Reject(p, invalid, MMS_E_ARGUMENT);
            if (auto result = CheckLegacy(p, expected, object, stage == 5)) return result;
            if (stage == 5) if (auto result = CheckGeneratedProxy(p, object)) return result;
            if (stage == 1) {
                if (!Empty(p.original.id)) Assert(p, Same(p.original, object), "initial fixture changed during readiness");
                p.original=object; p.previous=object; p.originalElements=std::move(elements);
            } else {
                Assert(p, !Empty(p.original.id) && Same(object.id, p.original.id) && object.generation != p.previous.generation,
                    "restoration/reopen did not retain logical ID and refresh generation");
                Assert(p, elements.size()==p.originalElements.size(), "element evidence count");
                for (size_t index=0;index<elements.size();++index)
                    Assert(p, Same(elements[index],p.originalElements[index]), "named element identity was not retained");
                Stale(p, p.previous); p.previous=object; Set(p.window,L"StaleRejected",1);
            }
        } else return MMS_E_ARGUMENT;
        Set(p.window,L"Checks",p.checks); Set(p.window,L"Generation",object.generation);
        Set(p.window,L"ModelIdLo",object.id.lo); Set(p.window,L"ModelIdHi",object.id.hi);
        if (stage == 5) {
            p.stage5Pending[0] = 0;
            Set(p.window,L"GeneratedProxyVerified",1);
            Log(p,"scene-name-probe generatedProxy=1 sourceMaterialCount=3 renderedMaterialIndex=3 name=baked:3 PASS");
        }
        Set(p.window,L"Status",1);
        char line[180]{}; std::snprintf(line,sizeof(line),"scene-name-probe stage=%u checks=%u generation=%llu PASS",stage,p.checks,
            static_cast<unsigned long long>(object.generation)); Log(p,line);
        return MMS_OK;
      } catch (const std::exception& error) {
        Log(p, error.what());
        throw;
      }
    });
}
LRESULT CALLBACK Window(HWND window, UINT message, WPARAM wp, LPARAM lp) noexcept {
    auto* p=reinterpret_cast<Probe*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if(message==WM_NCCREATE) {
        p=static_cast<Probe*>(reinterpret_cast<const CREATESTRUCTW*>(lp)->lpCreateParams);
        if(!p)return FALSE;
        SetLastError(0); if(!SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(p))&&GetLastError())return FALSE;
        p->window=window;
    }
    if(p&&p->message&&message==p->message)return Read(*p,unsigned(wp));
    if(message==WM_NCDESTROY) { Clear(window); SetWindowLongPtrW(window,GWLP_USERDATA,0); if(p&&p->window==window)p->window=nullptr; }
    return DefWindowProcW(window,message,wp,lp);
}
MmsResult MMS_CALL Create(const MmsHostV1* host,const MmsCreateInfoV1* info,void** out) noexcept {
    return Boundary([&]() -> MmsResult {
        if(!host||!info||!out||!host->queryService)return MMS_E_ARGUMENT;
        if(!Valid(*host)||!Valid(*info))return MMS_E_VERSION;
        auto* p=new Probe; p->host=*host; *out=p; return MMS_OK;
    });
}
MmsResult MMS_CALL Start(void* value) noexcept {
    return Boundary([&]() -> MmsResult {
        if(!value)return MMS_E_ARGUMENT;
        auto& p=*static_cast<Probe*>(value);
        if(p.thread!=GetCurrentThreadId())return MMS_E_THREAD;
        if(p.closing)return MMS_E_NOT_READY;
        if(p.started)return MMS_OK;
        constexpr char service[]="mms.scene";
        if(auto result=p.host.queryService(p.host.context,{service,sizeof(service)-1},1,0,sizeof(p.scene),&p.scene))return result;
        if(!Valid(p.scene)||!p.scene.readName||!p.scene.readSourcePath||!p.scene.describeLiveObjects||!p.scene.readLiveObjects)return MMS_E_UNSUPPORTED;
        p.message=RegisterWindowMessageW(readMessage);
        if(!p.message||!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&Window),&p.module))return MMS_E_FAILED;
        WNDCLASSEXW cls{}; cls.cbSize=sizeof(cls); cls.lpfnWndProc=Window; cls.hInstance=p.module; cls.lpszClassName=windowClass;
        if(!RegisterClassExW(&cls))return MMS_E_CONFLICT;
        p.registered=true;
        p.window=CreateWindowExW(0,windowClass,L"Native scene name observer",0,0,0,0,0,HWND_MESSAGE,nullptr,p.module,&p);
        if(!p.window)return MMS_E_FAILED;
        p.started=true; return MMS_OK;
    });
}
void MMS_CALL Event(void* value,const MmsEventV1* event) noexcept {
    if(!value||!event||!Valid(*event))return;
    auto& p=*static_cast<Probe*>(value);
    if(p.thread==GetCurrentThreadId()&&event->kind==MMS_EVENT_UI_CLOSING) {p.closing=true;Clear(p.window);}
}
MmsResult MMS_CALL Stop(void* value) noexcept {
    if(!value)return MMS_E_ARGUMENT;
    auto& p=*static_cast<Probe*>(value);
    if(p.thread!=GetCurrentThreadId())return MMS_E_THREAD;
    if(p.busy)return MMS_E_BUSY;
    p.closing=true;p.started=false;Clear(p.window);
    if(p.window&&!DestroyWindow(p.window))return MMS_E_BUSY;
    if(p.registered&&!UnregisterClassW(windowClass,p.module)&&GetLastError()!=ERROR_CLASS_DOES_NOT_EXIST)return MMS_E_BUSY;
    p.registered=false;p.scene={};return MMS_OK;
}
void MMS_CALL Destroy(void* value) noexcept {if(value&&Stop(value)==MMS_OK)delete static_cast<Probe*>(value);}
}
extern "C" MmsResult MMS_CALL MMSPluginGetApi(std::uint32_t major,std::uint32_t minor,std::uint32_t bytes,MmsPluginApiV1* out) {
    if(!out||bytes<sizeof(*out))return MMS_E_ARGUMENT;
    if(major!=1||minor)return MMS_E_VERSION;
    *out={Header<MmsPluginApiV1>(),Create,Start,Event,Stop,Destroy};return MMS_OK;
}
