#define NOMINMAX
#include "mikumikustudio/display_capacity.hpp"
#include "mikumikustudio/d3d_wrapper.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/owned_text.hpp"
// MAINTENANCE: regression-keep; malformed PMX text must fail before allocation
// or string conversion, and partially constructed models must remain disposable.
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/path_workspace.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/sequential_file_reader.hpp"
#include "../src/model/pmx_input.hpp"
#include <Windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include <memory>
#include <new>
#include <utility>
#include <vector>
namespace { thread_local std::size_t failAllocationSize = 0; }
void* operator new(std::size_t size) {
    if (failAllocationSize && size == failAllocationSize) throw std::bad_alloc();
    if (auto* pointer = std::malloc(size ? size : 1)) return pointer;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }
using namespace mikumikustudio;
namespace {
using Bytes = std::vector<unsigned char>;
// Text/display fixtures have no geometry, but texture preparation requires a renderer record.
D3DRenderer renderer{};
void Check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL %s\n", what); std::exit(1); }
}
template<class T> void Put(Bytes& bytes, T value) {
    const auto* first = reinterpret_cast<const unsigned char*>(&value);
    bytes.insert(bytes.end(), first, first + sizeof value);
}
void Text(Bytes& bytes, const wchar_t* value = L"A") {
    const auto size = static_cast<unsigned>(wcslen(value) * sizeof(wchar_t));
    Put(bytes, size);
    const auto* first = reinterpret_cast<const unsigned char*>(value);
    bytes.insert(bytes.end(), first, first + size);
}
Bytes Header(int names = 4) {
    Bytes bytes{'P','M','X',' '}; Put(bytes, 2.f);
    for (unsigned char v : {8,0,0,1,1,1,1,1,1}) Put(bytes, v);
    for (int i = 0; i < names; ++i) Text(bytes);
    return bytes;
}
Bytes Geometry() {
    auto bytes = Header(); Put(bytes, 0u); Put(bytes, 0u); return bytes;
}
Bytes Bones() {
    auto bytes = Geometry(); Put(bytes, 0u); Put(bytes, 0u); Put(bytes, 1u);
    return bytes;
}
Bytes AfterBone(const wchar_t* name = L"A", const wchar_t* english = L"") {
    auto bytes = Bones(); Text(bytes, name); Text(bytes, english);
    for (int i = 0; i < 3; ++i) Put(bytes, 0.f);
    Put(bytes, static_cast<unsigned char>(255)); Put(bytes, 0u);
    Put(bytes, static_cast<unsigned short>(0));
    for (int i = 0; i < 3; ++i) Put(bytes, 0.f);
    return bytes;
}
void Reject(const Bytes& bytes, const wchar_t* boneName = nullptr) {
    const auto baseline = owned_text::Count();
    wchar_t directory[MAX_PATH], path[MAX_PATH];
    Check(GetTempPathW(MAX_PATH, directory) != 0, "temp directory");
    Check(GetTempFileNameW(directory, L"pmx", 0, path) != 0, "temp name");
    int fd = -1;
    fd = _wopen(path, _O_BINARY | _O_WRONLY | _O_TRUNC);
    Check(fd >= 0, "open fixture");
    Check(_write(fd, bytes.data(), static_cast<unsigned>(bytes.size())) == bytes.size(), "write fixture");
    _close(fd);
    fd = _wopen(path, _O_BINARY | _O_RDONLY);
    Check(fd >= 0, "open PMX");
    Check(_lseek(fd, 3, SEEK_SET) == 3, "dispatch consumes PMX magic");
    auto model = std::make_unique<mdl::ModelRecord>();
    PathResolutionWorkspace paths{};
    auto* raw = reinterpret_cast<unsigned char*>(model.get());
    Check(!LoadPMX(raw, &renderer, 0, 0, paths, fd), "reject malformed text");
    if (boneName) {
        Check(model->boneTable != nullptr, "valid preceding bone retained");
#if MMD_ORIGINAL_PROFILE
        Check(wcscmp(model->boneTable[0].jpText, boneName) == 0, "single code unit or empty-name fallback");
        Check(wcscmp(model->boneTable[0].enText, boneName) == 0, "empty English name uses Japanese fallback");
#else
        Check(!model->boneTable[0].jpText && !model->boneTable[0].enText,
            "rejected load releases preceding owned names and leaves disposable null fields");
#endif
    }
    Check(owned_text::Count() == baseline, "malformed PMX leaves no registered text");
    ModelDispose(raw);
    Check(owned_text::Count() == baseline, "disposing malformed PMX preserves registry baseline");
    Check(DeleteFileW(path) != FALSE, "loader closed rejected file");
}
}
void ExpandedDisplay() {
    const auto baseline = owned_text::Count();
    auto bytes=AfterBone(L"超过十四字符的完整骨骼名称_左侧_\U0001f31f");
    Put(bytes,1u);Text(bytes,L"完整的表情名称_\U0001f31f");Text(bytes,L"");
    Put(bytes,static_cast<unsigned char>(1));Put(bytes,static_cast<unsigned char>(1));Put(bytes,0u);
    Put(bytes,300u);
    for(unsigned i=0;i<300;++i){
        const auto name=L"显示分组_"+std::to_wstring(i);Text(bytes,name.c_str());Text(bytes,L"");
        Put(bytes,static_cast<unsigned char>(i<2));Put(bytes,3u);
        for(int j=0;j<2;++j){Put(bytes,static_cast<unsigned char>(1));Put(bytes,static_cast<unsigned char>(0));}
        Put(bytes,static_cast<unsigned char>(0));Put(bytes,static_cast<unsigned char>(0));
    }
    Put(bytes,0u);Put(bytes,0u);
    wchar_t directory[MAX_PATH]{},path[MAX_PATH]{};GetTempPathW(MAX_PATH,directory);GetTempFileNameW(directory,L"pmx",0,path);
    int fd=_wopen(path,_O_BINARY|_O_WRONLY|_O_TRUNC);Check(fd>=0,"open expanded PMX fixture");
    Check(_write(fd,bytes.data(),unsigned(bytes.size()))==bytes.size(),"write expanded PMX");_close(fd);
    fd=_wopen(path,_O_BINARY|_O_RDONLY);_lseek(fd,3,SEEK_SET);
    auto model=std::make_unique<mdl::ModelRecord>();PathResolutionWorkspace paths{};
    auto* raw=reinterpret_cast<unsigned char*>(model.get());
    Check(LoadPMX(raw,&renderer,0,0,paths,fd),"load expanded display PMX");
    Check(mdl::DisplayGroupCount(*model)>=300&&mdl::FacialFrameCount(*model)==600,"all groups and facial display items survive PMX load");
    Check(mdl::FrameTargetIndex(model->displayFrames[599])==0,"last facial item retains its morph index");
    Check(mdl::FrameGroupIndex(model->displayFrames[599])==299,"last facial item retains its custom display group above the byte limit");
    Check(text_encoding::DisplayGroupName(mdl::DisplayGroups(raw)[300],false)==L"显示分组_299","custom display groups preserve complete Unicode names");
    Check(text_encoding::BoneName(model->boneTable[0],false)==L"超过十四字符的完整骨骼名称_左侧_\U0001f31f","PMX preserves complete Unicode bone identity");
#if !MMD_ORIGINAL_PROFILE
    Check(owned_text::Count() == baseline + 8, "display frame temporary text registrations are released after load");
#endif
    ModelDispose(raw);Check(DeleteFileW(path)!=FALSE,"expanded PMX is closed and disposable");
    Check(owned_text::Count() == baseline, "successful PMX disposal releases all text registrations");
}
void CustomMorphDisplay() {
    auto bytes = AfterBone();
    Put(bytes, 3u);
    for (const auto* name : {L"Special", L"Brow", L"Eye"}) {
        Text(bytes, name); Text(bytes, L"");
        Put(bytes, static_cast<unsigned char>(1));
        Put(bytes, static_cast<unsigned char>(1)); Put(bytes, 0u);
    }
    Put(bytes, 6u);
    auto frame = [&](const wchar_t* name, unsigned char special,
                     const std::vector<std::pair<unsigned char, signed char>>& entries) {
        Text(bytes, name); Text(bytes, L""); Put(bytes, special);
        Put(bytes, static_cast<unsigned>(entries.size()));
        for (const auto& entry : entries) {
            Put(bytes, entry.first); Put(bytes, entry.second);
        }
    };
    frame(L"Root", 1, {{0, 0}});
    frame(L"Facial", 1, {{1, 0}});
    frame(L"手动添加的眉毛显示分组_\U0001f31f", 0, {{1, 1}, {1, 1}});
    frame(L"混合骨骼和表情", 0, {{0, 0}, {1, 2}, {0, 1}, {1, -1}, {1, 3}});
    frame(L"空显示组", 0, {});
    frame(L"重复引用", 0, {{1, 1}});
    Put(bytes, 0u); Put(bytes, 0u);

    wchar_t directory[MAX_PATH]{}, path[MAX_PATH]{};
    Check(GetTempPathW(MAX_PATH, directory) &&
          GetTempFileNameW(directory, L"grp", 0, path), "create grouped PMX fixture");
    int fd = _wopen(path, _O_BINARY | _O_WRONLY | _O_TRUNC);
    Check(fd >= 0 && _write(fd, bytes.data(), unsigned(bytes.size())) == bytes.size(),
          "write grouped PMX fixture");
    _close(fd); fd = _wopen(path, _O_BINARY | _O_RDONLY);
    Check(fd >= 0 && _lseek(fd, 3, SEEK_SET) == 3, "open grouped PMX fixture");
    auto model = std::make_unique<mdl::ModelRecord>(); PathResolutionWorkspace paths{};
    auto* raw = reinterpret_cast<unsigned char*>(model.get());
    Check(LoadPMX(raw, &renderer, 0, 0, paths, fd), "load grouped PMX fixture");
    Check(mdl::DisplayGroupCount(*model) == 7 && mdl::FacialFrameCount(*model) == 5,
          "custom and empty display groups survive while invalid morph references are dropped");
    const unsigned expectedGroups[] = {1, 2, 2, 3, 5};
    const unsigned expectedMorphs[] = {0, 1, 1, 2, 1};
    for (unsigned i = 0; i < 5; ++i) {
        Check(mdl::FrameGroupIndex(model->displayFrames[i]) == expectedGroups[i],
              "each morph reference retains its source display group");
        Check(mdl::FrameTargetIndex(model->displayFrames[i]) == expectedMorphs[i],
              "morph order and duplicate references survive display group loading");
    }
    const auto* groups = mdl::DisplayGroups(raw);
    Check(text_encoding::DisplayGroupName(groups[3], false) == L"手动添加的眉毛显示分组_\U0001f31f" &&
          text_encoding::DisplayGroupName(groups[3], true) == L"手动添加的眉毛显示分组_\U0001f31f",
          "custom group preserves its Unicode name and empty English name fallback");
    Check(text_encoding::DisplayGroupName(groups[5], false) == L"空显示组",
          "empty group keeps its position without shifting later morph groups");
    const auto* boneFrames = mdl::RigidGroups(raw);
    Check(model->rigidBodyCount == 1 && mdl::FrameGroupIndex(boneFrames[0]) == 4 &&
          mdl::FrameTargetIndex(boneFrames[0]) == 0,
          "mixed display group retains valid bone and morph entries under the same UI group");
    ModelDispose(raw);
    Check(DeleteFileW(path) != FALSE, "grouped PMX fixture remains disposable");
}
void TextCapacityAndRetry() {
#if !MMD_ORIGINAL_PROFILE
    const auto baseline = owned_text::Count();
    auto open = [](const Bytes& bytes, wchar_t (&path)[MAX_PATH]) {
        wchar_t directory[MAX_PATH]{};
        Check(GetTempPathW(MAX_PATH, directory) && GetTempFileNameW(directory, L"pmx", 0, path), "create capacity fixture");
        int fd = _wopen(path, _O_BINARY | _O_WRONLY | _O_TRUNC);
        Check(fd >= 0 && _write(fd, bytes.data(), unsigned(bytes.size())) == bytes.size(), "write capacity fixture");
        _close(fd); fd = _wopen(path, _O_BINARY | _O_RDONLY);
        Check(fd >= 0 && _lseek(fd, 3, SEEK_SET) == 3, "open capacity fixture"); return fd;
    };
    auto rawText = [](Bytes& bytes, const wchar_t* value, unsigned units) {
        Put(bytes, units * unsigned(sizeof(wchar_t)));
        const auto* begin = reinterpret_cast<const unsigned char*>(value);
        bytes.insert(bytes.end(), begin, begin + units * sizeof(wchar_t));
    };
    {
        auto bytes = Header(0);
        wchar_t title[64]{}; title[0] = L'P'; title[63] = L'X'; rawText(bytes, title, 64);
        for (int i = 0; i < 3; ++i) Text(bytes, L"");
        Put(bytes, 0u); Put(bytes, 0u); // no vertices or indices
        Put(bytes, 1u); Text(bytes, L"unused-texture.png"); Put(bytes, 0u); // no materials
        Put(bytes, 1u); const wchar_t bone[] = {L'B', 0, L'x', L'y'};
        rawText(bytes, bone, 4); Text(bytes, L"");
        for (int i = 0; i < 3; ++i) Put(bytes, 0.f);
        Put(bytes, static_cast<unsigned char>(255)); Put(bytes, 0u); Put(bytes, static_cast<unsigned short>(0));
        for (int i = 0; i < 3; ++i) Put(bytes, 0.f);
        Put(bytes, 1u); Text(bytes, L""); Text(bytes, L"");
        Put(bytes, static_cast<unsigned char>(1)); Put(bytes, static_cast<unsigned char>(1)); Put(bytes, 0u);
        Put(bytes, 0u); Put(bytes, 0u); // no display frames or rigids
        wchar_t path[MAX_PATH]{}; const int fd = open(bytes, path);
        auto model = std::make_unique<mdl::ModelRecord>(); PathResolutionWorkspace paths{};
        auto* raw = reinterpret_cast<unsigned char*>(model.get());
        Check(LoadPMX(raw, &renderer, 0, 0, paths, fd), "load early NUL and generated PMX names");
        auto capacity = [](const wchar_t* pointer, std::size_t bytes) {
            owned_text::Allocation value;
            return owned_text::Find(pointer, value) && value.bytes == bytes;
        };
        Check(capacity(model->pmxTextBuffers[0], 130) && wcscmp(model->pmxTextBuffers[0], L"P") == 0,
            "PMX header tracks payload capacity beyond early NUL");
        for (int i = 1; i < 4; ++i) Check(capacity(model->pmxTextBuffers[i], 40), "generated header text retains fixed allocation");
        Check(capacity(model->boneTable[0].jpText, 10) && capacity(model->boneTable[0].enText, 4),
            "bone payload and fallback record distinct actual capacities");
        Check(capacity(model->morphs[0].jpText, 40) &&
            capacity(model->morphs[0].enText, (wcslen(model->morphs[0].jpText) + 1) * sizeof(wchar_t)),
            "empty morph placeholder and fallback record distinct capacities");
        Check(owned_text::Count() == baseline + 8, "temporary texture capacity is released after successful load");
        ModelDispose(raw); Check(DeleteFileW(path), "capacity fixture closes");
        Check(owned_text::Count() == baseline, "early NUL model disposal releases complete allocation registry");
    }
    {
        auto model = std::make_unique<mdl::ModelRecord>(); PathResolutionWorkspace paths{};
        auto* raw = reinterpret_cast<unsigned char*>(model.get());
        for (auto& pointer : model->pmxTextBuffers) { pointer = owned_text::AllocateBytes(40); wcscpy_s(pointer, 20, L"old"); }
        model->boneTable = static_cast<mdl::BoneRecord*>(std::calloc(1, sizeof(mdl::BoneRecord))); model->boneCount = 1;
        Check(model->boneTable != nullptr, "allocate prior retry table");
        auto* oldBones = model->boneTable;
        oldBones[0].jpText = owned_text::AllocateBytes(40); wcscpy_s(oldBones[0].jpText, 20, L"old bone");
        auto* oldTitle = model->pmxTextBuffers[0]; auto* oldBoneName = oldBones[0].jpText;
        for (int retry = 0; retry < 2; ++retry) {
            auto bytes = Header(2); Put(bytes, 1u);
            wchar_t path[MAX_PATH]{}; const int fd = open(bytes, path);
            Check(!LoadPMX(raw, &renderer, 0, 0, paths, fd), "repeated malformed header fails safely");
            Check(model->pmxTextBuffers[0] == oldTitle && model->boneTable == oldBones &&
                oldBones[0].jpText == oldBoneName && model->boneCount == 1 && owned_text::Count() == baseline + 5,
                "retry rollback preserves prior owning text and paired table bound");
            Check(DeleteFileW(path), "malformed retry file closes");
        }
        auto bytes = Geometry(); Put(bytes, 0u); Put(bytes, 0u); Put(bytes, 7u);
        wchar_t path[MAX_PATH]{}; const int fd = open(bytes, path);
        bool memory = false; failAllocationSize = sizeof(mdl::BoneRecord) * 7;
        try { (void)LoadPMX(raw, &renderer, 0, 0, paths, fd); } catch (const std::bad_alloc&) { memory = true; }
        failAllocationSize = 0;
        Check(memory && model->boneTable == oldBones && model->boneCount == 1 &&
            oldBones[0].jpText == oldBoneName && model->pmxTextBuffers[0] == oldTitle &&
            owned_text::Count() == baseline + 5, "failed table allocation restores prior count and releases only new text");
        Check(DeleteFileW(path), "exception closes PMX reader");
        ModelDispose(raw);
        Check(owned_text::Count() == baseline, "malformed and exceptional retries remain safely disposable");
    }
#endif
}
void OwnToonBoundaries() {
    const auto baseline = owned_text::Count();
    unsigned cases = 0;
    for (bool buffered : {false, true}) {
        fileio::bufferedReads = buffered;
        for (const unsigned width : {1u, 2u, 4u}) {
            const int maximum = width == 1 ? 127 : width == 2 ? 32767 : 0x7fffffff;
            for (const unsigned textures : {0u, 1u}) for (const int toon : {-1, 0, 1, maximum}) {
                auto bytes = Geometry(); bytes[12] = static_cast<unsigned char>(width);
                const auto index = [&](int value) {
                    if (width == 1) Put(bytes, static_cast<std::int8_t>(value));
                    else if (width == 2) Put(bytes, static_cast<std::int16_t>(value));
                    else Put(bytes, static_cast<std::int32_t>(value));
                };
                Put(bytes, textures); if (textures) Text(bytes, L"");
                Put(bytes, 1u); Text(bytes); Text(bytes);
                for (int i = 0; i < 11; ++i) Put(bytes, 0.f);
                Put(bytes, static_cast<unsigned char>(0));
                for (int i = 0; i < 5; ++i) Put(bytes, 0.f);
                index(-1); index(-1); Put(bytes, static_cast<unsigned char>(0));
                Put(bytes, static_cast<unsigned char>(0)); index(toon); Text(bytes, L""); Put(bytes, 0u);
                Put(bytes, 1u); Text(bytes); Text(bytes);
                for (int i = 0; i < 3; ++i) Put(bytes, 0.f);
                Put(bytes, static_cast<unsigned char>(255)); Put(bytes, 0u);
                Put(bytes, static_cast<unsigned short>(0));
                for (int i = 0; i < 3; ++i) Put(bytes, 0.f);
                for (int i = 0; i < 4; ++i) Put(bytes, 0u);
                wchar_t directory[MAX_PATH]{}, path[MAX_PATH]{};
                Check(GetTempPathW(MAX_PATH, directory) && GetTempFileNameW(directory, L"toon", 0, path),
                    "create own-toon fixture");
                int fd = _wopen(path, _O_BINARY | _O_WRONLY | _O_TRUNC);
                Check(fd >= 0 && _write(fd, bytes.data(), unsigned(bytes.size())) == bytes.size(),
                    "write own-toon fixture");
                _close(fd); fd = _wopen(path, _O_BINARY | _O_RDONLY);
                Check(fd >= 0 && _lseek(fd, 3, SEEK_SET) == 3, "open own-toon PMX");
                auto model = std::make_unique<mdl::ModelRecord>(); PathResolutionWorkspace paths{};
                auto* raw = reinterpret_cast<unsigned char*>(model.get());
                Check(LoadPMX(raw, &renderer, 0, 0, paths, fd),
                    "ordinary loader accepts absent, empty or out-of-range own toon without an invalid read");
                const auto* material = mdl::Materials(raw);
                Check(model->materialCount == 1 && material[0].toonReference == 0xFF &&
                    material[0].toonPath[0] == L'\0', "missing own toon clears its path and reference");
                Check(model->boneCount == 1 && text_encoding::BoneName(model->boneTable[0], false) == L"A",
                    "each texture index width leaves the following bone data aligned");
                ModelDispose(raw); Check(DeleteFileW(path) != FALSE, "own-toon fixture remains disposable");
                Check(owned_text::Count() == baseline, "own-toon load/disposal preserves text ownership");
                ++cases;
            }
        }
    }
    std::printf("PASS %u own-toon boundary cases, buffered and unbuffered, 1/2/4-byte indices\n", cases);
}
struct CallbackInput {
    enum class Result { normal, error, oversized, eof };
    int descriptor;
    std::size_t offset;
    Result result;
    unsigned faults = 0, closes = 0;
    static int Read(void* context, int descriptor, void* buffer, unsigned count) noexcept {
        auto& input = *static_cast<CallbackInput*>(context);
        Check(input.descriptor == descriptor && !input.closes, "PMX callback descriptor still open");
        if (input.result != Result::normal) {
            const auto position = _telli64(descriptor);
            Check(position >= 0, "PMX callback physical position");
            if (static_cast<std::size_t>(position) >= input.offset) {
                ++input.faults;
                if (input.result == Result::oversized) return static_cast<int>(count) + 1;
                return input.result == Result::eof ? 0 : -1;
            }
            // Split an otherwise valid physical refill exactly at the fault.
            count = (std::min)(count, static_cast<unsigned>(input.offset - position));
        }
        return _read(descriptor, buffer, count);
    }
    static int Close(void* context, int descriptor) noexcept {
        auto& input = *static_cast<CallbackInput*>(context);
        Check(input.descriptor == descriptor && !input.closes++, "PMX callback closes once");
        return _close(descriptor);
    }
};
void CallbackReads() {
    const auto baseline = owned_text::Count();
    auto bytes = AfterBone();
    for (int i = 0; i < 3; ++i) Put(bytes, std::uint32_t{0}); // morphs, frames, rigid bodies
    const auto joints = bytes.size();
    Put(bytes, std::uint32_t{0});
    using Result = CallbackInput::Result;
    const auto run = [&](Result result, std::size_t offset, bool omitJoints = false) {
        wchar_t directory[MAX_PATH]{}, path[MAX_PATH]{};
        Check(GetTempPathW(MAX_PATH, directory) && GetTempFileNameW(directory, L"cbp", 0, path),
              "create PMX callback fixture");
        const auto size = static_cast<unsigned>(omitJoints ? joints : bytes.size());
        const int fd = _wopen(path, _O_BINARY | _O_RDWR | _O_TRUNC);
        Check(fd >= 0 && _write(fd, bytes.data(), size) == static_cast<int>(size) &&
              _lseek(fd, 3, SEEK_SET) == 3, "open PMX callback fixture after signature");
        CallbackInput input{fd, offset, result};
        const fileio::DescriptorCallbacks callbacks{&input, CallbackInput::Read, CallbackInput::Close};
        auto model = std::make_unique<mdl::ModelRecord>();
        auto* raw = reinterpret_cast<unsigned char*>(model.get());
        PathResolutionWorkspace paths{};
        const bool expected = result == Result::normal;
        Check(LoadPMXWithCallbacks(raw, &renderer, 0, 0, paths, fd, &callbacks) == expected &&
              (model->loadComplete != 0) == expected, "only complete callback input publishes a model");
        Check(input.closes == 1 && input.faults <= 1, "PMX stops on failed field and closes exactly once");
        if (expected)
            Check(model->boneCount == 1 && text_encoding::BoneName(model->boneTable[0], false) == L"A",
                  "valid callback input preserves bone data");
        ModelDispose(raw);
        Check(owned_text::Count() == baseline && DeleteFileW(path), "callback PMX releases text and descriptor");
    };
    run(Result::normal, 0);
    run(Result::normal, 0, true);
    run(Result::error, joints - 4);       // mandatory rigid count
    run(Result::oversized, joints - 4);
    run(Result::eof, joints - 2);         // partial mandatory count
    run(Result::eof, joints);             // physical bytes remain
    run(Result::error, joints, true);     // failing read at a legal EOF
    run(Result::eof, joints + 1);         // partial optional count
}
void JointCountBoundaries() {
    const auto baseline = owned_text::Count();
    auto complete = AfterBone();
    for (int section = 0; section < 4; ++section)
        Put(complete, std::uint32_t{0});  // morphs, display frames, rigid bodies, joints
    constexpr auto countSize = sizeof(std::uint32_t);
    for (std::size_t kept = 0; kept <= countSize; ++kept) {
        auto bytes = complete;
        bytes.resize(complete.size() - countSize + kept);
        wchar_t directory[MAX_PATH]{}, path[MAX_PATH]{};
        Check(GetTempPathW(MAX_PATH, directory) &&
              GetTempFileNameW(directory, L"jnt", 0, path), "create joint count fixture");
        int fd = _wopen(path, _O_BINARY | _O_WRONLY | _O_TRUNC);
        Check(fd >= 0 && _write(fd, bytes.data(), unsigned(bytes.size())) == bytes.size(),
              "write joint count fixture");
        _close(fd);
        fd = _wopen(path, _O_BINARY | _O_RDONLY);
        Check(fd >= 0 && _lseek(fd, 3, SEEK_SET) == 3, "open joint count fixture");
        auto model = std::make_unique<mdl::ModelRecord>();
        auto* raw = reinterpret_cast<unsigned char*>(model.get());
        PathResolutionWorkspace paths{};
        const bool expected = kept == 0 || kept == countSize;
        Check(LoadPMX(raw, &renderer, 0, 0, paths, fd) == expected,
              "accept clean legacy EOF or complete zero count; reject partial zero count");
        Check((model->loadComplete != 0) == expected && !model->jointCount && !model->jointTable,
              "partial joint count never completes or initializes a joint table");
        ModelDispose(raw);
        Check(owned_text::Count() == baseline, "joint count cases leave no owned PMX text");
        Check(DeleteFileW(path) != FALSE, "joint count fixture closes on every route");
    }
}
void DisplayRootBoneBoundaries() {
    const auto baseline = owned_text::Count();
    // Covers frames[0].entries[0] == {type=0, index=-1} (as seen in 钱树里/主树.pmx)
    // and an index past boneCount (boneCount == 1 in AfterBone()).
    for (std::int8_t rootIdx : {std::int8_t(-1), std::int8_t(1)}) {
        auto bytes = AfterBone(L"Root");
        Put(bytes, std::uint32_t{0}); // morphs
        Put(bytes, std::uint32_t{2}); // display frames
        Text(bytes, L"Root"); Text(bytes, L"Root");
        bytes.push_back(1); // special
        Put(bytes, std::uint32_t{1}); // entry count
        bytes.push_back(0); // bone entry
        bytes.push_back(static_cast<std::uint8_t>(rootIdx));
        Text(bytes, L"\x8868\x60C5"); Text(bytes, L"Facial");
        bytes.push_back(1); // special
        Put(bytes, std::uint32_t{0}); // entry count
        Put(bytes, std::uint32_t{0}); // rigid bodies
        Put(bytes, std::uint32_t{0}); // joints
        wchar_t directory[MAX_PATH]{}, path[MAX_PATH]{};
        Check(GetTempPathW(MAX_PATH, directory) &&
              GetTempFileNameW(directory, L"drb", 0, path), "create root bone fixture");
        int fd = _wopen(path, _O_BINARY | _O_WRONLY | _O_TRUNC);
        Check(fd >= 0 && _write(fd, bytes.data(), unsigned(bytes.size())) == bytes.size(),
              "write root bone fixture");
        _close(fd);
        fd = _wopen(path, _O_BINARY | _O_RDONLY);
        Check(fd >= 0 && _lseek(fd, 3, SEEK_SET) == 3, "open root bone fixture");
        auto model = std::make_unique<mdl::ModelRecord>();
        auto* raw = reinterpret_cast<unsigned char*>(model.get());
        PathResolutionWorkspace paths{};
        Check(LoadPMX(raw, &renderer, 0, 0, paths, fd),
              "out-of-range displayRootBone falls back safely without crashing");
        Check(model->displayRootBone == 0 && model->loadComplete != 0 &&
              mdl::DisplayGroups(raw) != nullptr &&
              std::strcmp(mdl::DisplayGroups(raw)[0].name, "Root") == 0,
              "fallback root bone points to bone 0 and populates displayGroups[0]");
        ModelDispose(raw);
        Check(owned_text::Count() == baseline, "root bone cases leave no owned PMX text");
        Check(DeleteFileW(path) != FALSE, "root bone fixture closes cleanly");
    }
}
int main() {
    ExpandedDisplay();
    TextCapacityAndRetry();
    OwnToonBoundaries();
    unsigned cases = 0;
    for (bool buffered : {false, true}) {
        fileio::bufferedReads = buffered;
        CustomMorphDisplay();
        DisplayRootBoneBoundaries();
        JointCountBoundaries();
        CallbackReads();
        for (int name = 0; name < 4; ++name) {
            for (unsigned prefix : {1u, 3u, 2u, 0x80000000u, 0xFFFFFFFEu}) {
                auto bytes = Header(name); Put(bytes, prefix); Reject(bytes); ++cases;
            }
            for (int available = 0; available < 4; ++available) {
                auto bytes = Header(name); bytes.insert(bytes.end(), available, 0);
                Reject(bytes); ++cases;
            }
        }
        // Failure in the first entry must not free uninitialised later pointers.
        for (int texture = 0; texture < 3; ++texture) {
            auto bytes = Geometry(); Put(bytes, 3u);
            for (int i = 0; i < texture; ++i) Text(bytes);
            Put(bytes, 1u); Reject(bytes); ++cases;
        }
        for (int language = 0; language < 2; ++language) {
            auto material = Geometry(); Put(material, 0u); Put(material, 1u);
            if (language) Text(material);
            Put(material, 2u); Reject(material); ++cases;
            auto bone = Bones(); if (language) Text(bone);
            Put(bone, 1u); Reject(bone); ++cases;
            auto morph = AfterBone(); Put(morph, 1u); if (language) Text(morph);
            Put(morph, 2u); Reject(morph); ++cases;
            auto display = AfterBone(); Put(display, 0u); Put(display, 1u);
            if (language) Text(display);
            Put(display, 1u); Reject(display); ++cases;
        }
        for (const auto* name : {L"A", L""}) {
            auto bytes = AfterBone(name); Put(bytes, 1u); Put(bytes, 1u);
            Reject(bytes, *name ? L"A" : L"Null_00"); ++cases;
        }
    }
    std::printf("PASS %u malformed PMX text cases, buffered and unbuffered\n", cases);
    std::puts("PASS 10 PMX joint count boundary cases, buffered and unbuffered");
    std::puts("PASS 16 PMX callback input cases, buffered and unbuffered");
}
