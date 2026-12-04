// This fixture links the Facade bridge to fake public scene services. It does
// not create a renderer, proxy, MMDApp, Manager, window or legacy memory image.
#include "../../src/legacy_adapter/native_scene.hpp"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <functional>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
bool Same(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
bool Same(MmsObjectRef a, MmsObjectRef b) { return Same(a.id, b.id) && a.generation == b.generation; }
bool Empty(MmsId id) { return !id.lo && !id.hi; }

enum class Fault {
    None, Header, EmptySourceElement, WrongObjectElement, RenderElement,
    CopiedElement, CopiedSize, InvalidUtf8, EmbeddedNul, Terminator, Oversized
};
enum class PathFault { None, Header, HeaderSize, InvalidUtf8, EmbeddedNul, CopiedSize, Terminator, Oversized };
enum class PointFault { None, ListHeader, ListRevision, RowHeader, RowKind, RowId, RowGeneration, AccessoryBones };
struct FakeScene {
    inline static FakeScene* current = nullptr;
    inline static constexpr MmsObjectRef modelA{{101, 201}, 3}, modelB{{102, 202}, 4}, accessory{{301, 401}, 7};
    static constexpr unsigned aliasA = 0x1101, aliasB = 0x2202, aliasAccessory = 0x3303;
    FakeScene* previous = current;
    MmsHostV1 host{Header<MmsHostV1>()};
    MmsSceneApiV1 scene{Header<MmsSceneApiV1>()};
    std::vector<MmsSceneLiveObjectV1> models{
        {Header<MmsSceneLiveObjectV1>(), modelA, MMS_OBJECT_MODEL, 2},
        {Header<MmsSceneLiveObjectV1>(), modelB, MMS_OBJECT_MODEL, 2}};
    std::vector<MmsSceneLiveObjectV1> accessories{
        {Header<MmsSceneLiveObjectV1>(), accessory, MMS_OBJECT_ACCESSORY, 0}};
    std::array<unsigned, 2> modelAliases{aliasA, aliasB};
    std::array<unsigned, 1> accessoryAliases{aliasAccessory};
    std::array<unsigned, 2> modelAliasReads{};
    std::array<unsigned, 1> accessoryAliasReads{};
    int modelCountDelta = 0, accessoryCountDelta = 0;
    struct RowRead { uint32_t kind, first, count; };
    std::vector<RowRead> rowReads;
    PointFault pointFault = PointFault::None;
    uint64_t revision = 11;
    unsigned snapshots = 0, descriptions = 0, enumerations = 0, nameCalls = 0, epoch = 0;
    bool englishUi = false, emptyNames = false, faultOnlyCopy = false;
    Fault fault = Fault::None;
    MmsResult nameResult = MMS_OK;
    std::vector<MmsSceneNameQueryV1> requests;
    std::function<void(bool)> duringName;
    unsigned pathCalls = 0;
    PathFault pathFault = PathFault::None;
    bool pathFaultOnlyCopy = false;
    MmsResult pathResult = MMS_OK;
    std::string pathA = u8"D:\\模型甲😀\\日本語.pmx", pathB = u8"Z:\\模型乙🐱\\b.pmx";
    std::string accessoryPath = u8"Z:\\附件\U0001f340\\全角ＡＢＣ.x";
    std::vector<MmsObjectRef> pathRequests;
    std::function<void(bool)> duringPath;

    FakeScene() {
        current = this;
        host.context = this; host.queryService = Query;
        scene.context = this; scene.acquire = Acquire; scene.release = Release;
        scene.objects = Objects; scene.readChannel = Channel; scene.readEditorFlags = Flags;
        scene.describeLiveObjects = Describe; scene.readLiveObjects = Rows; scene.readName = Name;
        scene.readSourcePath = SourcePath;
    }
    ~FakeScene() { current = previous; }
    FakeScene(const FakeScene&) = delete;
    FakeScene& operator=(const FakeScene&) = delete;
    static MmsResult MMS_CALL Query(void* context, MmsString service, uint32_t major,
                                    uint32_t minor, uint32_t bytes, void* out) {
        auto& self = *static_cast<FakeScene*>(context);
        if (!service.data || service.bytes != 9 || std::memcmp(service.data, "mms.scene", 9) ||
            major != 1 || minor || bytes != sizeof(MmsSceneApiV1) || !out) return MMS_E_ARGUMENT;
        *static_cast<MmsSceneApiV1*>(out) = self.scene; return MMS_OK;
    }
    static MmsResult MMS_CALL Flags(void*, MmsSceneEditorFlagsV1* out) {
        if (!out) return MMS_E_ARGUMENT;
        *out = {Header<MmsSceneEditorFlagsV1>(), (UINT64_C(1) << 11) - 1, 0}; return MMS_OK;
    }
    static MmsResult MMS_CALL Acquire(void* context, const MmsSceneQueryV1*, MmsSnapshotV1*) {
        ++static_cast<FakeScene*>(context)->snapshots; return MMS_E_FAILED;
    }
    static void MMS_CALL Release(void* context, MmsHandle) { ++static_cast<FakeScene*>(context)->snapshots; }
    static MmsResult MMS_CALL Objects(void* context, MmsHandle, MmsSpan*) {
        ++static_cast<FakeScene*>(context)->snapshots; return MMS_E_FAILED;
    }
    static MmsResult MMS_CALL Channel(void* context, MmsHandle, MmsObjectRef, uint32_t, MmsSpan*) {
        ++static_cast<FakeScene*>(context)->snapshots; return MMS_E_FAILED;
    }
    static MmsResult MMS_CALL Describe(void* context, MmsSceneObjectListV1* out) {
        auto& self = *static_cast<FakeScene*>(context); ++self.descriptions;
        if (!out) return MMS_E_ARGUMENT;
        *out = {Header<MmsSceneObjectListV1>(), self.revision,
                uint32_t(self.models.size()), uint32_t(self.accessories.size())};
        if (self.pointFault == PointFault::ListHeader) ++out->h.minor;
        if (self.pointFault == PointFault::ListRevision) out->revision = 0;
        return MMS_OK;
    }
    static MmsResult MMS_CALL Rows(void* context, uint64_t revision, uint32_t kind,
                                   uint32_t first, uint32_t count, MmsSceneLiveObjectV1* out) {
        auto& self = *static_cast<FakeScene*>(context); ++self.enumerations;
        self.rowReads.push_back({kind, first, count});
        if (revision != self.revision) return MMS_E_STALE;
        if (kind != MMS_OBJECT_MODEL && kind != MMS_OBJECT_ACCESSORY) return MMS_E_ARGUMENT;
        const auto& rows = kind == MMS_OBJECT_MODEL ? self.models : self.accessories;
        if (first > rows.size() || count > rows.size() - first || (count && !out)) return MMS_E_ARGUMENT;
        for (uint32_t i = 0; i < count; ++i) {
            out[i] = rows[first + i];
            if (self.pointFault == PointFault::RowHeader) --out[i].h.size;
            if (self.pointFault == PointFault::RowKind) out[i].kind = 999;
            if (self.pointFault == PointFault::RowId) out[i].object.id = {};
            if (self.pointFault == PointFault::RowGeneration) out[i].object.generation = 0;
            if (self.pointFault == PointFault::AccessoryBones) out[i].boneCount = 1;
        }
        return MMS_OK;
    }
    bool Present(MmsObjectRef object) const {
        for (const auto& row : models) if (Same(row.object, object)) return true;
        for (const auto& row : accessories) if (Same(row.object, object)) return true;
        return false;
    }
    MmsId Element(const MmsSceneNameQueryV1& query) const {
        if (query.kind == MMS_SCENE_NAME_OBJECT) return query.object.id;
        if (query.kind == MMS_SCENE_NAME_RENDER_MATERIAL) return {};
        return {query.object.id.lo * 100 + query.kind * 10 + query.index,
                uint64_t(900 + epoch)};
    }
    std::string Text(const MmsSceneNameQueryV1& query) const {
        if (emptyNames) return {};
        const bool english = query.language == MMS_SCENE_NAME_UI ? englishUi : query.language == MMS_SCENE_NAME_ALTERNATE;
        const bool first = Same(query.object.id, modelA.id);
        std::string value;
        switch (query.kind) {
        case MMS_SCENE_NAME_OBJECT:
            value = Same(query.object.id, accessory.id) ? u8"附件😀" :
                first ? (english ? u8"Model A😀" : u8"模型甲😀") : (english ? u8"Model B🐱" : u8"模型乙🐱"); break;
        case MMS_SCENE_NAME_BONE: value = english ? u8"Bone😀" : u8"骨骼😀"; break;
        case MMS_SCENE_NAME_MORPH: value = english ? u8"Morph😀" : u8"表情😀"; break;
        case MMS_SCENE_NAME_MATERIAL: value = english ? u8"Source material😀" : u8"源材质😀"; break;
        default: value = english ? u8"Generated material✨" : u8"生成材质✨"; break;
        }
        if (query.form == MMS_SCENE_NAME_DISPLAY) value = u8"显示:" + value;
        return value;
    }
    static MmsResult MMS_CALL Name(void* context, const MmsSceneNameQueryV1* query,
                                   MmsSceneNameInfoV1* out, char* buffer, uint64_t capacity) {
        auto& self = *static_cast<FakeScene*>(context);
        if (!query || !out) return MMS_E_ARGUMENT;
        const auto request = *query; const bool copying = buffer != nullptr;
        ++self.nameCalls; self.requests.push_back(request);
        if (self.duringName) self.duringName(copying);
        if (self.nameResult) return self.nameResult;
        if (request.h.size != sizeof(request) || request.h.major != 1 || request.h.minor ||
            request.kind > MMS_SCENE_NAME_RENDER_MATERIAL || request.language > MMS_SCENE_NAME_UI ||
            request.form > MMS_SCENE_NAME_DISPLAY || (request.kind == MMS_SCENE_NAME_OBJECT && request.index))
            return MMS_E_ARGUMENT;
        if (!self.Present(request.object)) return MMS_E_STALE;
        if ((request.kind == MMS_SCENE_NAME_RENDER_MATERIAL && request.index > 3) ||
            (request.kind != MMS_SCENE_NAME_RENDER_MATERIAL && request.index >
                (request.kind == MMS_SCENE_NAME_BONE ? 1u : 0u))) return MMS_E_NOT_FOUND;
        if (Same(request.object, accessory) && (request.kind == MMS_SCENE_NAME_BONE || request.kind == MMS_SCENE_NAME_MORPH))
            return MMS_E_UNSUPPORTED;
        const auto element = self.Element(request);
        if (request.kind == MMS_SCENE_NAME_RENDER_MATERIAL && !Empty(request.expectedElement)) return MMS_E_UNSUPPORTED;
        if (!Empty(request.expectedElement) && !Same(request.expectedElement, element)) return MMS_E_STALE;
        auto text = self.Text(request);
        const auto fault = !self.faultOnlyCopy || copying ? self.fault : Fault::None;
        if (fault == Fault::InvalidUtf8) text = "\xf0\x28\x8c\x28";
        if (fault == Fault::EmbeddedNul) text = std::string("a\0b", 3);
        MmsSceneNameInfoV1 info{Header<MmsSceneNameInfoV1>(), element, text.size()};
        if (fault == Fault::Header) ++info.h.minor;
        if (fault == Fault::EmptySourceElement) info.element = {};
        if (fault == Fault::WrongObjectElement) info.element = {707, 808};
        if (fault == Fault::RenderElement) info.element = {909, 1001};
        if (fault == Fault::Oversized) info.utf8Bytes = MMS_SCENE_NAME_MAX_UTF8_BYTES + 1;
        if (buffer) {
            if (capacity <= text.size()) return MMS_E_MEMORY;
            std::memcpy(buffer, text.c_str(), text.size() + 1);
            if (fault == Fault::CopiedElement) ++info.element.hi;
            if (fault == Fault::CopiedSize) ++info.utf8Bytes;
            if (fault == Fault::Terminator) buffer[text.size()] = '!';
        }
        *out = info; return MMS_OK;
    }
    static MmsResult MMS_CALL SourcePath(void* context, MmsObjectRef object,
                                         MmsSceneSourcePathInfoV1* out, char* buffer, uint64_t capacity) {
        auto& self = *static_cast<FakeScene*>(context);
        if (!out) return MMS_E_ARGUMENT;
        const bool copying = buffer != nullptr;
        ++self.pathCalls; self.pathRequests.push_back(object);
        if (self.duringPath) self.duringPath(copying);
        if (self.pathResult) return self.pathResult;
        if (!self.Present(object)) return MMS_E_STALE;
        auto text = Same(object.id, modelA.id) ? self.pathA :
            Same(object.id, modelB.id) ? self.pathB : self.accessoryPath;
        const auto fault = !self.pathFaultOnlyCopy || copying ? self.pathFault : PathFault::None;
        if (fault == PathFault::InvalidUtf8) text = "\xf0\x28\x8c\x28";
        if (fault == PathFault::EmbeddedNul) text = std::string("a\0b", 3);
        MmsSceneSourcePathInfoV1 info{Header<MmsSceneSourcePathInfoV1>(), text.size()};
        if (fault == PathFault::Header) ++info.h.minor;
        if (fault == PathFault::HeaderSize) --info.h.size;
        if (fault == PathFault::Oversized) info.utf8Bytes = MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES + 1;
        if (buffer) {
            if (capacity <= text.size()) return MMS_E_MEMORY;
            std::memcpy(buffer, text.c_str(), text.size() + 1);
            if (fault == PathFault::CopiedSize) ++info.utf8Bytes;
            if (fault == PathFault::Terminator) buffer[text.size()] = '!';
        }
        *out = info; return MMS_OK;
    }
};

struct Session {
    FakeScene fake;
    MmsPluginApiV1 api{};
    void* instance = nullptr;
    Session() {
        CHECK(MMSPluginGetApi(1, 0, sizeof(api), &api) == MMS_OK);
        MmsCreateInfoV1 info{Header<MmsCreateInfoV1>()};
        CHECK(api.create(&fake.host, &info, &instance) == MMS_OK && instance);
    }
    void Start() { CHECK(api.start(instance) == MMS_OK); }
    void Close() {
        MmsEventV1 event{Header<MmsEventV1>()}; event.kind = MMS_EVENT_UI_CLOSING;
        api.onEvent(instance, &event);
    }
    ~Session() { if (instance) { api.stop(instance); api.destroy(instance); } }
};

uint32_t Name(unsigned alias, uint32_t kind, wchar_t* out = nullptr, uint32_t capacity = 0,
              uint32_t language = MMS_SCENE_NAME_PRIMARY, uint32_t form = MMS_SCENE_NAME_RAW, uint32_t index = 0) {
    return MMSFacadeReadObjectNameW(alias, kind, index, language, form, out, capacity);
}
void Expect(unsigned alias, uint32_t kind, const wchar_t* expected,
            uint32_t language = MMS_SCENE_NAME_PRIMARY, uint32_t form = MMS_SCENE_NAME_RAW, uint32_t index = 0) {
    const auto required = uint32_t(std::wcslen(expected) + 1);
    CHECK(Name(alias, kind, nullptr, 0, language, form, index) == required);
    std::vector<wchar_t> output(size_t(required) + 2, L'!');
    CHECK(Name(alias, kind, output.data() + 1, required, language, form, index) == required);
    CHECK(output.front() == L'!' && output.back() == L'!' && output[required] == 0 &&
          std::wcscmp(output.data() + 1, expected) == 0);
}
void Reject(unsigned alias = FakeScene::aliasA, uint32_t kind = MMS_SCENE_NAME_OBJECT) {
    std::array<wchar_t, 32> output; output.fill(L'!');
    CHECK(Name(alias, kind, output.data() + 1, uint32_t(output.size() - 2)) == 0);
    CHECK(output.front() == L'!' && output[1] == 0 &&
          std::all_of(output.begin() + 2, output.end(), [](wchar_t ch) { return ch == L'!'; }));
}

void UnicodeCapacityAndSemantics() {
    Session s; s.Start();
    Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"模型甲😀");
    Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"Model A😀", MMS_SCENE_NAME_ALTERNATE);
    s.fake.englishUi = true;
    Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"Model A😀", MMS_SCENE_NAME_UI);
    Expect(FakeScene::aliasAccessory, MMS_SCENE_NAME_OBJECT, L"附件😀");
    for (uint32_t kind : {MMS_SCENE_NAME_BONE, MMS_SCENE_NAME_MORPH, MMS_SCENE_NAME_MATERIAL}) {
        const auto begin = s.fake.requests.size();
        CHECK(Name(FakeScene::aliasA, kind) > 1);
        CHECK(s.fake.requests.size() == begin + 2 && Empty(s.fake.requests[begin].expectedElement) &&
              Same(s.fake.requests[begin + 1].expectedElement, s.fake.Element(s.fake.requests[begin])));
        CHECK(Same(s.fake.requests[begin].object, FakeScene::modelA));
    }
    const auto begin = s.fake.requests.size();
    Expect(FakeScene::aliasA, MMS_SCENE_NAME_RENDER_MATERIAL, L"显示:生成材质✨",
           MMS_SCENE_NAME_PRIMARY, MMS_SCENE_NAME_DISPLAY, 3);
    for (size_t i = begin; i < s.fake.requests.size(); ++i)
        CHECK(s.fake.requests[i].kind == MMS_SCENE_NAME_RENDER_MATERIAL && s.fake.requests[i].index == 3 &&
              Empty(s.fake.requests[i].expectedElement));
    std::array<wchar_t, 5> shortOutput; shortOutput.fill(L'!');
    const auto required = uint32_t(std::wcslen(L"模型甲😀") + 1);
    CHECK(Name(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, shortOutput.data() + 1, 2) == required);
    CHECK(shortOutput[0] == L'!' && shortOutput[1] == 0 && shortOutput[2] == L'!' &&
          shortOutput[3] == L'!' && shortOutput[4] == L'!');
    wchar_t untouched = L'!';
    CHECK(Name(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, &untouched, 0) == required && untouched == L'!');
    s.fake.emptyNames = true;
    Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"");
    CHECK(s.fake.snapshots == 0 && s.fake.descriptions && s.fake.enumerations);
}

void BadPublicResponses() {
    Session s; s.Start();
    for (const auto fault : {Fault::Header, Fault::EmptySourceElement, Fault::WrongObjectElement,
                            Fault::InvalidUtf8, Fault::EmbeddedNul, Fault::Terminator, Fault::CopiedElement,
                            Fault::CopiedSize, Fault::Oversized}) {
        s.fake.fault = fault; Reject();
        s.fake.fault = Fault::None; Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"模型甲😀");
    }
    s.fake.faultOnlyCopy = true;
    s.fake.fault = Fault::Header; Reject();
    s.fake.fault = Fault::EmptySourceElement; Reject();
    s.fake.faultOnlyCopy = false;
    s.fake.fault = Fault::RenderElement; Reject(FakeScene::aliasA, MMS_SCENE_NAME_RENDER_MATERIAL);
    s.fake.fault = Fault::None;
    for (const auto result : {MMS_E_NOT_READY, MMS_E_UNSUPPORTED, MMS_E_STALE, MMS_E_MEMORY, MMS_E_FAILED}) {
        s.fake.nameResult = result; Reject();
    }
    s.fake.nameResult = MMS_OK;
    s.fake.duringName = [](bool) { throw std::bad_alloc(); };
    Reject(); s.fake.duringName = {};
    Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"模型甲😀");
    CHECK(s.fake.snapshots == 0);
}

void LifecycleAndReentry() {
    {
        Session s; Reject(); s.Start();
        MmsResult nestedStop = MMS_OK, nestedStart = MMS_OK;
        unsigned nested = 0;
        s.fake.duringName = [&](bool) {
            ++nested;
            nestedStop = s.api.stop(s.instance); nestedStart = s.api.start(s.instance);
            s.api.destroy(s.instance);
            uint64_t parent = 0xabcdef; int32_t bone = -7;
            CHECK(MMSFacadeReadAccessoryAttachment(FakeScene::aliasAccessory, &parent, &bone) == MMS_E_BUSY &&
                  parent == 0xabcdef && bone == -7);
            Reject();
        };
        Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"模型甲😀");
        CHECK(nested && nestedStop == MMS_E_BUSY && nestedStart == MMS_E_BUSY);
        s.fake.duringName = {};
        CHECK(s.api.start(s.instance) == MMS_OK);
        Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"模型甲😀");
        const auto calls = s.fake.nameCalls, descriptions = s.fake.descriptions;
        std::array<wchar_t, 4> output; output.fill(L'!'); uint32_t result = 1;
        std::thread worker([&] { result = Name(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, output.data(), uint32_t(output.size())); });
        worker.join();
        CHECK(result == 0 && output[0] == 0 && output[1] == L'!' &&
              s.fake.nameCalls == calls && s.fake.descriptions == descriptions);
        CHECK(s.api.stop(s.instance) == MMS_OK); Reject();
        s.api.destroy(s.instance); s.instance = nullptr; Reject();
    }
    for (bool duringCopy : {false, true}) {
        Session s; s.Start();
        s.fake.duringName = [&](bool copying) { if (copying == duringCopy) s.Close(); };
        Reject(); const auto calls = s.fake.nameCalls;
        s.fake.duringName = {}; Reject(); CHECK(s.fake.nameCalls == calls);
    }
}

void ChangingNativeIdentityAndAliases() {
    {
        Session s; s.Start();
        s.fake.duringName = [&](bool copying) { if (copying) ++s.fake.epoch; };
        Reject(FakeScene::aliasA, MMS_SCENE_NAME_BONE);
        CHECK(s.fake.nameCalls == 4);
        s.fake.duringName = {}; Expect(FakeScene::aliasA, MMS_SCENE_NAME_BONE, L"骨骼😀");
    }
    {
        Session s; s.Start(); bool changed = false;
        s.fake.duringName = [&](bool copying) {
            if (copying && !changed) {
                changed = true; ++s.fake.models[0].object.generation; ++s.fake.revision;
            }
        };
        Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"模型甲😀");
        CHECK(changed && s.fake.requests.size() >= 4 && Same(s.fake.requests[0].object, FakeScene::modelA) &&
              s.fake.requests[2].object.generation == FakeScene::modelA.generation + 1);
    }
    for (bool aliasOnly : {false, true}) {
        Session s; s.Start(); bool changed = false;
        s.fake.duringName = [&](bool copying) {
            if (!copying || changed) return;
            changed = true;
            if (aliasOnly) std::swap(s.fake.modelAliases[0], s.fake.modelAliases[1]);
            else { std::swap(s.fake.models[0], s.fake.models[1]); ++s.fake.revision; }
        };
        Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"模型乙🐱");
        CHECK(changed && s.fake.requests.size() >= 4 && Same(s.fake.requests[0].object, FakeScene::modelA) &&
              Same(s.fake.requests[2].object, FakeScene::modelB));
        CHECK(s.fake.snapshots == 0);
    }
    {
        Session s; s.Start();
        s.fake.duringName = [&](bool copying) {
            if (copying) { std::swap(s.fake.models[0], s.fake.models[1]); ++s.fake.revision; }
        };
        Reject(); CHECK(s.fake.nameCalls == 4);
        s.fake.duringName = {}; Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"模型甲😀");
    }
    {
        Session s; s.Start();
        s.fake.duringName = [&](bool copying) { if (copying) s.fake.modelAliases[1] = FakeScene::aliasA; };
        Reject(); s.fake.duringName = {}; s.fake.modelAliases[1] = FakeScene::aliasB;
        Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"模型甲😀");
    }
}

void MissingServicesNeverUseOtherSources() {
    for (unsigned missing = 0; missing < 3; ++missing) {
        Session s;
        if (!missing) s.fake.scene.readName = nullptr;
        if (missing == 1) s.fake.scene.describeLiveObjects = nullptr;
        if (missing == 2) s.fake.scene.readLiveObjects = nullptr;
        s.Start(); Reject();
        CHECK(s.fake.nameCalls == 0 && s.fake.snapshots == 0);
    }
    Session s; s.Start();
    Reject(0); Reject(0xabcdef);
    CHECK(s.fake.nameCalls == 0 && s.fake.snapshots == 0);
}

void ExpectPath(unsigned alias, const std::wstring& expected) {
    uint32_t required = 0xaabbccdd;
    CHECK(MMSFacadeReadObjectSourcePathW(alias, nullptr, 0, &required) == MMS_OK &&
          required == expected.size() + 1);
    std::vector<wchar_t> output(size_t(required) + 2, L'!');
    const auto count = required; required = 0xdeadbeef;
    CHECK(MMSFacadeReadObjectSourcePathW(alias, output.data() + 1, count, &required) == MMS_OK && required == count);
    CHECK(output.front() == L'!' && output.back() == L'!' && output[count] == 0 &&
          std::wstring(output.data() + 1) == expected);
}
void RejectPath(MmsResult expected, unsigned alias = FakeScene::aliasA) {
    std::array<wchar_t, 64> output; output.fill(L'!'); const auto before = output;
    uint32_t required = 0xabcdef12;
    CHECK(MMSFacadeReadObjectSourcePathW(alias, output.data() + 1, uint32_t(output.size() - 2), &required) == expected);
    CHECK(output == before && required == 0xabcdef12);
}

void PathUnicodeCapacityAndAtomicOutputs() {
    Session s; s.Start();
    ExpectPath(FakeScene::aliasA, L"D:\\模型甲😀\\日本語.pmx");
    ExpectPath(FakeScene::aliasB, L"Z:\\模型乙🐱\\b.pmx");
    ExpectPath(FakeScene::aliasAccessory, L"Z:\\附件\U0001f340\\全角ＡＢＣ.x");
    CHECK(!s.fake.pathRequests.empty() && Same(s.fake.pathRequests.front(), FakeScene::modelA));
    s.fake.pathA = std::string("D:\\") + std::string(1000, 'x') + u8"\\末尾😀.pmx";
    ExpectPath(FakeScene::aliasA, std::wstring(L"D:\\") + std::wstring(1000, L'x') + L"\\末尾😀.pmx");
    std::array<wchar_t, 8> output; output.fill(L'!'); const auto before = output;
    uint32_t required = 0xabcdef12;
    CHECK(MMSFacadeReadObjectSourcePathW(FakeScene::aliasA, output.data(), 2, &required) == MMS_E_MEMORY &&
          output == before && required == 0xabcdef12);
    CHECK(MMSFacadeReadObjectSourcePathW(FakeScene::aliasA, output.data(), 0, &required) == MMS_E_MEMORY &&
          output == before && required == 0xabcdef12);
    CHECK(MMSFacadeReadObjectSourcePathW(FakeScene::aliasA, nullptr, 1, &required) == MMS_E_ARGUMENT &&
          required == 0xabcdef12);
    CHECK(MMSFacadeReadObjectSourcePathW(FakeScene::aliasA, output.data(), uint32_t(output.size()), nullptr) == MMS_E_ARGUMENT &&
          output == before);
    alignas(uint32_t) std::array<wchar_t, 64> overlapping; overlapping.fill(L'!');
    const auto original = overlapping;
    auto* metadata = reinterpret_cast<uint32_t*>(overlapping.data() + 2);
    // Short output is already covered above. Use a short valid path here so
    // overlap rejection is the only remaining publication precondition.
    s.fake.pathA = "D:\\a.pmx";
    CHECK(MMSFacadeReadObjectSourcePathW(FakeScene::aliasA, overlapping.data(), uint32_t(overlapping.size()), metadata) == MMS_E_ARGUMENT &&
          overlapping == original);
    const auto maximum = (std::numeric_limits<uintptr_t>::max)();
    CHECK(MMSFacadeReadObjectSourcePathW(FakeScene::aliasA, reinterpret_cast<wchar_t*>(maximum - 1), 16, &required) == MMS_E_ARGUMENT &&
          required == 0xabcdef12);
    CHECK(MMSFacadeReadObjectSourcePathW(FakeScene::aliasA, nullptr, 0, reinterpret_cast<uint32_t*>(maximum - 3)) == MMS_E_ARGUMENT);
    s.fake.pathA.clear(); s.fake.accessoryPath.clear();
    ExpectPath(FakeScene::aliasA, L""); ExpectPath(FakeScene::aliasAccessory, L"");
    CHECK(s.fake.nameCalls == 0 && s.fake.snapshots == 0);
}

void BadPathPublicResponses() {
    Session s; s.Start();
    for (const auto fault : {PathFault::Header, PathFault::HeaderSize, PathFault::InvalidUtf8,
                            PathFault::EmbeddedNul, PathFault::CopiedSize, PathFault::Terminator, PathFault::Oversized}) {
        s.fake.pathFault = fault; RejectPath(MMS_E_FAILED);
        s.fake.pathFault = PathFault::None;
        ExpectPath(FakeScene::aliasA, L"D:\\模型甲😀\\日本語.pmx");
    }
    s.fake.pathFaultOnlyCopy = true;
    s.fake.pathFault = PathFault::Header; RejectPath(MMS_E_FAILED);
    s.fake.pathFault = PathFault::HeaderSize; RejectPath(MMS_E_FAILED);
    s.fake.pathFault = PathFault::None; s.fake.pathFaultOnlyCopy = false;
    for (const auto result : {MMS_E_NOT_READY, MMS_E_UNSUPPORTED, MMS_E_STALE, MMS_E_MEMORY, MMS_E_FAILED}) {
        s.fake.pathResult = result; RejectPath(result);
    }
    s.fake.pathResult = MMS_OK;
    s.fake.duringPath = [](bool) { throw std::bad_alloc(); }; RejectPath(MMS_E_MEMORY);
    s.fake.duringPath = [](bool) { throw std::runtime_error("fake source-path callback failed"); }; RejectPath(MMS_E_FAILED);
    s.fake.duringPath = {};
    ExpectPath(FakeScene::aliasA, L"D:\\模型甲😀\\日本語.pmx");
    CHECK(s.fake.nameCalls == 0 && s.fake.snapshots == 0);
}

void PathLifecycleAndCrossReentry() {
    {
        Session s; RejectPath(MMS_E_NOT_READY); s.Start();
        unsigned nested = 0;
        s.fake.duringPath = [&](bool) {
            ++nested;
            CHECK(s.api.stop(s.instance) == MMS_E_BUSY && s.api.start(s.instance) == MMS_E_BUSY);
            s.api.destroy(s.instance);
            RejectPath(MMS_E_BUSY); Reject();
        };
        ExpectPath(FakeScene::aliasA, L"D:\\模型甲😀\\日本語.pmx");
        CHECK(nested && s.fake.nameCalls == 0);
        s.fake.duringPath = {};
        CHECK(s.api.start(s.instance) == MMS_OK);
        s.fake.duringName = [&](bool) { RejectPath(MMS_E_BUSY); };
        const auto calls = s.fake.pathCalls;
        Expect(FakeScene::aliasA, MMS_SCENE_NAME_OBJECT, L"模型甲😀");
        CHECK(s.fake.pathCalls == calls); s.fake.duringName = {};
        std::array<wchar_t, 8> output; output.fill(L'!'); const auto original = output;
        uint32_t required = 0xabcdef12; MmsResult result = MMS_OK;
        const auto descriptions = s.fake.descriptions;
        std::thread worker([&] {
            result = MMSFacadeReadObjectSourcePathW(FakeScene::aliasA, output.data(), uint32_t(output.size()), &required);
        });
        worker.join();
        CHECK(result == MMS_E_THREAD && output == original && required == 0xabcdef12 &&
              s.fake.pathCalls == calls && s.fake.descriptions == descriptions);
        CHECK(s.api.stop(s.instance) == MMS_OK); RejectPath(MMS_E_NOT_READY);
        s.api.destroy(s.instance); s.instance = nullptr; RejectPath(MMS_E_NOT_READY);
    }
    for (bool duringCopy : {false, true}) {
        Session s; s.Start();
        s.fake.duringPath = [&](bool copying) { if (copying == duringCopy) s.Close(); };
        RejectPath(MMS_E_NOT_READY); const auto calls = s.fake.pathCalls;
        s.fake.duringPath = {}; RejectPath(MMS_E_NOT_READY); CHECK(s.fake.pathCalls == calls);
    }
}

void PathCohortAndGenerationChanges() {
    {
        Session s; s.Start(); bool changed = false;
        s.fake.duringPath = [&](bool copying) {
            if (copying && !changed) { changed = true; ++s.fake.models[0].object.generation; ++s.fake.revision; }
        };
        ExpectPath(FakeScene::aliasA, L"D:\\模型甲😀\\日本語.pmx");
        CHECK(changed && s.fake.pathRequests.size() >= 4 && Same(s.fake.pathRequests[0], FakeScene::modelA) &&
              s.fake.pathRequests[2].generation == FakeScene::modelA.generation + 1);
    }
    for (bool aliasOnly : {false, true}) {
        Session s; s.Start(); bool changed = false;
        s.fake.duringPath = [&](bool copying) {
            if (!copying || changed) return;
            changed = true;
            if (aliasOnly) std::swap(s.fake.modelAliases[0], s.fake.modelAliases[1]);
            else { std::swap(s.fake.models[0], s.fake.models[1]); ++s.fake.revision; }
        };
        ExpectPath(FakeScene::aliasA, L"Z:\\模型乙🐱\\b.pmx");
        CHECK(changed && s.fake.pathRequests.size() >= 4 && Same(s.fake.pathRequests[0], FakeScene::modelA) &&
              Same(s.fake.pathRequests[2], FakeScene::modelB));
        CHECK(s.fake.snapshots == 0 && s.fake.nameCalls == 0);
    }
    {
        Session s; s.Start();
        s.fake.duringPath = [&](bool copying) {
            if (copying) { std::swap(s.fake.models[0], s.fake.models[1]); ++s.fake.revision; }
        };
        RejectPath(MMS_E_STALE); CHECK(s.fake.pathCalls == 4);
        s.fake.duringPath = {}; ExpectPath(FakeScene::aliasA, L"D:\\模型甲😀\\日本語.pmx");
    }
    {
        Session s; s.Start();
        s.fake.duringPath = [&](bool copying) { if (copying) { ++s.fake.models[0].object.generation; ++s.fake.revision; } };
        RejectPath(MMS_E_STALE); CHECK(s.fake.pathCalls == 4);
        s.fake.duringPath = {}; ExpectPath(FakeScene::aliasA, L"D:\\模型甲😀\\日本語.pmx");
    }
    {
        Session s; s.Start();
        s.fake.duringPath = [&](bool copying) { if (copying) s.fake.modelAliases[1] = FakeScene::aliasA; };
        RejectPath(MMS_E_CONFLICT);
        s.fake.duringPath = {}; s.fake.modelAliases[1] = FakeScene::aliasB;
        ExpectPath(FakeScene::aliasA, L"D:\\模型甲😀\\日本語.pmx");
    }
}

void ExpectPointPath(uint32_t kind, uint32_t index, unsigned alias, const std::wstring& expected) {
    uint32_t required=0xabcdef12;
    CHECK(MMSFacadeReadObjectSourcePathAtW(kind,index,alias,nullptr,0,&required)==MMS_OK && required==expected.size()+1);
    std::vector<wchar_t> output(size_t(required)+2,L'!');
    const auto count=required; required=0xabcdef12;
    CHECK(MMSFacadeReadObjectSourcePathAtW(kind,index,alias,output.data()+1,count,&required)==MMS_OK && required==count);
    CHECK(output.front()==L'!' && output.back()==L'!' && output[count]==0 && std::wstring(output.data()+1)==expected);
}
void RejectPointPath(MmsResult result, uint32_t kind=MMS_OBJECT_MODEL, uint32_t index=0, unsigned alias=FakeScene::aliasA) {
    std::array<wchar_t,64> output; output.fill(L'!'); const auto before=output;
    uint32_t required=0xabcdef12;
    CHECK(MMSFacadeReadObjectSourcePathAtW(kind,index,alias,output.data()+1,uint32_t(output.size()-2),&required)==result);
    CHECK(output==before && required==0xabcdef12);
}
void PointPathsReadOnlyOneOrdinal() {
    Session s; s.Start();
    ExpectPointPath(MMS_OBJECT_MODEL,1,FakeScene::aliasB,L"Z:\\模型乙🐱\\b.pmx");
    CHECK(s.fake.descriptions==4 && s.fake.enumerations==4 && s.fake.pathCalls==4 && !s.fake.snapshots && !s.fake.nameCalls);
    CHECK(s.fake.modelAliasReads[0]==0 && s.fake.modelAliasReads[1]==8 && s.fake.accessoryAliasReads[0]==0);
    for (const auto& row:s.fake.rowReads) CHECK(row.kind==MMS_OBJECT_MODEL && row.first==1 && row.count==1);
    for (const auto& object:s.fake.pathRequests) CHECK(Same(object,FakeScene::modelB));
    s.fake.pathB=std::string("Z:\\")+std::string(1000,'x')+u8"\\末尾😀.pmx";
    ExpectPointPath(MMS_OBJECT_MODEL,1,FakeScene::aliasB,std::wstring(L"Z:\\")+std::wstring(1000,L'x')+L"\\末尾😀.pmx");
    std::array<wchar_t,8> shortOutput; shortOutput.fill(L'!'); const auto before=shortOutput;
    uint32_t required=0xabcdef12;
    CHECK(MMSFacadeReadObjectSourcePathAtW(MMS_OBJECT_MODEL,1,FakeScene::aliasB,shortOutput.data(),2,&required)==MMS_E_MEMORY &&
        shortOutput==before && required==0xabcdef12);
    CHECK(MMSFacadeReadObjectSourcePathAtW(MMS_OBJECT_MODEL,1,FakeScene::aliasB,nullptr,1,&required)==MMS_E_ARGUMENT && required==0xabcdef12);
    CHECK(MMSFacadeReadObjectSourcePathAtW(MMS_OBJECT_MODEL,1,FakeScene::aliasB,shortOutput.data(),8,nullptr)==MMS_E_ARGUMENT && shortOutput==before);
    CHECK(!s.fake.modelAliasReads[0] && !s.fake.accessoryAliasReads[0]);
    s.fake.modelAliasReads={}; s.fake.rowReads.clear();
    ExpectPointPath(MMS_OBJECT_ACCESSORY,0,FakeScene::aliasAccessory,L"Z:\\附件\U0001f340\\全角ＡＢＣ.x");
    CHECK(!s.fake.modelAliasReads[0] && !s.fake.modelAliasReads[1] && s.fake.accessoryAliasReads[0]==8);
    for (const auto& row:s.fake.rowReads) CHECK(row.kind==MMS_OBJECT_ACCESSORY && row.first==0 && row.count==1);
    CHECK(!s.fake.snapshots && !s.fake.nameCalls);
}
void PointPathFailuresAreAtomic() {
    Session s; s.Start();
    RejectPointPath(MMS_E_ARGUMENT,999);
    RejectPointPath(MMS_E_ARGUMENT,MMS_OBJECT_MODEL,0,0);
    RejectPointPath(MMS_E_NOT_FOUND,MMS_OBJECT_MODEL,2);
    RejectPointPath(MMS_E_STALE,MMS_OBJECT_MODEL,0,FakeScene::aliasB);
    CHECK(!s.fake.pathCalls);
    s.fake.modelCountDelta=1; RejectPointPath(MMS_E_STALE); s.fake.modelCountDelta=0;
    s.fake.accessoryCountDelta=-1; RejectPointPath(MMS_E_STALE); s.fake.accessoryCountDelta=0;
    CHECK(!s.fake.pathCalls);
    for (const auto fault:{PointFault::ListHeader,PointFault::ListRevision,PointFault::RowHeader,
                          PointFault::RowKind,PointFault::RowId,PointFault::RowGeneration}) {
        s.fake.pointFault=fault; RejectPointPath(MMS_E_FAILED);
    }
    s.fake.pointFault=PointFault::AccessoryBones;
    RejectPointPath(MMS_E_FAILED,MMS_OBJECT_ACCESSORY,0,FakeScene::aliasAccessory);
    s.fake.pointFault=PointFault::None;
    for (const auto fault:{PathFault::Header,PathFault::HeaderSize,PathFault::InvalidUtf8,PathFault::EmbeddedNul,
                          PathFault::CopiedSize,PathFault::Terminator,PathFault::Oversized}) {
        s.fake.pathFault=fault; RejectPointPath(MMS_E_FAILED);
    }
    s.fake.pathFault=PathFault::None;
    for (const auto result:{MMS_E_NOT_READY,MMS_E_UNSUPPORTED,MMS_E_STALE,MMS_E_MEMORY,MMS_E_FAILED}) {
        s.fake.pathResult=result; RejectPointPath(result);
    }
    s.fake.pathResult=MMS_OK;
    s.fake.duringPath=[](bool) { throw std::bad_alloc(); }; RejectPointPath(MMS_E_MEMORY);
    s.fake.duringPath=[](bool) { throw std::runtime_error("point path provider failed"); }; RejectPointPath(MMS_E_FAILED);
    s.fake.duringPath={};
    alignas(uint32_t) std::array<wchar_t,64> output; output.fill(L'!'); const auto before=output;
    auto* metadata=reinterpret_cast<uint32_t*>(output.data()+2);
    CHECK(MMSFacadeReadObjectSourcePathAtW(MMS_OBJECT_MODEL,0,FakeScene::aliasA,output.data(),64,metadata)==MMS_E_ARGUMENT && output==before);
    uint32_t required=0xabcdef12;
    const auto maximum=(std::numeric_limits<uintptr_t>::max)();
    CHECK(MMSFacadeReadObjectSourcePathAtW(MMS_OBJECT_MODEL,0,FakeScene::aliasA,reinterpret_cast<wchar_t*>(maximum-1),64,&required)==MMS_E_ARGUMENT && required==0xabcdef12);
    CHECK(MMSFacadeReadObjectSourcePathAtW(MMS_OBJECT_MODEL,0,FakeScene::aliasA,nullptr,0,reinterpret_cast<uint32_t*>(maximum-3))==MMS_E_ARGUMENT);
    ExpectPointPath(MMS_OBJECT_MODEL,0,FakeScene::aliasA,L"D:\\模型甲😀\\日本語.pmx");
    CHECK(!s.fake.snapshots && !s.fake.nameCalls);
}
void PointPathChangesUseAtMostTwoRounds() {
    for (unsigned mutation=0;mutation<3;++mutation) {
        Session s; s.Start(); bool changed=false;
        s.fake.duringPath=[&](bool copying) {
            if (!copying || changed) return;
            changed=true;
            if (mutation==0) ++s.fake.models[0].boneCount;
            if (mutation==1) ++s.fake.models[0].object.generation;
            if (mutation==2) std::swap(s.fake.models[0],s.fake.models[1]);
        };
        uint32_t required=0;
        CHECK(MMSFacadeReadObjectSourcePathAtW(MMS_OBJECT_MODEL,0,FakeScene::aliasA,nullptr,0,&required)==MMS_OK);
        CHECK(changed && s.fake.pathCalls==4 && s.fake.descriptions<=4 && s.fake.enumerations<=4);
        CHECK(s.fake.pathRequests.size()==4 && Same(s.fake.pathRequests[0],FakeScene::modelA));
        if (mutation==1) CHECK(s.fake.pathRequests[2].generation==FakeScene::modelA.generation+1);
        if (mutation==2) CHECK(Same(s.fake.pathRequests[2],FakeScene::modelB));
        CHECK(!s.fake.modelAliasReads[1] && !s.fake.accessoryAliasReads[0]);
        for (const auto& row:s.fake.rowReads) CHECK(row.kind==MMS_OBJECT_MODEL && row.first==0 && row.count==1);
    }
    {
        Session s; s.Start();
        s.fake.duringPath=[&](bool copying) { if (copying) ++s.fake.models[0].boneCount; };
        RejectPointPath(MMS_E_STALE);
        CHECK(s.fake.pathCalls==4 && s.fake.descriptions==4 && s.fake.enumerations==4);
        s.fake.duringPath={}; ExpectPointPath(MMS_OBJECT_MODEL,0,FakeScene::aliasA,L"D:\\模型甲😀\\日本語.pmx");
    }
    {
        Session s; s.Start();
        s.fake.duringPath=[&](bool copying) { if (copying) std::swap(s.fake.modelAliases[0],s.fake.modelAliases[1]); };
        RejectPointPath(MMS_E_STALE); CHECK(s.fake.pathCalls==2);
        s.fake.duringPath={}; std::swap(s.fake.modelAliases[0],s.fake.modelAliases[1]);
        ExpectPointPath(MMS_OBJECT_MODEL,0,FakeScene::aliasA,L"D:\\模型甲😀\\日本語.pmx");
    }
}
void PointPathLifecycleAndNoFallback() {
    {
        Session s; RejectPointPath(MMS_E_NOT_READY); s.Start();
        std::thread foreign([&] { RejectPointPath(MMS_E_THREAD); }); foreign.join();
        s.fake.duringPath=[&](bool) {
            RejectPointPath(MMS_E_BUSY); RejectPath(MMS_E_BUSY);
        };
        ExpectPointPath(MMS_OBJECT_MODEL,0,FakeScene::aliasA,L"D:\\模型甲😀\\日本語.pmx");
        s.fake.duringPath={};
        s.fake.duringPath=[&](bool) { s.Close(); };
        RejectPointPath(MMS_E_NOT_READY); const auto calls=s.fake.pathCalls;
        s.fake.duringPath={}; RejectPointPath(MMS_E_NOT_READY); CHECK(s.fake.pathCalls==calls);
    }
    for (bool closeDuringCopy:{false,true}) {
        Session s; s.Start();
        s.fake.duringPath=[&](bool copying) {
            if (copying!=closeDuringCopy) return;
            s.Close(); s.fake.pathResult=copying ? MMS_E_MEMORY : MMS_E_STALE;
        };
        RejectPointPath(MMS_E_NOT_READY);
        CHECK(s.fake.pathCalls==(closeDuringCopy ? 2u : 1u) && s.fake.descriptions==1 && s.fake.enumerations==1);
        const auto calls=s.fake.pathCalls, descriptions=s.fake.descriptions, rows=s.fake.enumerations;
        s.fake.duringPath={}; RejectPointPath(MMS_E_NOT_READY);
        CHECK(s.fake.pathCalls==calls && s.fake.descriptions==descriptions && s.fake.enumerations==rows);
    }
    for (unsigned missing=0;missing<3;++missing) {
        Session s;
        if (!missing) s.fake.scene.readSourcePath=nullptr;
        if (missing==1) s.fake.scene.describeLiveObjects=nullptr;
        if (missing==2) s.fake.scene.readLiveObjects=nullptr;
        s.Start(); RejectPointPath(MMS_E_UNSUPPORTED);
        CHECK(!s.fake.pathCalls && !s.fake.nameCalls && !s.fake.snapshots);
    }
}

void MissingPathServicesHaveNoFallback() {
    for (unsigned missing = 0; missing < 3; ++missing) {
        Session s;
        if (!missing) s.fake.scene.readSourcePath = nullptr;
        if (missing == 1) s.fake.scene.describeLiveObjects = nullptr;
        if (missing == 2) s.fake.scene.readLiveObjects = nullptr;
        s.Start(); RejectPath(MMS_E_UNSUPPORTED);
        CHECK(s.fake.pathCalls == 0 && s.fake.nameCalls == 0 && s.fake.snapshots == 0);
    }
    Session s; s.Start();
    RejectPath(MMS_E_ARGUMENT, 0); RejectPath(MMS_E_NOT_FOUND, 0xabcdef);
    CHECK(s.fake.pathCalls == 0 && s.fake.nameCalls == 0 && s.fake.snapshots == 0);
}
}

// AliasTable locates these ordinary public legacy enumeration exports in this
// EXE, just as it locates the forwarding exports inside a loaded Facade DLL.
extern "C" __declspec(dllexport) int MMS_CALL ExpGetPmdNum() {
    return FakeScene::current ? int(FakeScene::current->models.size()) + FakeScene::current->modelCountDelta : 0;
}
extern "C" __declspec(dllexport) int MMS_CALL ExpGetAcsNum() {
    return FakeScene::current ? int(FakeScene::current->accessories.size()) + FakeScene::current->accessoryCountDelta : 0;
}
extern "C" __declspec(dllexport) unsigned MMS_CALL ExpGetPmdID(int index) {
    if (!FakeScene::current || index < 0 || size_t(index) >= FakeScene::current->modelAliases.size()) return 0;
    ++FakeScene::current->modelAliasReads[size_t(index)];
    return FakeScene::current->modelAliases[size_t(index)];
}
extern "C" __declspec(dllexport) unsigned MMS_CALL ExpGetAcsID(int index) {
    if (!FakeScene::current || index < 0 || size_t(index) >= FakeScene::current->accessoryAliases.size()) return 0;
    ++FakeScene::current->accessoryAliasReads[size_t(index)];
    return FakeScene::current->accessoryAliases[size_t(index)];
}

int main() {
    try {
        UnicodeCapacityAndSemantics();
        BadPublicResponses();
        LifecycleAndReentry();
        ChangingNativeIdentityAndAliases();
        MissingServicesNeverUseOtherSources();
        const auto nameChecks = checks;
        PathUnicodeCapacityAndAtomicOutputs();
        BadPathPublicResponses();
        PathLifecycleAndCrossReentry();
        PathCohortAndGenerationChanges();
        MissingPathServicesHaveNoFallback();
        const auto slowPathChecks=checks;
        PointPathsReadOnlyOneOrdinal();
        PointPathFailuresAreAtomic();
        PointPathChangesUseAtMostTwoRounds();
        PointPathLifecycleAndNoFallback();
        std::printf("Facade native name/path bridge fake-public-service PASS nameChecks=%u pathChecks=%u checks=%u\n",
                    nameChecks, slowPathChecks - nameChecks, checks);
        std::printf("Facade trusted point source paths PASS pointChecks=%u\n",checks-slowPathChecks);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL %s\n", error.what()); return 1;
    }
}
