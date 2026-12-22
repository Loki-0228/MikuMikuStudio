#include <winioctl.h>

namespace storage_junction {

using FileState = std::pair<std::string, DWORD>;

static FileState State(const fs::path& path) {
    const auto attributes = GetFileAttributesW(path.c_str());
    CHECK(attributes != INVALID_FILE_ATTRIBUTES);
    CHECK(!(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)));
    return {ReadFile(path), attributes};
}

static std::vector<FileState> PublicChain(const fs::path& target) {
    std::vector<FileState> chain;
    for (const auto* suffix : {L"", L"1"})
        for (const auto& member : VersionMembers(target.native() + suffix))
            chain.push_back(State(member));
    for (const auto* suffix : {L"11", L"111"})
        for (const auto& member : VersionMembers(target.native() + suffix))
            CHECK(!fs::exists(member));
    return chain;
}

struct Handle {
    HANDLE value;
    explicit Handle(HANDLE opened) : value(opened) { CHECK(value != INVALID_HANDLE_VALUE); }
    Handle(const Handle&) = delete;
    ~Handle() { CloseHandle(value); }
};

// The destination and link are direct children of a fresh private directory.
// RemoveDirectoryW removes the junction itself and never enumerates the target.
struct Junction {
    fs::path path;
    BY_HANDLE_FILE_INFORMATION created{};
    bool owned = false;
    explicit Junction(const fs::path& dir, const fs::path& name) : path(name) {
        CHECK(path.parent_path() == dir && dir == fs::canonical(dir));
        CHECK(CreateDirectoryW(path.c_str(), nullptr));
        Handle handle(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        CHECK(GetFileInformationByHandle(handle.value, &created));
        owned = true;
    }
    void Connect(const fs::path& destination) const {
        CHECK(destination.parent_path() == path.parent_path() && fs::canonical(destination) == destination);
        const std::wstring display = destination.native(), substitute = L"\\??\\" + display;
        const auto subBytes = substitute.size() * sizeof(wchar_t), displayBytes = display.size() * sizeof(wchar_t);
        struct Header {
            DWORD tag;
            WORD length, reserved, substituteOffset, substituteLength, displayOffset, displayLength;
        };
        static_assert(sizeof(Header) == 16);
        std::vector<unsigned char> data(sizeof(Header) + subBytes + displayBytes + 2 * sizeof(wchar_t));
        CHECK(data.size() <= MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
        const Header header{IO_REPARSE_TAG_MOUNT_POINT, WORD(data.size() - 8), 0, 0, WORD(subBytes),
                            WORD(subBytes + sizeof(wchar_t)), WORD(displayBytes)};
        std::memcpy(data.data(), &header, sizeof(header));
        std::memcpy(data.data() + sizeof(header), substitute.data(), subBytes);
        std::memcpy(data.data() + sizeof(header) + header.displayOffset, display.data(), displayBytes);
        Handle handle(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        DWORD done = 0;
        CHECK(DeviceIoControl(handle.value, FSCTL_SET_REPARSE_POINT, data.data(), DWORD(data.size()), nullptr, 0, &done, nullptr));
    }
    bool Remove() noexcept {
        if (!owned) return true;
        const HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                          nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return false;
        BY_HANDLE_FILE_INFORMATION current{};
        const bool same = GetFileInformationByHandle(handle, &current) &&
            current.dwVolumeSerialNumber == created.dwVolumeSerialNumber &&
            current.nFileIndexHigh == created.nFileIndexHigh && current.nFileIndexLow == created.nFileIndexLow;
        const bool removed = same && RemoveDirectoryW(path.c_str());
        CloseHandle(handle);
        if (removed) owned = false;
        return removed;
    }
    ~Junction() { Remove(); }
};

static std::string RecoveryError(const fs::path& target) {
    try { RecoverProjectPair(target); }
    catch (const std::exception& error) { return error.what(); }
    return {};
}

static void CheckCleanup(const fs::path& root) {
    const auto dir = fs::canonical(root) / L"junction-cleanup";
    CHECK(fs::create_directory(dir));
    const auto target = dir / L"scene.pmm", prior = fs::path(target.native() + L"1"), caller = dir / L"stage.pmm";
    const auto destination = dir / L"destination", sentinel = destination / L"sentinel.bin", parked = dir / L"parked";
    CHECK(fs::create_directory(destination));
    Write(sentinel, "destination must survive recovery");
    const auto originalSentinel = State(sentinel);
    auto seed = SeedRetainedPair(target, caller);
    const auto historicEffect = mikumikustudio::pmm_paths::Effect(prior);
    const auto historicAttributes = State(historicEffect).second;
    CHECK(SetFileAttributesW(historicEffect.c_str(), historicAttributes | FILE_ATTRIBUTE_HIDDEN));
    const auto originalChain = PublicChain(target);
    Write(caller, "new interrupted PMM");
    seed.project.records["example.a"] = StoredInt(903);
    bool interrupted = false;
    CHECK(Throws([&] {
        PublishProjectPair(target, caller, seed.project, false, [&](unsigned step) {
            if (step == 1) { interrupted = true; throw std::runtime_error("interrupt after forward decision"); }
        }, true);
    }));
    CHECK(interrupted);
    const auto prefix = target.native() + L".mms-" + Wide(seed.project.saveId);
    const fs::path journal = target.native() + L".mms-save.json", mainStage = prefix + L".new-pmm", sideStage = prefix + L".new-json";
    // Force recovery to choose rollback, then stop it at stage cleanup using
    // normal Win32 sharing. The public chain and the rollback journal are now
    // stable before the junction is introduced.
    CHECK(MoveFileW(mainStage.c_str(), parked.c_str()));
    {
        Handle held(CreateFileW(sideStage.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(RecoveryError(target) == "remove recovery stage (Win32 32)");
    }
    CHECK(MoveFileW(parked.c_str(), mainStage.c_str()));
    CHECK(PublicChain(target) == originalChain);
    const auto rollbackJournal = State(journal);
    const auto mainState = State(mainStage), sideState = State(sideStage);
    const auto oldMain = fs::path(prefix + L".old-pmm"), oldSide = fs::path(prefix + L".old-json");
    const auto oldEffect = dir / (L".mms-" + Wide(seed.project.saveId) + L".old-emm");
    const auto savedMain = State(oldMain), savedSide = State(oldSide), savedEffect = State(oldEffect);
    for (const auto& stage : {mainStage, sideStage}) {
        const bool main = stage == mainStage;
        CHECK(stage.parent_path() == dir && parked.parent_path() == dir);
        CHECK(MoveFileW(stage.c_str(), parked.c_str()));
        Junction junction(dir, stage);
        junction.Connect(destination);
        const auto linkAttributes = GetFileAttributesW(stage.c_str());
        CHECK(linkAttributes != INVALID_FILE_ATTRIBUTES && (linkAttributes & FILE_ATTRIBUTE_REPARSE_POINT));
        CHECK(fs::equivalent(stage / sentinel.filename(), sentinel));
        for (int attempt = 0; attempt < 2; ++attempt) {
            CHECK(RecoveryError(target) == "inspect retained member (Win32 5)");
            CHECK(GetFileAttributesW(stage.c_str()) == linkAttributes);
            CHECK(State(sentinel) == originalSentinel && State(stage / sentinel.filename()) == originalSentinel);
            CHECK(State(parked) == (main ? mainState : sideState));
            CHECK(State(main ? sideStage : mainStage) == (main ? sideState : mainState));
            CHECK(State(oldMain) == savedMain && State(oldSide) == savedSide && State(oldEffect) == savedEffect);
            CHECK(State(journal) == rollbackJournal && PublicChain(target) == originalChain);
        }
        CHECK(junction.Remove());
        CHECK(MoveFileW(parked.c_str(), stage.c_str()));
    }
    for (int attempt = 0; attempt < 2; ++attempt) {
        RecoverProjectPair(target);
        CHECK(PublicChain(target) == originalChain && State(sentinel) == originalSentinel);
        for (const auto& path : {journal, mainStage, sideStage, oldMain, oldSide, oldEffect, parked})
            CHECK(!fs::exists(path));
    }
    PublishProjectPair(target, caller, seed.project, false, {}, true);
    for (int attempt = 0; attempt < 2; ++attempt) {
        RecoverProjectPair(target);
        CHECK(ReadFile(target) == ReadFile(caller) && SavedInt(ReadPluginProject(target).records.at("example.a")) == 903);
        CHECK(VersionBytes(prior) == seed.middle && VersionBytes(target.native() + L"11") == seed.oldest);
        for (const auto& member : VersionMembers(target.native() + L"111")) CHECK(!fs::exists(member));
        CHECK(State(sentinel) == originalSentinel);
    }
    std::cout << "PASS recovery cleanup junction stage=new-pmm,new-json rejected=2 retries=2\n";
}

static void CheckParentDirectory(const fs::path& root) {
    const auto dir = fs::canonical(root) / L"junction-parent-project";
    CHECK(fs::create_directory(dir));
    const auto destination = dir / L"destination", caller = destination / L"stage.pmm";
    CHECK(fs::create_directory(destination));
    const auto realTarget = destination / L"scene.pmm";
    const auto seed = SeedRetainedPair(realTarget, caller);
    const auto originalChain = PublicChain(realTarget);
    const auto sidecar = PluginSidecar(realTarget);
    CHECK(fs::exists(realTarget) && fs::exists(sidecar));
    CHECK(!fs::exists(realTarget.native() + L".mms-save.json"));

    Junction junction(dir, dir / L"linked-dir");
    junction.Connect(destination);
    const auto linkAttributes = GetFileAttributesW(junction.path.c_str());
    CHECK(linkAttributes != INVALID_FILE_ATTRIBUTES && (linkAttributes & FILE_ATTRIBUTE_REPARSE_POINT));
    const auto linkedTarget = junction.path / L"scene.pmm";
    const auto linkedAbsent = junction.path / L"absent.pmm";
    CHECK(fs::equivalent(linkedTarget, realTarget));

    for (int attempt = 0; attempt < 2; ++attempt) {
        CHECK(!RecoveryError(linkedTarget).empty());
        CHECK(!RecoveryError(linkedAbsent).empty());
        CHECK(Throws([&] { (void)ReadPluginProject(linkedTarget); }));
        CHECK(GetFileAttributesW(junction.path.c_str()) == linkAttributes);
        CHECK(PublicChain(realTarget) == originalChain);
        CHECK(!fs::exists(realTarget.native() + L".mms-save.lock"));
        CHECK(!fs::exists(realTarget.native() + L".mms-save.json"));
        CHECK(!fs::exists(destination / L"absent.pmm.mms-save.lock"));
    }
    CHECK(junction.Remove());

    RecoverProjectPair(realTarget);
    const auto loaded = ReadPluginProject(realTarget);
    CHECK(loaded.saveId == seed.middleSave && PublicChain(realTarget) == originalChain);
    std::cout << "PASS recovery parent directory junction rejected=2 retries=2\n";
}
}
