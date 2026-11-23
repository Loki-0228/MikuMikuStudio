// Included from storage_checks.inc in plugin_abi_tests. These exercise the
// real Windows disk adapter with a synthetic provider, not real MME.
#include "../save_journal_fixture.hpp"
#include "mikumikustudio/plugin_storage.hpp"
#include <io.h>

namespace frozen_storage_checks {
namespace save = mikumikustudio::effect_save;
using mikumikustudio::pmm_paths::Effect;

#if !MMD_ORIGINAL_PROFILE
static fs::path backupWithFailedRetirement;
static decltype(&SetFileInformationByHandle) setFileInformation;
enum class RetirementFailure { StageMain, RestoreEffect, DiscardSidecar };
static RetirementFailure retirementFailure;
static unsigned rejectedRetirementCalls = 0;

static BOOL WINAPI RejectBackupRetirement(HANDLE file, FILE_INFO_BY_HANDLE_CLASS type, LPVOID data, DWORD size) {
    bool reject = false;
    if (type == FileRenameInfo && retirementFailure != RetirementFailure::DiscardSidecar) {
        reject = save_journal_fixture::MatchesHandlePath(file, backupWithFailedRetirement);
        if (retirementFailure == RetirementFailure::RestoreEffect && size >= sizeof(FILE_RENAME_INFO)) {
            const auto& rename = *static_cast<const FILE_RENAME_INFO*>(data);
            const std::wstring_view destination(rename.FileName, rename.FileNameLength / sizeof(wchar_t));
            reject = reject || destination == Effect(backupWithFailedRetirement).native();
        }
    } else if (retirementFailure == RetirementFailure::DiscardSidecar &&
        type == FileDispositionInfo && size == sizeof(FILE_DISPOSITION_INFO) &&
        static_cast<const FILE_DISPOSITION_INFO*>(data)->DeleteFile) {
        wchar_t name[MAX_PATH]{};
        const auto length = GetFinalPathNameByHandleW(file, name, MAX_PATH, FILE_NAME_NORMALIZED);
        if (length && length < MAX_PATH) {
            const fs::path path(name);
            reject = path.filename().native().find(L".mms-retire-") == 0 && path.extension() == L".json";
        }
    }
    if (reject) {
        ++rejectedRetirementCalls;
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    return setFileInformation(file, type, data, size);
}

static void CheckBackupRetirement(const fs::path& target, const fs::path& staged,
                                  const save::CapturedEffects& frozen) {
    PluginProject plugin;
    PublishFrozenProjectPair(target, staged, frozen, &plugin, true, false);
    const auto old = VersionBytes(target);
    const auto ownership = [](const fs::path&, int fd) {
        char marker = '\0';
        return _read(fd, &marker, 1) == 1 && marker == 'c';
    };
    const fs::path journal(target.native() + L".mms-save.json");
    const auto attempt = [&](RetirementFailure failure) {
        backupWithFailedRetirement = target;
        retirementFailure = failure;
        rejectedRetirementCalls = 0;
        CHECK(MH_Initialize() == MH_OK);
        struct RemoveHooks { ~RemoveHooks() { MH_Uninitialize(); } } cleanup;
        auto* set = reinterpret_cast<void*>(&SetFileInformationByHandle);
        CHECK(MH_CreateHook(set, reinterpret_cast<void*>(&RejectBackupRetirement),
            reinterpret_cast<void**>(&setFileInformation)) == MH_OK);
        CHECK(MH_EnableHook(set) == MH_OK);
        return DeletePluginBackup(target, ownership, true);
    };
    CHECK(attempt(RetirementFailure::StageMain) == BackupRemoval::NotRemoved);
    CHECK(rejectedRetirementCalls == 1 && VersionBytes(target) == old && !fs::exists(journal));
    CHECK(attempt(RetirementFailure::RestoreEffect) == BackupRemoval::CleanupIncomplete);
    CHECK(rejectedRetirementCalls == 2 && fs::exists(journal));
    RecoverProjectPair(target);
    CHECK(VersionBytes(target) == old && !fs::exists(journal));

    CHECK(attempt(RetirementFailure::DiscardSidecar) == BackupRemoval::CleanupIncomplete);
    CHECK(rejectedRetirementCalls == 1 && fs::exists(journal));
    CHECK(!fs::exists(target) && !fs::exists(Effect(target)) && !fs::exists(PluginSidecar(target)));
    fs::path retiredSidecar;
    for (const auto& file : fs::directory_iterator(target.parent_path())) {
        const auto name = file.path().filename().native();
        if (name.find(L".mms-retire-") == 0 && file.path().extension() == L".json")
            retiredSidecar = file.path();
    }
    CHECK(!retiredSidecar.empty());
    const fs::path movedSidecar(retiredSidecar.native() + L".original");
    fs::rename(retiredSidecar, movedSidecar);
    CHECK(fs::copy_file(movedSidecar, retiredSidecar));
    CHECK(Throws([&] { RecoverBackupRetirements(target.parent_path()); }));
    CHECK(ReadFile(retiredSidecar) == ReadFile(movedSidecar) && fs::exists(journal));
    CHECK(fs::remove(retiredSidecar));
    fs::rename(movedSidecar, retiredSidecar);
    std::ofstream(Effect(target), std::ios::binary) << "independent effect";
    RecoverBackupRetirements(target.parent_path());
    RecoverBackupRetirements(target.parent_path());
    CHECK(!fs::exists(retiredSidecar) && !fs::exists(journal));
    CHECK(!fs::exists(target) && !fs::exists(PluginSidecar(target)) && ReadFile(Effect(target)) == "independent effect");
    std::cout << "PASS backup retirement resumes rollback and cleanup without replacing external files\n";
}
#endif

static std::unique_ptr<const save::CapturedEffects> Capture(const fs::path& target,
    const std::string& bytes,save::SaveKind kind=save::SaveKind::Manual,bool wrongDigest=false) {
    save::Request request{9,{12,61,1,1,2,3,{5}},target.native(),Effect(target).native(),kind,true};
    save::CaptureCallbacks callbacks;
    callbacks.observe=[&]{return std::optional<save::CaptureIdentity>(request.identity);};
    callbacks.freeze=[&](const auto&,save::CaptureSink& sink) {
        CHECK(sink.Begin(bytes.size()) && sink.Append(bytes.data(),bytes.size()));
        return save::FreezeResult{save::FreezeStatus::Frozen,request.identity};
    };
    callbacks.validate=[&](const auto&,save::EffectBytes payload) {
        return std::string_view(reinterpret_cast<const char*>(payload.data),payload.size)==bytes;
    };
    callbacks.sha256=[&](save::EffectBytes payload,save::EffectDigest& digest) {
        digest=FrozenEffectSha256(payload);
        if (wrongDigest) digest[0]^=1;
        return true;
    };
    save::CaptureAdmission admission;
    auto attempt=admission.Capture(request,1024,callbacks);
    CHECK(attempt.status==save::CaptureStatus::Captured && attempt.snapshot);
    return std::move(attempt.snapshot);
}

static unsigned refusedExtendedDisposition=0;
static decltype(&SetFileInformationByHandle) originalDisposition;
static BOOL WINAPI RefuseExtendedDisposition(HANDLE file,FILE_INFO_BY_HANDLE_CLASS kind,LPVOID data,DWORD bytes) {
    if (static_cast<unsigned>(kind)==21) {
        ++refusedExtendedDisposition;
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return originalDisposition(file,kind,data,bytes);
}

static void CheckGuardedArchiveAndFallback(const fs::path& directory,const fs::path& staged,
                                           const std::string& oldEmm,const std::string& newEmm) {
    const auto target=directory/L"archive-metadata.pmm";
    const auto prior=fs::path(target.native()+L"1");
    auto oldMain=std::string(175321,'p');
    oldMain[65536]='r';
    Write(staged,oldMain);
    PluginProject data;
    PublishProjectPair(target,staged,data,true);
    const auto oldEffect=Effect(target);
    Write(oldEffect,oldEmm);
    const fs::path oldStream(oldEffect.native()+L":MmsFixture");
    const fs::path retainedStream(Effect(prior).native()+L":MmsFixture");
    const std::string stream(98765,'x');
    Write(oldStream,stream);
    const auto attributes=GetFileAttributesW(oldEffect.c_str());
    CHECK(attributes!=INVALID_FILE_ATTRIBUTES && SetFileAttributesW(oldEffect.c_str(),attributes|FILE_ATTRIBUTE_READONLY));
    WIN32_FILE_ATTRIBUTE_DATA metadata{};
    CHECK(GetFileAttributesExW(oldEffect.c_str(),GetFileExInfoStandard,&metadata));
    Write(staged,"captured PMM");
    auto frozen=Capture(target,newEmm);
    PublishFrozenProjectPair(target,staged,*frozen,&data,false,true);
    WIN32_FILE_ATTRIBUTE_DATA retained{};
    CHECK(GetFileAttributesExW(Effect(prior).c_str(),GetFileExInfoStandard,&retained));
    CHECK(ReadFile(prior)==oldMain && ReadFile(Effect(prior))==oldEmm &&
        ReadFile(retainedStream,stream.size())==stream && (retained.dwFileAttributes&FILE_ATTRIBUTE_READONLY) &&
        CompareFileTime(&metadata.ftLastWriteTime,&retained.ftLastWriteTime)==0);
    // Restore writable attributes for the fixture's ordinary directory cleanup.
    CHECK(SetFileAttributesW(Effect(prior).c_str(),attributes));

    const auto fallback=directory/L"fallback.pmm";
    auto fallbackEffects=Capture(fallback,newEmm);
    refusedExtendedDisposition=0;
    CHECK(MH_Initialize()==MH_OK);
    {
        struct RemoveHooks { ~RemoveHooks() { MH_Uninitialize(); } } hooks;
        auto* api=reinterpret_cast<void*>(&SetFileInformationByHandle);
        CHECK(MH_CreateHook(api,reinterpret_cast<void*>(&RefuseExtendedDisposition),
            reinterpret_cast<void**>(&originalDisposition))==MH_OK);
        CHECK(MH_EnableHook(api)==MH_OK);
        PublishFrozenProjectPair(fallback,staged,*fallbackEffects,nullptr,true,false);
    }
    CHECK(refusedExtendedDisposition==1 && ReadFile(fallback)=="captured PMM" && ReadFile(Effect(fallback))==newEmm);
    std::cout<<"PASS guarded save preserves archive attributes and streams; extended-class refusal uses legacy publication\n";
}

static void Run(const fs::path& root) {
    const auto directory=root/L"frozen-pair-recovery";
    fs::create_directories(directory);
    const auto staged=directory/L"stage.tmp";
    const auto journal=[](const fs::path& target) {return fs::path(target.native()+L".mms-save.json");};
    const std::string oldEmm="[Info]\r\nVersion = 3\r\n[Object]\r\nPmd1 = old.pmx\r\n[Effect]\r\nPmd1 = old.fx\r\n";
    const std::string newEmm="[Info]\r\nVersion = 3\r\n[Object]\r\nPmd1 = captured.pmx\r\n[Effect]\r\nPmd1 = captured.fx\r\n";
    for (unsigned stop=0;stop<=9;++stop) {
        const auto target=directory/(L"cut-"+std::to_wstring(stop)+L".pmm");
        PluginProject data;
        Write(staged,"old PMM FOV 31");
        data.records["example.a"]=StoredInt(31);
        PublishProjectPair(target,staged,data,true);
        Write(Effect(target),oldEmm);
        const auto previous=VersionBytes(target);
        // A historical companion is outside schema 4 and must stay intact.
        const auto prior=fs::path(target.native()+L"1");
        Write(prior,"independent earlier PMM");
        Write(Effect(prior),"independent earlier EMM");
        Write(staged,"captured PMM FOV 61");
        auto frozen=Capture(target,newEmm);
        data.records["example.a"]=StoredInt(61);
        bool hit=false;
        CHECK(Throws([&]{PublishFrozenProjectPair(target,staged,*frozen,&data,false,false,[&](unsigned point) {
            if(point==stop) { hit=true;throw std::runtime_error("owned SAVE-02 interruption"); }
        });}));
        CHECK(hit && fs::exists(journal(target))==(stop!=0));
        if (stop<=2) CHECK(VersionBytes(target)==previous);
        // While a current-project schema-4 record is present, .pmm1 remains
        // independently openable because this schema cannot touch retention.
        RecoverProjectPair(prior);
        CHECK(ReadFile(prior)=="independent earlier PMM" && ReadFile(Effect(prior))=="independent earlier EMM");
        const auto recovered=ReadPluginProject(target);
        CHECK(!fs::exists(journal(target)));
        if (stop<=1) CHECK(VersionBytes(target)==previous);
        else CHECK(ReadFile(target)=="captured PMM FOV 61" && ReadFile(Effect(target))==newEmm &&
            SavedInt(recovered.records.at("example.a"))==61);
        const auto first=VersionBytes(target);
        RecoverProjectPair(target);
        CHECK(VersionBytes(target)==first);
    }

    for (const unsigned stop : {1u, 2u, 9u}) {
        const auto target=directory/(L"retained-cut-"+std::to_wstring(stop)+L".pmm");
        const auto prior=fs::path(target.native()+L"1");
        PluginProject data;
        Write(staged,"old retained PMM");
        data.records["example.a"]=StoredInt(31);
        PublishProjectPair(target,staged,data,true);
        Write(Effect(target),oldEmm);
        const auto previous=VersionBytes(target);
        Write(staged,"new retained PMM");
        auto frozen=Capture(target,newEmm);
        data.records["example.a"]=StoredInt(61);
        bool hit=false;
        CHECK(Throws([&]{PublishFrozenProjectPair(target,staged,*frozen,&data,false,true,[&](unsigned point) {
            if(point==stop) { hit=true;throw std::runtime_error("owned retention interruption"); }
        });}));
        CHECK(hit && fs::exists(journal(target)));
        CHECK(Throws([&]{ReadPluginProject(prior);}));
        for (unsigned reopen=0;reopen<2;++reopen) {
            const auto recovered=ReadPluginProject(target);
            CHECK(!fs::exists(journal(target)));
            if(stop==1) {
                CHECK(VersionBytes(target)==previous);
                CHECK(!fs::exists(prior) && !fs::exists(Effect(prior)) && !fs::exists(PluginSidecar(prior)));
            } else {
                CHECK(ReadFile(target)=="new retained PMM" && ReadFile(Effect(target))==newEmm &&
                    SavedInt(recovered.records.at("example.a"))==61);
                CHECK(VersionBytes(prior)==previous && !fs::exists(fs::path(target.native()+L"2")));
            }
        }
    }

    const auto target=directory/L"original.pmm";
    auto frozen=Capture(target,newEmm,save::SaveKind::Incremental);
    Write(staged,"captured original profile PMM FOV 61");
    Write(Effect(target),"external companion");
    CHECK(Throws([&]{PublishFrozenProjectPair(target,staged,*frozen,nullptr,true,false);}));
    CHECK(!fs::exists(target) && ReadFile(Effect(target))=="external companion" && !fs::exists(journal(target)));
    CHECK(DeleteFileW(Effect(target).c_str())!=FALSE);
    CHECK(Throws([&]{PublishFrozenProjectPair(target,staged,*frozen,nullptr,true,false,[&](unsigned point) {
        if(point==0) Write(Effect(target),"late external companion");
    });}));
    CHECK(!fs::exists(target) && ReadFile(Effect(target))=="late external companion" && !fs::exists(journal(target)));
    CHECK(DeleteFileW(Effect(target).c_str())!=FALSE);
    const auto lock=CreateFileW((target.native()+L".mms-save.lock").c_str(),GENERIC_READ|GENERIC_WRITE,0,
        nullptr,CREATE_NEW,FILE_FLAG_DELETE_ON_CLOSE,nullptr);
    CHECK(lock!=INVALID_HANDLE_VALUE);
    PluginProject legacyData;
    CHECK(Throws([&]{PublishFrozenProjectPair(target,staged,*frozen,nullptr,true,false);}));
    CHECK(Throws([&]{PublishProjectPair(target,staged,legacyData,true);}));
    CHECK(CloseHandle(lock)!=FALSE);
    auto foreign=Capture(directory/L"other.pmm",newEmm);
    CHECK(Throws([&]{PublishFrozenProjectPair(target,staged,*foreign,nullptr,true,false);}));
    auto corrupted=Capture(target,newEmm,save::SaveKind::Incremental,true);
    CHECK(Throws([&]{PublishFrozenProjectPair(target,staged,*corrupted,nullptr,true,false);}));
    CHECK(!fs::exists(target) && !fs::exists(Effect(target)) && !fs::exists(journal(target)));
    const auto scratch=directory/L"pinned-pmm.tmp";
    const HANDLE source=CreateFileW(scratch.c_str(),GENERIC_READ|GENERIC_WRITE|DELETE,0,
        nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_DELETE_ON_CLOSE,nullptr);
    CHECK(source!=INVALID_HANDLE_VALUE);
    std::unique_ptr<void,decltype(&CloseHandle)> owner(source,&CloseHandle);
    const auto sourceBytes=ReadFile(staged);
    DWORD written=0;
    CHECK(WriteFile(source,sourceBytes.data(),DWORD(sourceBytes.size()),&written,nullptr) && written==sourceBytes.size());
    CHECK(FlushFileBuffers(source)!=FALSE);
    const auto proof=PublishFrozenProjectPair(target,source,*frozen,nullptr,true,false);
    owner.reset();
    CHECK(!fs::exists(scratch) && ReadFile(target)==sourceBytes);
    CHECK(proof.request.requestId==frozen->GetRequest().requestId && proof.pmmSha256==FileHash(target) &&
        proof.emmSha256==FrozenEffectSha256(frozen->Bytes()) && ReadFile(Effect(target))==newEmm &&
        !fs::exists(PluginSidecar(target)));
    CHECK(Throws([&]{PublishFrozenProjectPair(target,staged,*frozen,nullptr,true,true);}));
    CHECK(FileHash(target)==proof.pmmSha256 && ReadFile(Effect(target))==newEmm);
    CheckGuardedArchiveAndFallback(directory,staged,oldEmm,newEmm);
#if !MMD_ORIGINAL_PROFILE
    const auto backup = directory / L"retired-backup.pmm";
    CheckBackupRetirement(backup, staged, *Capture(backup, newEmm, save::SaveKind::Backup));
#endif
    std::cout<<"SAVE-02 Windows disk transaction and legacy lock coexistence PASS\n";
}
} // namespace frozen_storage_checks
