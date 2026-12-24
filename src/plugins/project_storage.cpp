#include "project_storage.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/plugin_storage.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "../io/project_recovery_journal.hpp"
#include "json.hpp"
#include "scene_digest.hpp"
#include "../io/effect_pair_transaction.hpp"
#include "../io/pmm_save_versions.hpp"
#include "../io/project_recovery_cleanup.hpp"
#include <array>
#include <cstddef>
#include <fcntl.h>
#include <fstream>
#include <io.h>
#include <new>
#include <optional>

namespace mikumikustudio::plugins {
namespace {
constexpr size_t kMaxSidecar = 96 * 1024 * 1024;
constexpr char hex[] = "0123456789abcdef";
constexpr char base64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
bool Hex(std::string_view s, size_t n) { return s.size() == n && s.find_first_not_of("0123456789abcdef") == s.npos; }
std::string HexBytes(const unsigned char* p, size_t n) { std::string s; s.reserve(n*2); for(size_t i=0;i<n;++i){s+=hex[p[i]>>4];s+=hex[p[i]&15];} return s; }
std::string Encode(const std::vector<unsigned char>& data) {
    std::string out; out.reserve((data.size()+2)/3*4);
    for (size_t i=0;i<data.size();i+=3) {
        const uint32_t v=(uint32_t(data[i])<<16)|(i+1<data.size()?uint32_t(data[i+1])<<8:0)|(i+2<data.size()?data[i+2]:0);
        out+=base64[v>>18];out+=base64[(v>>12)&63];out+=i+1<data.size()?base64[(v>>6)&63]:'=';out+=i+2<data.size()?base64[v&63]:'=';
    } return out;
}
std::vector<unsigned char> Decode(std::string_view s) {
    if(s.size()%4) throw std::invalid_argument("base64 length");
    auto digit=[](char c)->uint32_t {const auto* p=std::strchr(base64,c);if(!p||!c)throw std::invalid_argument("base64 character");return uint32_t(p-base64);};
    std::vector<unsigned char> out; out.reserve(s.size()/4*3);
    for(size_t i=0;i<s.size();i+=4){
        const auto a=digit(s[i]),b=digit(s[i+1]); const bool p=s[i+2]=='=',q=s[i+3]=='=';
        if((p&&!q)||((p||q)&&i+4!=s.size()))throw std::invalid_argument("base64 padding");
        const auto c=p?0:digit(s[i+2]),d=q?0:digit(s[i+3]);
        if((p&&(b&15))||(q&&!p&&(c&3)))throw std::invalid_argument("base64 unused bits");
        out.push_back(static_cast<unsigned char>((a<<2)|(b>>4)));
        if(!p)out.push_back(static_cast<unsigned char>((b<<4)|(c>>2)));
        if(!q)out.push_back(static_cast<unsigned char>((c<<6)|d));
    } return out;
}
struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle(){Close();}
    void Close() noexcept {
        if(value==INVALID_HANDLE_VALUE)return;
        const DWORD error=GetLastError();
        CloseHandle(value);
        value=INVALID_HANDLE_VALUE;
        SetLastError(error);
    }
};
struct FileFailure : std::runtime_error {
    DWORD error;
    FileFailure(const char* action,DWORD code):std::runtime_error(std::string(action)+" (Win32 "+std::to_string(code)+")"),error(code?code:ERROR_GEN_FAILURE){}
};
void Check(bool ok, const char* action) { if(!ok)throw FileFailure(action,GetLastError()); }
struct Lock {
    Handle parent;
    Handle file;
    explicit Lock(const fs::path& p) {
        const auto parentPath = p.has_parent_path() ? p.parent_path() : fs::path(L".");
        parent.value = CreateFileW(parentPath.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        Check(parent.value != INVALID_HANDLE_VALUE, "project parent directory");
        BY_HANDLE_FILE_INFORMATION parentInfo{};
        Check(GetFileInformationByHandle(parent.value, &parentInfo) != FALSE, "inspect project parent directory");
        if (!(parentInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (parentInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw FileFailure("project parent directory", ERROR_ACCESS_DENIED);

        file.value=CreateFileW((p.native()+L".mms-save.lock").c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL|FILE_FLAG_DELETE_ON_CLOSE|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        Check(file.value!=INVALID_HANDLE_VALUE,"project lock");
        BY_HANDLE_FILE_INFORMATION lockInfo{};
        Check(GetFileInformationByHandle(file.value,&lockInfo)!=FALSE,"inspect project lock");
        if(lockInfo.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))
            throw FileFailure("project lock",ERROR_ACCESS_DENIED);
    }
};
using StageIdentity = std::optional<BY_HANDLE_FILE_INFORMATION>;

bool SameFile(const BY_HANDLE_FILE_INFORMATION& a,const BY_HANDLE_FILE_INFORMATION& b) {
    return a.dwVolumeSerialNumber==b.dwVolumeSerialNumber && a.nFileIndexHigh==b.nFileIndexHigh &&
        a.nFileIndexLow==b.nFileIndexLow;
}

void OpenStage(Handle& file,const fs::path& path,StageIdentity& identity,bool guarded=false) {
    const DWORD access=guarded ? GENERIC_READ|GENERIC_WRITE|DELETE : GENERIC_WRITE|FILE_READ_ATTRIBUTES;
    const DWORD flags=FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT|(guarded ? FILE_FLAG_DELETE_ON_CLOSE|FILE_FLAG_BACKUP_SEMANTICS : 0);
    file.value=CreateFileW(path.c_str(),access,0,nullptr,CREATE_NEW,flags,nullptr);
    Check(file.value!=INVALID_HANDLE_VALUE,"create staged file");
    BY_HANDLE_FILE_INFORMATION info{};
    Check(GetFileInformationByHandle(file.value,&info)!=FALSE,"inspect created stage");
    if(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))
        throw FileFailure("inspect created stage",ERROR_ACCESS_DENIED);
    identity=info;
}

void WriteStage(HANDLE file,std::string_view bytes) {
    size_t offset=0;while(offset<bytes.size()){DWORD n=0;const DWORD count=DWORD(std::min<size_t>(bytes.size()-offset,1024*1024));Check(WriteFile(file,bytes.data()+offset,count,&n,nullptr)!=FALSE&&n==count,"write staged file");offset+=n;}
    Check(FlushFileBuffers(file)!=FALSE,"flush staged file");
}

void WriteDurable(const fs::path& p,std::string_view bytes,StageIdentity& identity) {
    Handle file;
    OpenStage(file,p,identity);
    WriteStage(file.value,bytes);
}
struct CopyDestination {
    StageIdentity& identity;
    Handle file;
    DWORD error=ERROR_SUCCESS;
};

DWORD CALLBACK CaptureCopyDestination(LARGE_INTEGER,LARGE_INTEGER,LARGE_INTEGER,LARGE_INTEGER,
                                      DWORD,DWORD,HANDLE,HANDLE destination,LPVOID context) {
    auto& copy=*static_cast<CopyDestination*>(context);
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(destination,&info)) {
        copy.error=GetLastError();
        return PROGRESS_STOP;
    }
    copy.identity=info;
    HANDLE owned=INVALID_HANDLE_VALUE;
    const auto process=GetCurrentProcess();
    if(!DuplicateHandle(process,destination,process,&owned,0,FALSE,DUPLICATE_SAME_ACCESS)) {
        copy.error=GetLastError();
        return PROGRESS_STOP;
    }
    copy.file.value=owned;
    return PROGRESS_QUIET;
}

void CopyDurable(const fs::path& from,const fs::path& to,StageIdentity& identity) {
    {
        Handle source;
        source.value=CreateFileW(from.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
        Check(source.value!=INVALID_HANDLE_VALUE,"inspect copy source");
        BY_HANDLE_FILE_INFORMATION info{};
        Check(GetFileInformationByHandle(source.value,&info)!=FALSE,"inspect copy source");
        if(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))
            throw FileFailure("inspect copy source",ERROR_ACCESS_DENIED);
    }
    // The destination handle exists from the first stream callback. Keep a
    // duplicate to flush the same file after CopyFileEx has applied metadata.
    CopyDestination copy{identity};
    const BOOL copied=CopyFileExW(from.c_str(),to.c_str(),CaptureCopyDestination,&copy,nullptr,COPY_FILE_FAIL_IF_EXISTS);
    if(copy.error!=ERROR_SUCCESS)throw FileFailure("inspect copied stage",copy.error);
    Check(copied!=FALSE,"copy project file");
    if(!identity || copy.file.value==INVALID_HANDLE_VALUE)
        throw FileFailure("capture copied stage identity",ERROR_INVALID_HANDLE);
    Check(FlushFileBuffers(copy.file.value)!=FALSE,"flush copied file");
}
void Move(const fs::path& from,const fs::path& to,bool replace=true){Check(MoveFileExW(from.c_str(),to.c_str(),MOVEFILE_WRITE_THROUGH|(replace?MOVEFILE_REPLACE_EXISTING:0))!=FALSE,"publish project file");}
struct Paths {
    fs::path main,side,journal,newMain,newSide,oldMain,oldSide,tempJournal,oldEffect;
    bool compactEffect, plugins;
    Paths(const fs::path& target,const std::string& id,bool compact=false,bool withPlugins=true):main(target),side(PluginSidecar(target)),journal(project_recovery::JournalPath(target)),compactEffect(compact),plugins(withPlugins){
        if(!Hex(id,32))throw std::invalid_argument("save ID");
        auto base=target.native()+L".mms-"+Wide(id);
        newMain=base+L".new-pmm";newSide=base+L".new-json";oldMain=base+L".old-pmm";oldSide=base+L".old-json";tempJournal=base+L".journal";
        // Existing v2 journals used the longer name. New journals explicitly
        // select a same-directory name independent of the project's filename.
        oldEffect=compactEffect?target.parent_path()/(L".mms-"+Wide(id)+L".old-emm"):
            fs::path(oldMain.native()+L".emm");
    }
    fs::path OldEffect() const { return oldEffect; }
};
bool Matches(const fs::path& p,const std::string& hash){
    if(hash.empty())return false;
    bool present=false;Check(pmm_versions::Exists(p,present),"inspect transaction member");
    return present&&FileHash(p)==hash;
}

struct StageHashes {
    std::string_view newMain, newSide, oldMain, oldSide;
};

std::string HashOpenFile(HANDLE file) {
    Digest digest;
    std::array<char,65536> bytes{};
    for (;;) {
        DWORD count=0;
        Check(::ReadFile(file,bytes.data(),DWORD(bytes.size()),&count,nullptr)!=FALSE,"hash recovery stage");
        if(!count)break;
        digest.Add(bytes.data(),count);
    }
    const auto result=digest.Finish();
    return HexBytes(result.data(),result.size());
}

std::string CopyFrozenMain(HANDLE source,HANDLE destination) {
    BY_HANDLE_FILE_INFORMATION sourceInfo{};
    Check(GetFileInformationByHandle(source, &sourceInfo) != FALSE, "inspect frozen PMM source");
    if ((sourceInfo.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        sourceInfo.nNumberOfLinks != 1)
        throw std::runtime_error("frozen PMM source is not an unaliased regular file");
    Check(SetFilePointerEx(source, LARGE_INTEGER{}, nullptr, FILE_BEGIN) != FALSE, "rewind frozen PMM source");

    Digest digest;
    std::array<char, 65536> bytes{};
    for (;;) {
        DWORD read = 0, written = 0;
        Check(::ReadFile(source, bytes.data(), DWORD(bytes.size()), &read, nullptr) != FALSE, "read frozen PMM source");
        if (!read) break;
        Check(WriteFile(destination, bytes.data(), read, &written, nullptr) != FALSE && written == read,
            "write frozen PMM stage");
        digest.Add(bytes.data(), read);
    }
    Check(FlushFileBuffers(destination) != FALSE, "flush frozen PMM stage");
    const auto result = digest.Finish();
    return HexBytes(result.data(), result.size());
}

bool OpenTransactionMemberForDelete(Handle& file,const fs::path& path,BY_HANDLE_FILE_INFORMATION& info,
                                    DWORD extraAccess=0,const char* operation="remove recovery stage") {
    // Keep the opened object stable from verification through rename or deletion.
    file.value=CreateFileW(path.c_str(),GENERIC_READ|DELETE|extraAccess,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if(file.value==INVALID_HANDLE_VALUE) {
        const DWORD error=GetLastError();
        if(error==ERROR_FILE_NOT_FOUND)return false;
        throw FileFailure(operation,error);
    }
    Check(GetFileInformationByHandle(file.value,&info)!=FALSE,"inspect retained member");
    if(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))
        throw FileFailure("inspect retained member",ERROR_ACCESS_DENIED);
    return true;
}

void OpenVerifiedStage(Handle& file,const fs::path& path,std::string_view expected,const char* member) {
    BY_HANDLE_FILE_INFORMATION info{};
    if(!OpenTransactionMemberForDelete(file,path,info))return;
    if(expected.empty()||HashOpenFile(file.value)!=expected)
        throw std::runtime_error(std::string("recovery stage changed outside interrupted save: ")+member);
}

BOOL MarkStageForDeletion(HANDLE file) {
    FILE_DISPOSITION_INFO disposition{TRUE};
    return SetFileInformationByHandle(file,FileDispositionInfo,&disposition,sizeof(disposition));
}

void DeleteOwnedStage(HANDLE file,const BY_HANDLE_FILE_INFORMATION& info) {
    const DWORD attributes=info.dwFileAttributes;
    const bool readOnly=(attributes&FILE_ATTRIBUTE_READONLY)!=0;
    const auto setAttributes=[&](DWORD value){
        FILE_BASIC_INFO basic{};
        basic.FileAttributes=value?value:FILE_ATTRIBUTE_NORMAL;
        return SetFileInformationByHandle(file,FileBasicInfo,&basic,sizeof(basic));
    };
    if(readOnly) {
        // Clearing READONLY affects all hard links to this file.
        if(info.nNumberOfLinks!=1)throw std::runtime_error("read-only stage has other links");
        Check(setAttributes(attributes&~FILE_ATTRIBUTE_READONLY)!=FALSE,"clear recovery stage read-only");
    }
    if(MarkStageForDeletion(file)!=FALSE)return;
    const DWORD deleteError=GetLastError();
    if(readOnly&&setAttributes(attributes)==FALSE) {
        const DWORD restoreError=GetLastError();
        const std::string detail="restore recovery stage attributes after remove error (Win32 "+
            std::to_string(deleteError)+")";
        throw FileFailure(detail.c_str(),restoreError);
    }
    throw FileFailure("remove recovery stage",deleteError);
}

void DiscardUnpublishedStage(const fs::path& path,const StageIdentity& identity) noexcept {
    if(!identity)return;
    try {
        Handle file;
        BY_HANDLE_FILE_INFORMATION info{};
        if(OpenTransactionMemberForDelete(file,path,info,FILE_WRITE_ATTRIBUTES)&&SameFile(*identity,info))
            DeleteOwnedStage(file.value,info);
    } catch(...) { /* Preserve the primary error and any file of uncertain ownership. */ }
}

struct JournalRecord {
    std::string bytes;
    StageIdentity identity;
};

bool SameJournal(const JournalRecord& expected, const JournalRecord& observed) {
    return expected.identity && observed.identity && SameFile(*expected.identity,*observed.identity) &&
        expected.bytes==observed.bytes;
}

std::string ReadJournalBytes(HANDLE file) {
    LARGE_INTEGER size{};
    Check(GetFileSizeEx(file,&size)!=FALSE,"size recovery record");
    if(size.QuadPart<0||size.QuadPart>1024*1024)throw std::runtime_error("recovery record size");
    std::string bytes(static_cast<size_t>(size.QuadPart),'\0');
    DWORD read=0;
    Check(::ReadFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&read,nullptr)!=FALSE,"read recovery record");
    if(read!=bytes.size())throw std::runtime_error("short recovery record");
    return bytes;
}

JournalRecord ReadJournal(HANDLE file) {
    BY_HANDLE_FILE_INFORMATION info{};
    Check(GetFileInformationByHandle(file,&info)!=FALSE,"inspect recovery record");
    if(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))
        throw FileFailure("inspect recovery record",ERROR_ACCESS_DENIED);
    return {ReadJournalBytes(file),info};
}

JournalRecord ReadJournal(const fs::path& path) {
    Handle file;
    file.value=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
    Check(file.value!=INVALID_HANDLE_VALUE,"open recovery record");
    return ReadJournal(file.value);
}

constexpr std::string_view kForwardDecision="MMS-SAVE-FORWARD\n";
constexpr std::string_view kRollbackDecision="MMS-SAVE-ROLLBACK\n";

struct ParsedJournal {
    Json json;
    bool forward=false;
    std::string_view partial;
};

ParsedJournal ParseJournal(std::string_view bytes) {
    const auto end=bytes.rfind('}');
    if(end==bytes.npos)throw std::invalid_argument("recovery record object");
    auto json=Json::Parse(bytes.substr(0,end+1));
    auto tail=bytes.substr(end+1);
    const auto start=tail.find_first_not_of(" \t\r\n");
    tail=start==tail.npos?std::string_view{}:tail.substr(start);
    if(json.At("schemaVersion").UInt()<2) {
        if(!tail.empty())throw std::invalid_argument("unexpected recovery decision");
        return {std::move(json)};
    }
    const auto initial=json.At("decision").String();
    bool forward=initial=="forward";
    if(!forward&&initial!="rollback")throw std::invalid_argument("retention decision");
    // A legacy record may start at either decision. Each transaction can
    // commit forward once and later fall back to rollback once.
    const auto consume=[&](std::string_view marker) {
        if(tail.substr(0,marker.size())!=marker)return false;
        tail.remove_prefix(marker.size());
        return true;
    };
    const auto partial=[&](std::string_view marker) {
        if(tail.size()>=marker.size()||marker.substr(0,tail.size())!=tail)
            throw std::invalid_argument("recovery decision trailer");
        return ParsedJournal{std::move(json),forward,tail};
    };
    if(!forward) {
        if(!consume(kForwardDecision))return partial(kForwardDecision);
        forward=true;
    }
    if(!consume(kRollbackDecision))return partial(kRollbackDecision);
    if(!tail.empty())throw std::invalid_argument("recovery decision trailer");
    return {std::move(json),false};
}

void RemoveJournal(const fs::path& path,const JournalRecord& expected) {
    Handle file;
    JournalRecord observed;
    BY_HANDLE_FILE_INFORMATION info{};
    if(!OpenTransactionMemberForDelete(file,path,info,0,"complete recovery record"))
        throw FileFailure("complete recovery record",ERROR_FILE_NOT_FOUND);
    observed.identity=info;
    observed.bytes=ReadJournalBytes(file.value);
    if(!SameJournal(expected,observed))throw std::runtime_error("recovery record changed before cleanup");
    Check(MarkStageForDeletion(file.value)!=FALSE,"complete recovery record");
}

// Remove owned stages before the recovery journal. Until the journal is gone
// a stage failure leaves authentic recovery evidence for a later retry;
// deleting it first would drop that record. The continuation runs after the
// regular stages and before the journal.
template<class FinishStages>
void Cleanup(const Paths& p,const StageHashes& hashes,const JournalRecord& journal,FinishStages&& finishStages){
    // Verify all surviving regular stages before removing any of them. A
    // name that was absent at verification never gets reopened for deletion.
    std::array<Handle,4> stages;
    OpenVerifiedStage(stages[0],p.newMain,hashes.newMain,"new PMM");
    OpenVerifiedStage(stages[1],p.oldMain,hashes.oldMain,"previous PMM");
    if(p.plugins) {
        OpenVerifiedStage(stages[2],p.newSide,hashes.newSide,"new plugin sidecar");
        OpenVerifiedStage(stages[3],p.oldSide,hashes.oldSide,"previous plugin sidecar");
    }
    // The successful journal move already consumed tempJournal. A file that
    // later appears at that name was never part of this recovery.
    project_recovery::CompleteCleanup(stages,[](Handle& stage) {
        if(stage.value==INVALID_HANDLE_VALUE)return;
        Check(MarkStageForDeletion(stage.value)!=FALSE,"remove recovery stage");
        stage.Close();
    },finishStages,[&]{RemoveJournal(p.journal,journal);});
}
void Cleanup(const Paths& p,const StageHashes& hashes,const JournalRecord& journal){Cleanup(p,hashes,journal,[]{});}
std::string MemberHash(const fs::path& path) {
    bool present = false;
    Check(pmm_versions::Exists(path,present),"inspect retained member");
    return present ? FileHash(path) : std::string{};
}

// A journal is a snapshot of the two expected generations. Check each
// destination again at its own installation point, after the other member
// may have moved. A vacant name must remain create-only even during recovery.
void RecoverMember(const fs::path& staged, const fs::path& active,
                   const std::string& desired, const std::string& other) {
    const auto current = MemberHash(active);
    if (current == desired) return;
    if (!current.empty() && current != other)
        throw std::runtime_error("project changed outside interrupted save");
    if (desired.empty()) {
        Handle file;
        OpenVerifiedStage(file, active, other, "incomplete new file");
        if (file.value != INVALID_HANDLE_VALUE)
            Check(MarkStageForDeletion(file.value) != FALSE, "remove incomplete new file");
        return;
    }
    if (!Matches(staged, desired)) throw std::runtime_error("recovery source changed before publication");
    Move(staged, active, !current.empty());
}

void ResolvePair(const Paths& p,const std::string& nm,const std::string& ns,const std::string& om,const std::string& os,bool forward){
    if(forward){
        RecoverMember(p.newMain,p.main,nm,om);
        if(p.plugins)RecoverMember(p.newSide,p.side,ns,os);
        Check(Matches(p.main,nm)&&(!p.plugins||Matches(p.side,ns)),"verify recovered pair");
    }else{
        if((!om.empty()&&!Matches(p.main,om)&&!Matches(p.oldMain,om))||(p.plugins&&!os.empty()&&!Matches(p.side,os)&&!Matches(p.oldSide,os)))throw std::runtime_error("neither saved pair is recoverable");
        RecoverMember(p.oldMain,p.main,om,nm);
        if(p.plugins)RecoverMember(p.oldSide,p.side,os,ns);
        Check(MemberHash(p.main)==om&&(!p.plugins||MemberHash(p.side)==os),"verify restored previous pair");
    }
}

using Level = std::array<std::string,3>;
using Chain = std::vector<Level>;

void RenamePinnedMember(HANDLE file, const fs::path& to) {
    const auto name = fs::absolute(to).native();
    const auto nameBytes = name.size() * sizeof(wchar_t);
    std::vector<std::byte> buffer(sizeof(FILE_RENAME_INFO) + nameBytes);
    auto* rename = ::new (buffer.data()) FILE_RENAME_INFO{};
    rename->FileNameLength = static_cast<DWORD>(nameBytes);
    std::memcpy(buffer.data() + offsetof(FILE_RENAME_INFO, FileName), name.c_str(), nameBytes + sizeof(wchar_t));
    // A late arrival at the destination makes the rename fail in the filesystem.
    Check(SetFileInformationByHandle(file, FileRenameInfo, rename, static_cast<DWORD>(buffer.size())) != FALSE,
          "rename retained member");
}

void MoveRetainedMember(const fs::path& from, const fs::path& to, std::string_view expected,
                        bool unaliased=false) {
    Handle file;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!OpenTransactionMemberForDelete(file, from, info, 0, "open retained member for rename") ||
        (unaliased && info.nNumberOfLinks!=1) || HashOpenFile(file.value) != expected)
        throw std::runtime_error("retention source changed before rename");
    RenamePinnedMember(file.value, to);
}
// A v2 journal contains only hashes and level count; every filename is
// derived from the requested target and the validated transaction ID.
class Archive {
    pmm_versions::Retention locks_;
    std::vector<std::vector<fs::path>> names_;
    Chain before_;
    struct Rename { size_t from, member; };
    std::vector<Rename> moves_;
    size_t members_ = 3;

    Level Observe(size_t level) const {
        Level result{};
        for(size_t i=0;i<members_;++i)result[i]=MemberHash(names_[level][i]);
        return result;
    }
    void SetUp(const Paths& p,size_t count) {
        if(!pmm_paths::IsProject(p.main))throw std::invalid_argument("retention requires a PMM target");
        members_=p.plugins?3:2;
        Check(locks_.Plan(p.main,p.plugins,names_,count),"lock retained version chain");
    }
    void FinishPlan(const Paths& p) {
        if(before_.size()<2||before_.front()[0].empty()||before_.back()!=Level{})
            throw std::invalid_argument("invalid retention endpoints");
        for(size_t i=before_.size()-1;i>0;--i) {
            if(before_[i-1]==Level{})throw std::invalid_argument("empty interior retention level");
            for(size_t member=0;member<members_;++member)
                if(!before_[i-1][member].empty())moves_.push_back({i-1,member});
        }
        // Install verified, flushed copies of the active generation by
        // rename. A failed copy can never leave a partial public .pmm1/.emm1.
        names_[0] = {p.oldMain,p.OldEffect(),p.oldSide};
        names_[0].resize(members_);
    }
public:
    void Prepare(const Paths& p,const std::string& om,const std::string& os,StageIdentity& createdEffect) {
        SetUp(p,0);
        for(size_t i=0;i<names_.size();++i)before_.push_back(Observe(i));
        if(before_.front()[0]!=om||before_.front()[2]!=os)
            throw std::runtime_error("active project changed while preparing retention");
        const auto& emm=before_.front()[1];
        if(!emm.empty())CopyDurable(names_[0][1],p.OldEffect(),createdEffect);
        if(MemberHash(p.OldEffect())!=emm)throw std::runtime_error("verify staged historical EMM");
        FinishPlan(p);
    }
    template<class Copy>
    void PrepareFrozen(const Paths& p, const Level& previous, const Copy& copy) {
        SetUp(p, 0);
        for (size_t i = 0; i < names_.size(); ++i) before_.push_back(Observe(i));
        if (before_.front() != previous) throw std::runtime_error("active frozen project changed while staging its archive");
        const std::array<fs::path, 3> retained{p.oldMain, p.OldEffect(), p.oldSide};
        for (size_t member = 0; member < members_; ++member) {
            if (previous[member].empty()) continue;
            copy(names_[0][member], retained[member], member);
        }
        FinishPlan(p);
    }
    void Load(const Paths& p,const Json& j,const std::string& om,const std::string& os) {
        members_=p.plugins?3:2;
        const auto& rows=j.At("versions").Items();
        if(rows.size()<2||rows.size()>250)throw std::invalid_argument("retention depth");
        for(const auto& row:rows) {
            const auto& values=row.Items();
            if(values.size()!=members_)throw std::invalid_argument("retention member count");
            Level hashes{};
            for(size_t i=0;i<members_;++i) {
                hashes[i]=values[i].String();
                if(!hashes[i].empty()&&!Hex(hashes[i],64))throw std::invalid_argument("retention hash");
            }
            before_.push_back(std::move(hashes));
        }
        if(before_.front()[0]!=om||before_.front()[2]!=os)throw std::invalid_argument("retention active hashes");
        SetUp(p,rows.size());
        FinishPlan(p);
    }
    std::string Fields() const {
        std::string fields=",\"versions\":[";
        for(size_t i=0;i<before_.size();++i) {
            if(i)fields+=',';
            const auto& h=before_[i];
            fields+="[\""+h[0]+"\",\""+h[1]+"\"";
            if(members_==3)fields+=",\""+h[2]+"\"";
            fields+="]";
        }
        return fields+"]";
    }
    const Level& Previous() const { return before_.front(); }

    void Align(const Paths& p,bool forward,bool validateOnly=false,const std::string* activeEffect=nullptr,
               const Level* pinnedStages=nullptr) const {
        if(MemberHash(pmm_paths::Effect(p.main))!=(activeEffect ? *activeEffect : before_.front()[1]))
            throw std::runtime_error("active EMM changed outside interrupted save");
        Chain actual(names_.size()), projected=before_;
        for(size_t i=1;i<names_.size();++i)actual[i]=Observe(i);
        // The sum of occupied public level numbers increases on every rename,
        // even when two generations have identical hashes. Match a complete
        // reachable prefix before changing anything; holes are significant.
        size_t done=0;
        while(!std::equal(actual.begin()+1,actual.end(),projected.begin()+1)) {
            if(done==moves_.size())throw std::runtime_error("retained chain changed outside interrupted save");
            const auto op=moves_[done++];
            projected[op.from+1][op.member].swap(projected[op.from][op.member]);
        }
        const size_t goal=forward?moves_.size():0;
        // Validate the entire proposed suffix before the first mutation. In
        // particular, do not partially undo history into an occupied stage.
        actual[0]=validateOnly&&pinnedStages?*pinnedStages:Observe(0);
        for(size_t cursor=done;cursor!=goal;) {
            const auto op=moves_[forward?cursor:cursor-1];
            auto& from=actual[op.from+(forward?0:1)][op.member];
            auto& to=actual[op.from+(forward?1:0)][op.member];
            if(from!=before_[op.from][op.member]||!to.empty())
                throw std::runtime_error("retention move conflicts with existing file");
            from.swap(to);
            if(forward)++cursor;else --cursor;
        }
        if(!forward) {
            for(size_t member : {size_t{0},size_t{2}}) {
                if(member>=members_)continue;
                const auto& expected=before_.front()[member];
                const auto& active=member==0?p.main:p.side;
                if(!expected.empty()&&MemberHash(active)!=expected&&actual[0][member]!=expected)
                    throw std::runtime_error("previous active member is not recoverable");
            }
        }
        if(validateOnly)return;
        while(done!=goal) {
            const auto op=moves_[forward?done:done-1];
            const auto& from=names_[op.from+(forward?0:1)][op.member];
            const auto& to=names_[op.from+(forward?1:0)][op.member];
            MoveRetainedMember(from,to,before_[op.from][op.member]);
            if(forward)++done;else --done;
        }
    }
    void Verify(bool forward) const {
        for(size_t i=1;i<names_.size();++i)
            if(Observe(i)!=before_[forward?i-1:i])throw std::runtime_error("verify retained version chain");
    }
    // Called between the regular stage removals and the journal deletion.
    // Only the transaction's own rolled-back EMM copy is removed, and only
    // after its recorded generation hash and regular-file form are verified.
    void DiscardRolledBackEffect(const Paths& p) const {
        const auto& expected=before_.front()[1];
        Handle file;
        BY_HANDLE_FILE_INFORMATION info{};
        if(!OpenTransactionMemberForDelete(file,p.OldEffect(),info,FILE_WRITE_ATTRIBUTES))return;
        if(expected.empty()||HashOpenFile(file.value)!=expected)
            throw std::runtime_error("rolled-back EMM stage does not match its saved generation");
        DeleteOwnedStage(file.value,info);
    }
};

// Keep the canonical journal present and pin the exact object from identity
// verification through the durable write. An interrupted append leaves the
// prior complete decision readable with, at most, a prefix of the next one.
void ChangeDecision(const Paths& p,JournalRecord& expected,bool forward) {
    Handle file;
    file.value=CreateFileW(p.journal.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_WRITE_THROUGH,nullptr);
    Check(file.value!=INVALID_HANDLE_VALUE,"open recovery decision");
    auto observed=ReadJournal(file.value);
    if(!SameJournal(expected,observed))throw std::runtime_error("retention journal was replaced");
    const auto decision=ParseJournal(observed.bytes);
    if(decision.forward==forward)throw std::logic_error("retention decision already recorded");
    const auto marker=forward?kForwardDecision:kRollbackDecision;
    const auto remaining=marker.substr(decision.partial.size());
    observed.bytes.append(remaining);
    DWORD written=0;
    Check(WriteFile(file.value,remaining.data(),static_cast<DWORD>(remaining.size()),&written,nullptr)!=FALSE,
        "write recovery decision");
    if(written!=remaining.size())throw FileFailure("short recovery decision write",ERROR_WRITE_FAULT);
    Check(FlushFileBuffers(file.value)!=FALSE,"flush recovery decision");
    expected=std::move(observed);
}
std::string ArchiveRecord(const Paths& p,const std::string& base,const Archive& archive) {
    return base+archive.Fields()+(p.compactEffect?",\"effectStage\":1":"")+
        ",\"decision\":\"rollback\"}";
}
std::string RecordBase(unsigned schema,const std::string& id,const std::string& nm,const std::string& ns,
                       const std::string& om,const std::string& os) {
    if(schema==3)return "{\"schemaVersion\":3,\"members\":\"pmm-emm\",\"saveId\":\""+id+
        "\",\"newMain\":\""+nm+"\",\"oldMain\":\""+om+"\"";
    return "{\"schemaVersion\":"+std::to_string(schema)+",\"saveId\":\""+id+"\",\"newMain\":\""+nm+
        "\",\"newSide\":\""+ns+"\",\"oldMain\":\""+om+"\",\"oldSide\":\""+os+"\"";
}

namespace effects = effect_save::transaction;
using FrozenNames = std::array<fs::path,effects::MemberCount>;

bool SafeFrozenPath(const fs::path& path) {
    if (!path.is_absolute() || path.native() != path.lexically_normal().native() ||
        path.native().find(L'\0') != std::wstring::npos) return false;
    // Do not interpret Win32 aliases, alternate streams, or device paths as
    // transaction members. Stages are always siblings of the canonical PMM.
    const auto root = path.root_name().native();
    // Start with ordinary local DOS syntax. UNC/device paths need their own
    // durability and rename acceptance before they can be admitted.
    if (root.size()!=2 || root[1]!=L':' || path.filename().empty() ||
        !((root[0]>=L'A' && root[0]<=L'Z') || (root[0]>=L'a' && root[0]<=L'z'))) return false;
    for (const auto& component : path.relative_path()) {
        const auto value = component.native();
        if (value.empty() || value.back() == L'.' || value.back() == L' ' ||
            value.find_first_of(L"<>:\"|?*") != std::wstring::npos) return false;
        const auto stem=Lower(value.substr(0,value.find(L'.')));
        if (stem==L"con" || stem==L"prn" || stem==L"aux" || stem==L"nul" ||
            (stem.size()==4 && (stem.substr(0,3)==L"com" || stem.substr(0,3)==L"lpt") &&
             ((stem[3]>=L'0' && stem[3]<=L'9') || stem[3]==L'\u00B9' ||
                 stem[3]==L'\u00B2' || stem[3]==L'\u00B3')))
            return false;
    }
    return true;
}

struct FrozenPaths {
    Paths journal;
    FrozenNames active, staged, displaced;
    FrozenPaths(const fs::path& target,const std::string& id,bool withPlugin)
        : journal(target,id,true,withPlugin),
          active{target,pmm_paths::Effect(target),PluginSidecar(target)},
          staged{journal.newMain,target.parent_path()/(L".mms-"+Wide(id)+L".new-emm"),journal.newSide},
          displaced{journal.oldMain,journal.OldEffect(),journal.oldSide} {
        if (!SafeFrozenPath(target) || !pmm_paths::IsProject(target) ||
            !SafeFrozenPath(active[effects::Effect]) || SamePath(target,active[effects::Effect]))
            throw std::invalid_argument("invalid frozen project target");
    }

    Paths ArchiveStages() const {
        auto result = journal;
        result.oldMain += L".retain";
        result.oldEffect += L".retain";
        result.oldSide += L".retain";
        return result;
    }
};

std::string FrozenMemberHash(const fs::path& path) {
    Handle file;
    // MMHack interprets exactly GENERIC_READ as an MME open notification.
    // This inspection is not an effect load and may run on the save worker.
    file.value=CreateFileW(path.c_str(),GENERIC_READ|FILE_READ_ATTRIBUTES,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if (file.value==INVALID_HANDLE_VALUE) {
        const auto error=GetLastError();
        if (error==ERROR_FILE_NOT_FOUND) return {};
        throw FileFailure("inspect frozen project member",error);
    }
    BY_HANDLE_FILE_INFORMATION info{};
    Check(GetFileInformationByHandle(file.value,&info)!=FALSE,"inspect frozen project member");
    if (info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT) ||
        info.nNumberOfLinks!=1)
        throw std::runtime_error("frozen project member is not an unaliased regular file");
    return HashOpenFile(file.value);
}

BOOL SetStageDeleteOnClose(HANDLE file,bool enabled) {
    // FileDispositionInfo with DeleteFile=FALSE cannot clear an on-close
    // flag set at creation. Probe the extended class on the actual volume.
    // The SDK excludes FileDispositionInfoEx when targeting Windows 7.
    constexpr auto dispositionEx=static_cast<FILE_INFO_BY_HANDLE_CLASS>(21);
    constexpr DWORD deleteFile=0x01, onClose=0x08;
    DWORD flags=onClose|(enabled ? deleteFile : 0);
    return SetFileInformationByHandle(file,dispositionEx,&flags,sizeof(flags));
}

constexpr DWORD kOrdinaryArchiveAttributes=FILE_ATTRIBUTE_READONLY|FILE_ATTRIBUTE_HIDDEN|
    FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_ARCHIVE|FILE_ATTRIBUTE_NORMAL|FILE_ATTRIBUTE_TEMPORARY|
    FILE_ATTRIBUTE_NOT_CONTENT_INDEXED;

bool CanGuardFrozenArchive(const FrozenPaths& paths,const Level& previous) {
    for(size_t i=0;i<previous.size();++i) {
        if(previous[i].empty())continue;
        const auto attributes=GetFileAttributesW(paths.active[i].c_str());
        if(attributes==INVALID_FILE_ATTRIBUTES||(attributes&~kOrdinaryArchiveAttributes))return false;
    }
    return true;
}

void CopyGuardedArchive(const fs::path& from,HANDLE to,FILE_BASIC_INFO& metadata,std::string_view expected) {
    Handle source;
    source.value=CreateFileW(from.c_str(),GENERIC_READ|FILE_READ_ATTRIBUTES,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
    Check(source.value!=INVALID_HANDLE_VALUE,"open frozen archive source");
    BY_HANDLE_FILE_INFORMATION info{};
    Check(GetFileInformationByHandle(source.value,&info)!=FALSE,"inspect frozen archive source");
    if(info.nNumberOfLinks!=1||(info.dwFileAttributes&~kOrdinaryArchiveAttributes))
        throw std::runtime_error("frozen archive source attributes changed");
    Check(GetFileInformationByHandleEx(source.value,FileBasicInfo,&metadata,sizeof(metadata))!=FALSE,
        "capture frozen archive attributes");
    metadata.ChangeTime={}; // The filesystem owns the change time of the copy.

    // Preserve named data streams and extended attributes on the guarded
    // destination, without applying backup privileges or security metadata.
    {
        struct Streams {
            HANDLE from,to;
            LPVOID reader=nullptr,writer=nullptr;
            ~Streams() {
                DWORD ignored=0;
                if(reader)BackupRead(from,nullptr,0,&ignored,TRUE,FALSE,&reader);
                if(writer)BackupWrite(to,nullptr,0,&ignored,TRUE,FALSE,&writer);
            }
        } streams{source.value,to};
        std::array<BYTE,65536> buffer{};
        for(;;) {
            DWORD read=0,written=0;
            Check(BackupRead(source.value,buffer.data(),DWORD(buffer.size()),&read,FALSE,FALSE,&streams.reader)!=FALSE,
                "read frozen archive streams");
            if(!read)break;
            Check(BackupWrite(to,buffer.data(),read,&written,FALSE,FALSE,&streams.writer)!=FALSE&&written==read,
                "write frozen archive streams");
        }
    }
    Check(FlushFileBuffers(to)!=FALSE,"flush guarded frozen archive stage");
    Check(SetFilePointerEx(to,LARGE_INTEGER{},nullptr,FILE_BEGIN)!=FALSE,"rewind guarded frozen archive stage");
    if(HashOpenFile(to)!=expected)throw std::runtime_error("staged frozen archive member changed");
}

effects::Observation ObserveFrozen(const FrozenPaths& paths,const effects::Generation& generation,
                                  bool pinnedStages=false) {
    effects::Observation result;
    for (std::size_t i=0;i<effects::MemberCount;++i) if (generation.Contains(i)) {
        result.active[i]=FrozenMemberHash(paths.active[i]);
        result.staged[i]=pinnedStages?generation.fresh[i]:FrozenMemberHash(paths.staged[i]);
        result.displaced[i]=FrozenMemberHash(paths.displaced[i]);
    }
    return result;
}

void RemoveFrozenMember(const fs::path& path,std::string_view expected) {
    Handle file;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!OpenTransactionMemberForDelete(file,path,info,FILE_WRITE_ATTRIBUTES) ||
        info.nNumberOfLinks!=1 || HashOpenFile(file.value)!=expected)
        throw std::runtime_error("frozen project member changed before removal");
    DeleteOwnedStage(file.value,info);
}

void ApplyFrozen(const FrozenPaths& paths,const effects::Generation& generation,
                 const effects::Plan& plan,const std::function<void(unsigned)>& check={}) {
    unsigned point=3;
    for (const auto& move : plan.moves) {
        const auto i=move.member;
        switch (move.action) {
        case effects::Action::DisplacePrevious:
            MoveRetainedMember(paths.active[i],paths.displaced[i],generation.previous[i],true);break;
        case effects::Action::InstallFresh:
            MoveRetainedMember(paths.staged[i],paths.active[i],generation.fresh[i],true);break;
        case effects::Action::RemoveFresh:
            RemoveFrozenMember(paths.active[i],generation.fresh[i]);break;
        case effects::Action::RestorePrevious:
            MoveRetainedMember(paths.displaced[i],paths.active[i],generation.previous[i],true);break;
        }
        if (check) check(point);
        ++point;
    }
    const auto result=ObserveFrozen(paths,generation);
    const auto verification=effects::Resolve(generation,result,plan.forward);
    if (verification.forward!=plan.forward || !verification.moves.empty())
        throw std::runtime_error("incomplete frozen project publication");
}

void CleanupFrozen(const FrozenPaths& paths,const effects::Generation& generation,const JournalRecord& journal,
                   const Paths* rolledBackArchive=nullptr) {
    // Verify and pin surviving stages before deleting the first one. Keep the
    // journal present across cleanup errors and interrupted cleanup.
    std::array<Handle,3*effects::MemberCount> stages;
    std::array<BY_HANDLE_FILE_INFORMATION,3*effects::MemberCount> identities{};
    const auto verify=[&](std::size_t index,const fs::path& path,std::string_view hash) {
        if (OpenTransactionMemberForDelete(stages[index],path,identities[index],FILE_WRITE_ATTRIBUTES) &&
            (hash.empty() || identities[index].nNumberOfLinks!=1 || HashOpenFile(stages[index].value)!=hash))
            throw std::runtime_error("frozen project stage changed before cleanup");
    };
    for (std::size_t i=0;i<effects::MemberCount;++i) if (generation.Contains(i)) {
        verify(i,paths.staged[i],generation.fresh[i]);
        verify(i+effects::MemberCount,paths.displaced[i],generation.previous[i]);
    }
    if (rolledBackArchive) {
        const std::array<fs::path, effects::MemberCount> retained{rolledBackArchive->oldMain,
            rolledBackArchive->OldEffect(), rolledBackArchive->oldSide};
        for (size_t i = 0; i < effects::MemberCount; ++i)
            if (generation.Contains(i)) verify(i + 2*effects::MemberCount, retained[i], generation.previous[i]);
    }
    for (std::size_t i=0;i<stages.size();++i) if (stages[i].value!=INVALID_HANDLE_VALUE) {
        DeleteOwnedStage(stages[i].value,identities[i]);
        stages[i].Close();
    }
    RemoveJournal(paths.journal.journal,journal);
}

void RecoverFrozen(const fs::path& target,const ParsedJournal& parsed,JournalRecord& record) {
    const auto& j=parsed.json;
    const bool retained = j.object.find("versions") != j.object.end();
    if (j.object.size()!=(retained ? 7u : 6u) || j.At("decision").String()!="rollback")
        throw std::invalid_argument("invalid frozen recovery record shape");
    const auto members=j.At("members").String();
    const bool withPlugin=members=="pmm-emm-json";
    if (!withPlugin && members!="pmm-emm") throw std::invalid_argument("frozen recovery members");
    const FrozenPaths paths(target,j.At("saveId").String(),withPlugin);
    effects::Generation generation{{},{},withPlugin};
    const auto readHashes=[&](const char* key,effects::Hashes& output,bool allowEmpty) {
        const auto& items=j.At(key).Items();
        if (items.size()!=(withPlugin?3u:2u)) throw std::invalid_argument("frozen recovery member count");
        for (std::size_t i=0;i<items.size();++i) {
            output[i]=items[i].String();
            if (!(allowEmpty && output[i].empty()) && !Hex(output[i],64))
                throw std::invalid_argument("frozen recovery member hash");
        }
    };
    readHashes("fresh",generation.fresh,false);
    readHashes("previous",generation.previous,true);
    if (generation.previous[effects::Main].empty() &&
        (!generation.previous[effects::Effect].empty() || !generation.previous[effects::Plugin].empty()))
        throw std::invalid_argument("orphan in previous frozen generation");
    const auto seen = ObserveFrozen(paths, generation);
    const auto plan=effects::Resolve(generation,seen,parsed.forward);
    const auto stage = paths.ArchiveStages();
    Archive archive;
    if (retained) {
        archive.Load(stage, j, generation.previous[effects::Main], generation.previous[effects::Plugin]);
        if (archive.Previous() != generation.previous) throw std::runtime_error("frozen archive generation mismatch");
        archive.Align(stage, plan.forward, true, &seen.active[effects::Effect]);
    }
    if (parsed.forward && !plan.forward) ChangeDecision(paths.journal,record,false);
    ApplyFrozen(paths,generation,plan);
    if (retained) {
        const auto& effect = plan.forward ? generation.fresh[effects::Effect] : generation.previous[effects::Effect];
        archive.Align(stage, plan.forward, false, &effect);
        archive.Verify(plan.forward);
    }
    CleanupFrozen(paths,generation,record,retained && !plan.forward ? &stage : nullptr);
}

constexpr unsigned kBackupRetirementSchema = 5;
constexpr size_t kBackupEffect = 0, kBackupSidecar = 1, kBackupMain = 2;

struct BackupRetirementPaths {
    Paths record;
    std::array<fs::path, 3> original, retired;

    BackupRetirementPaths(const fs::path& target, const std::string& id)
        : record(target, id), original{pmm_paths::Effect(target), PluginSidecar(target), target} {
        if (target.extension() != L".pmm")
            throw std::invalid_argument("backup retirement requires a PMM");
        const auto base = target.parent_path() / (L".mms-retire-" + Wide(id));
        retired = {base.native() + L".emm", base.native() + L".json", base.native() + L".project"};
        record.tempJournal = base.native() + L".journal";
    }
};

bool PinBackupMember(Handle& file, const fs::path& path, BY_HANDLE_FILE_INFORMATION& info) {
    if (!OpenTransactionMemberForDelete(file, path, info, 0, "pin backup member")) return false;
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) || info.nNumberOfLinks != 1)
        throw FileFailure("backup member is read-only or aliased", ERROR_ACCESS_DENIED);
    return true;
}

std::string BackupMemberSignature(const BY_HANDLE_FILE_INFORMATION& info, const std::string& hash) {
    const std::array<DWORD, 5> identity{info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
        info.ftCreationTime.dwHighDateTime, info.ftCreationTime.dwLowDateTime};
    return hash + HexBytes(reinterpret_cast<const unsigned char*>(identity.data()), sizeof(identity));
}

void CleanupRetiredBackup(std::array<Handle, 3>& members) {
    for (auto& member : members) {
        if (member.value == INVALID_HANDLE_VALUE) continue;
        Check(MarkStageForDeletion(member.value) != FALSE, "discard retired backup member");
        member.Close();
    }
}

void RecoverBackupRetirement(const fs::path& target, const ParsedJournal& parsed, const JournalRecord& record) {
    const BackupRetirementPaths paths(target, parsed.json.At("saveId").String());
    const auto& signatures = parsed.json.At("retired").Items();
    if (signatures.size() != paths.original.size() || signatures[kBackupMain].kind == Json::Null)
        throw std::invalid_argument("backup retirement member list");

    std::array<Handle, 3> members, unchanged;
    for (size_t i = 0; i < members.size(); ++i) {
        BY_HANDLE_FILE_INFORMATION info{};
        const bool staged = PinBackupMember(members[i], paths.retired[i], info);
        if (signatures[i].kind == Json::Null) {
            if (staged) throw std::runtime_error("unexpected retired backup file");
            continue;
        }
        const auto signature = signatures[i].String();
        if (!Hex(signature, 64 + 5 * sizeof(DWORD) * 2))
            throw std::invalid_argument("backup retirement member signature");
        if (!staged) {
            if (parsed.forward) continue;
            if (!PinBackupMember(unchanged[i], paths.original[i], info) ||
                BackupMemberSignature(info, HashOpenFile(unchanged[i].value)) != signature)
                throw std::runtime_error("original backup member changed before recovery");
        } else if (BackupMemberSignature(info, HashOpenFile(members[i].value)) != signature) {
            throw std::runtime_error("retired backup member changed before recovery");
        }
    }
    // Before commit every file is reversible by rename. After commit only
    // the private siblings are eligible for deletion.
    if (parsed.forward) CleanupRetiredBackup(members);
    else {
        for (size_t i = 0; i < members.size(); ++i)
            if (members[i].value != INVALID_HANDLE_VALUE) RenamePinnedMember(members[i].value, paths.original[i]);
    }
    RemoveJournal(paths.record.journal, record);
}

void Recover(const fs::path& target){
    const auto journal=project_recovery::JournalPath(target);
    if(project_recovery::JournalAbsent(journal))return;
    auto record=ReadJournal(journal);
    const auto parsed=ParseJournal(record.bytes);
    const auto& j=parsed.json;
    const unsigned schema=j.At("schemaVersion").UInt();
    if (schema==kBackupRetirementSchema) { RecoverBackupRetirement(target,parsed,record); return; }
    if (schema==4) { RecoverFrozen(target,parsed,record); return; }
    if(schema!=1&&schema!=2&&schema!=3)throw std::invalid_argument("recovery schema");
    const bool plugins=schema!=3;
    if(!plugins&&(j.At("members").String()!="pmm-emm"||j.object.count("newSide")||j.object.count("oldSide")))
        throw std::invalid_argument("recovery members");
    const auto id=j.At("saveId").String();
    const auto effectStage=j.object.find("effectStage");
    const bool compactEffect=effectStage!=j.object.end();
    if((compactEffect&&(schema==1||effectStage->second.UInt()!=1))||(!plugins&&!compactEffect))throw std::invalid_argument("recovery effect stage");
    const Paths p(target,id,compactEffect,plugins);
    const auto nm=j.At("newMain").String(),ns=plugins?j.At("newSide").String():std::string{},
        om=j.At("oldMain").String(),os=plugins?j.At("oldSide").String():std::string{};
    if(!Hex(nm,64)||(plugins&&!Hex(ns,64))||(!om.empty()&&!Hex(om,64))||(!os.empty()&&!Hex(os,64)))throw std::invalid_argument("recovery hash");
    const auto known=[&](const fs::path& f,const std::string& old,const std::string& fresh){
        const auto hash=MemberHash(f);return hash.empty()||hash==old||hash==fresh;
    };
    const auto verifyActive=[&]{
        if(!known(p.main,om,nm)||(plugins&&!known(p.side,os,ns)))throw std::runtime_error("project changed outside interrupted save");
    };
    verifyActive();
    const auto canForward=[&]{return (Matches(p.main,nm)||Matches(p.newMain,nm))&&(!plugins||(Matches(p.side,ns)||Matches(p.newSide,ns)));};
    Archive archive;
    bool forward=false;
    if(schema>=2) {
        archive.Load(p,j,om,os);
        if(parsed.forward) {
            forward=canForward();
            if(!forward) {
                archive.Align(p,false,true);
                ChangeDecision(p,record,false);
            }
        }
        archive.Align(p,forward);
        verifyActive();
    } else forward=canForward();
    ResolvePair(p,nm,ns,om,os,forward);
    if(schema>=2)archive.Verify(forward);
    const StageHashes hashes{nm,ns,om,os};
    if(schema>=2&&!forward)Cleanup(p,hashes,record,[&]{archive.DiscardRolledBackEffect(p);});
    else Cleanup(p,hashes,record);
}

// After a crash the OS has released all version locks. An independent open
// or save of a .pmm1 member must not adopt a half-shifted generation before
// its owning active project's journal is reconciled.
void CheckArchiveOwner(const fs::path& target) {
    fs::path owner=target;
    for(size_t depth=1;pmm_paths::IsProject(owner)&&owner.native().back()==L'1';++depth) {
        owner=owner.native().substr(0,owner.native().size()-1);
        const auto journal=project_recovery::JournalPath(owner);
        if(project_recovery::JournalAbsent(journal))continue;
        const auto record=ReadJournal(journal);
        const auto parsed=ParseJournal(record.bytes);
        const auto& j=parsed.json;
        const auto schema=j.At("schemaVersion").UInt();
        if(schema==kBackupRetirementSchema)continue;
        if(schema==4 && !j.object.count("versions"))continue;
        if(schema<1 || schema>4)throw std::invalid_argument("retention owner schema");
        if(schema>=2) {
            if(schema==3&&j.At("members").String()!="pmm-emm")throw std::invalid_argument("retention owner members");
            const auto& rows=j.At("versions").Items();
            if(rows.size()<2||rows.size()>250)throw std::invalid_argument("retention owner depth");
            if(depth<rows.size())throw std::runtime_error("recover retained version owner first: "+Utf8(owner.native()));
        }
    }
}

void PublishOriginal(const fs::path& temporary,const fs::path& target) {
    Lock lock(target);
    CheckArchiveOwner(target);
    // A failure in a previous transaction is never treated as a failed new
    // save: leave its evidence untouched and let the caller report failure.
    Recover(target);
    if(!SamePath(target.parent_path(),temporary.parent_path())||SamePath(target,temporary))
        throw std::invalid_argument("staged PMM must be a distinct sibling");
    const auto fresh=MemberHash(temporary),old=MemberHash(target);
    if(fresh.empty())throw std::invalid_argument("missing staged PMM");
    if(old.empty()) { Move(temporary,target,false); return; }

    const auto id=StorageId();
    const Paths p(target,id,true,false);
    Archive archive;
    bool journalPublished=false,rollback=true,published=false,changingDecision=false;
    StageIdentity createdNew,createdOld,createdEffect;
    JournalRecord journal;
    try {
        CopyDurable(temporary,p.newMain,createdNew);
        CopyDurable(target,p.oldMain,createdOld);
        if(MemberHash(p.newMain)!=fresh||MemberHash(p.oldMain)!=old)
            throw std::runtime_error("verify original PMM stages");
        archive.Prepare(p,old,{},createdEffect);
        const auto base=RecordBase(3,id,fresh,{},old,{});
        journal.bytes=ArchiveRecord(p,base,archive);
        WriteDurable(p.tempJournal,journal.bytes,journal.identity);
        Move(p.tempJournal,p.journal,false);journalPublished=true;
        archive.Align(p,true);
        archive.Verify(true);
        changingDecision=true;
        ChangeDecision(p,journal,true);
        changingDecision=false;
        rollback=false;
        if(MemberHash(target)!=old||MemberHash(temporary)!=fresh)
            throw std::runtime_error("original PMM changed before publication");
        Move(temporary,target);published=true;
        if(MemberHash(target)!=fresh)throw std::runtime_error("verify published original PMM");
        archive.Align(p,true);
        archive.Verify(true);
        Cleanup(p,{fresh,{},old,{}},journal);
    } catch(...) {
        // Preserve the primary exception (including its Win32 code) even if
        // rollback cannot finish. A future load then owns the remaining work.
        // If the decision write failed, let a later recovery read the last
        // complete decision before moving or discarding any more members.
        if(journalPublished&&!published&&!changingDecision) {
            try {
                if(MemberHash(target)==old) {
                    archive.Align(p,false,true);
                    if(!rollback)ChangeDecision(p,journal,false);
                    archive.Align(p,false);
                    archive.Verify(false);
                    Cleanup(p,{fresh,{},old,{}},journal,[&]{archive.DiscardRolledBackEffect(p);});
                }
            }catch(...) {}
        }
        if(!journalPublished) {
            DiscardUnpublishedStage(p.newMain,createdNew);
            DiscardUnpublishedStage(p.oldMain,createdOld);
            DiscardUnpublishedStage(p.tempJournal,journal.identity);
            DiscardUnpublishedStage(p.oldEffect,createdEffect);
        }
        throw;
    }
}
}
std::string StorageId(){std::array<unsigned char,16> bytes{};if(BCryptGenRandom(nullptr,bytes.data(),ULONG(bytes.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)throw std::runtime_error("storage ID");return HexBytes(bytes.data(),bytes.size());}
std::string FileHash(const fs::path& path){
    Handle file;
    file.value=CreateFileW(path.c_str(),GENERIC_READ|FILE_READ_ATTRIBUTES,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    Check(file.value!=INVALID_HANDLE_VALUE,"hash file open");
    BY_HANDLE_FILE_INFORMATION info{};
    Check(GetFileInformationByHandle(file.value,&info)!=FALSE,"inspect hash file");
    if(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))
        throw FileFailure("inspect hash file",ERROR_ACCESS_DENIED);
    return HashOpenFile(file.value);
}
fs::path PluginSidecar(const fs::path& target){return target.native()+pmm_paths::PluginSidecarSuffix;}
std::string EncodeProject(const PluginProject& p){
    if(!Hex(p.projectId,32)||!Hex(p.saveId,32)||!Hex(p.mainHash,64)||p.records.size()>4096)throw std::invalid_argument("project metadata");
    std::string out="{\"schemaVersion\":1,\"projectId\":\""+p.projectId+"\",\"saveId\":\""+p.saveId+"\",\"mainSha256\":\""+p.mainHash+"\",\"plugins\":{";
    bool first=true;for(const auto& [id,v]:p.records){if(!ValidId(id)||!v.schema||v.bytes.size()>64ull*1024*1024)throw std::invalid_argument("plugin record");if(!first)out+=',';first=false;out+='"'+id+"\":{\"schemaVersion\":"+std::to_string(v.schema)+",\"data\":\""+Encode(v.bytes)+"\"}";if(out.size()>kMaxSidecar-2)throw std::invalid_argument("plugin sidecar size");}return out+"}}";
}
PluginProject DecodeProject(std::string_view bytes){
    auto j=Json::Parse(bytes,kMaxSidecar);if(j.At("schemaVersion").UInt()!=1)throw std::invalid_argument("plugin sidecar schema");
    PluginProject p;p.projectId=j.At("projectId").String();p.saveId=j.At("saveId").String();p.mainHash=j.At("mainSha256").String();
    if(!Hex(p.projectId,32)||!Hex(p.saveId,32)||!Hex(p.mainHash,64))throw std::invalid_argument("plugin sidecar metadata");
    const auto& entries=j.At("plugins");if(entries.kind!=Json::Object||entries.object.size()>4096)throw std::invalid_argument("plugin records");
    for(const auto& [id,v]:entries.object){if(!ValidId(id))throw std::invalid_argument("plugin ID");StoredData data;data.schema=v.At("schemaVersion").UInt();if(!data.schema)throw std::invalid_argument("plugin schema");data.bytes=Decode(v.At("data").String());if(data.bytes.size()>64ull*1024*1024)throw std::invalid_argument("plugin data size");p.records.emplace(id,std::move(data));}return p;
}
void RecoverProjectPair(const fs::path& target){
    CheckArchiveOwner(target);
    // An intact project without a journal need not create a lock file.
    if(project_recovery::JournalAbsent(project_recovery::JournalPath(target)))return;
    Lock lock(target);
    Recover(target);
}
PluginProject ReadPluginProject(const fs::path& target,bool ignoreMismatchedSidecar){
    // Opening an intact project must also work from a read-only directory.
    try {
        RecoverProjectPair(target);
    } catch (const std::exception& error) {
        throw ProjectSaveRecoveryError(error.what());
    }
    const auto sidecar=PluginSidecar(target);
    PluginProject p;
    bool absent=false;
    try {
        absent=project_recovery::JournalAbsent(sidecar);
        if(!absent)p=DecodeProject(ReadFile(sidecar,kMaxSidecar));
    } catch (const std::invalid_argument& error) {
        throw ProjectSidecarReadError(error.what());
    } catch (const std::runtime_error& error) {
        throw ProjectSidecarReadError(error.what());
    }
    if(absent){p.projectId=StorageId();return p;}
    const auto mainHash=FileHash(target);
    if(mainHash!=p.mainHash){
        if(!ignoreMismatchedSidecar)
            throw std::runtime_error("PMM and plugin sidecar hashes differ; explicit association required");
        runtime_log::Write("PROJECT plugin sidecar hash mismatch; opening PMM without plugin data");
        p={};p.projectId=StorageId();p.mainHash=mainHash;p.unreadableSidecarSource=target;
    }
    return p;
}

BackupRemoval DeletePluginBackup(const fs::path& target, bool (*isOwned)(const fs::path&, int),
                                 bool removeEffects) {
    Lock lock(target);
    // Do not recover a pending transaction here. Recovery could replace the
    // ownership-marked file with a manual save, which rotation must not delete.
    std::error_code journalError;
    if (!project_recovery::JournalAbsent(project_recovery::JournalPath(target), journalError))
        return BackupRemoval::NotRemoved;

    const auto id = StorageId();
    const BackupRetirementPaths paths(target, id);
    std::array<Handle, 3> members;
    std::array<BY_HANDLE_FILE_INFORMATION, 3> identities{};
    if (!PinBackupMember(members[kBackupMain], target, identities[kBackupMain])) return BackupRemoval::NotRemoved;
    {
        // Parse the marker through the same Win32 file object that will be
        // retired. A second pathname lookup could validate a replacement.
        const auto process = GetCurrentProcess();
        Handle duplicate;
        Check(DuplicateHandle(process, members[kBackupMain].value, process, &duplicate.value, 0, FALSE,
            DUPLICATE_SAME_ACCESS) != FALSE, "duplicate backup PMM handle");
        const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(duplicate.value), _O_RDONLY | _O_BINARY | _O_NOINHERIT);
        if (fd < 0) return BackupRemoval::NotRemoved;
        duplicate.value = INVALID_HANDLE_VALUE;
        struct CloseFd { int fd; ~CloseFd() { _close(fd); } } close{fd};
        if (!isOwned(target, fd)) return BackupRemoval::NotRemoved;
    }
    const auto rewind = [](HANDLE file) {
        Check(SetFilePointerEx(file, LARGE_INTEGER{}, nullptr, FILE_BEGIN) != FALSE, "rewind backup member");
    };
    rewind(members[kBackupMain].value);
    const auto mainHash = HashOpenFile(members[kBackupMain].value);
    if (!build_profile::original && PinBackupMember(members[kBackupSidecar], paths.original[kBackupSidecar],
        identities[kBackupSidecar])) {
        const auto side = members[kBackupSidecar].value;
        LARGE_INTEGER size{};
        Check(GetFileSizeEx(side, &size) != FALSE, "size backup sidecar");
        if (size.QuadPart < 0 || size.QuadPart > static_cast<LONGLONG>(kMaxSidecar))
            return BackupRemoval::NotRemoved;
        std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
        DWORD read = 0;
        Check(::ReadFile(side, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) != FALSE,
            "read backup sidecar");
        if (read != bytes.size() || DecodeProject(bytes).mainHash != mainHash)
            return BackupRemoval::NotRemoved;
        rewind(side);
    }
    if (removeEffects && target.native().size() < MAX_PATH)
        PinBackupMember(members[kBackupEffect], paths.original[kBackupEffect], identities[kBackupEffect]);
    JournalRecord record;
    record.bytes = "{\"schemaVersion\":" + std::to_string(kBackupRetirementSchema) + ",\"saveId\":\"" + id +
        "\",\"decision\":\"rollback\",\"retired\":[";
    for (size_t i = 0; i < members.size(); ++i) {
        if (i) record.bytes += ',';
        if (members[i].value == INVALID_HANDLE_VALUE) record.bytes += "null";
        else {
            const auto hash = i == kBackupMain ? mainHash : HashOpenFile(members[i].value);
            record.bytes += '"' + BackupMemberSignature(identities[i], hash) + '"';
        }
    }
    record.bytes += "]}";
    try {
        WriteDurable(paths.record.tempJournal, record.bytes, record.identity);
        Move(paths.record.tempJournal, paths.record.journal, false);
    } catch (...) {
        DiscardUnpublishedStage(paths.record.tempJournal, record.identity);
        throw;
    }
    try {
        for (size_t i = 0; i < members.size(); ++i) {
            if (members[i].value != INVALID_HANDLE_VALUE)
                RenamePinnedMember(members[i].value, paths.retired[i]);
        }
    } catch (...) {
        // All moves under the rollback decision are reversible.
        for (auto& member : members) member.Close();
        try {
            RecoverBackupRetirement(target, ParseJournal(record.bytes), record);
            return BackupRemoval::NotRemoved;
        } catch (...) {
            return BackupRemoval::CleanupIncomplete;
        }
    }
    try {
        // A torn decision is resolved by the next opener or backup sweep.
        ChangeDecision(paths.record, record, true);
        CleanupRetiredBackup(members);
        RemoveJournal(paths.record.journal, record);
    } catch (...) {
        return BackupRemoval::CleanupIncomplete;
    }
    return BackupRemoval::Removed;
}

void RecoverBackupRetirements(const fs::path& directory) {
    constexpr std::wstring_view suffix = L".mms-save.json";
    constexpr std::wstring_view backupJournal = L".pmm.mms-save.json";
    std::vector<fs::path> candidates;
    for (const auto& file : fs::directory_iterator(directory)) {
        const auto name = file.path().native();
        if (name.size() > backupJournal.size() && name.compare(name.size() - backupJournal.size(),
            backupJournal.size(), backupJournal) == 0)
            candidates.emplace_back(name.substr(0, name.size() - suffix.size()));
    }
    const auto isRetirement = [](const JournalRecord& record) {
        // Select only the retirement records emitted above. Ordinary project
        // save/retention records remain owned by their open/save entry points.
        const auto prefix = "{\"schemaVersion\":" + std::to_string(kBackupRetirementSchema) + ",\"saveId\":";
        return record.bytes.compare(0, prefix.size(), prefix) == 0;
    };
    for (const auto& target : candidates) {
        const auto journal = project_recovery::JournalPath(target);
        try {
            if (!isRetirement(ReadJournal(journal))) continue;
        } catch (const FileFailure&) {
            // An unrelated writer may have removed or locked its save journal.
            continue;
        }
        Lock lock(target);
        if (project_recovery::JournalAbsent(journal)) continue;
        const auto record = ReadJournal(journal);
        if (isRetirement(record)) RecoverBackupRetirement(target, ParseJournal(record.bytes), record);
    }
}

effect_save::EffectDigest FrozenEffectSha256(effect_save::EffectBytes bytes) {
    if (!bytes.data || !bytes.size || bytes.size>effect_save::MaximumEffectBytes)
        throw std::invalid_argument("invalid frozen EMM buffer");
    Digest digest;
    digest.Add(bytes.data,bytes.size);
    return digest.Finish();
}

effect_save::PublishedPair PublishFrozenProjectPair(const fs::path& target,const fs::path& stagedMain,
    const effect_save::CapturedEffects& frozen,PluginProject* data,bool createOnly,bool keepPrevious,
    const std::function<void(unsigned)>& step) {
    if (!SafeFrozenPath(stagedMain) || !SamePath(target.parent_path(),stagedMain.parent_path()) ||
        SamePath(target,stagedMain) || SamePath(pmm_paths::Effect(target),stagedMain) ||
        SamePath(PluginSidecar(target),stagedMain))
        throw std::invalid_argument("invalid frozen PMM source path");
    Handle source;
    source.value = CreateFileW(stagedMain.c_str(), GENERIC_READ | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    Check(source.value != INVALID_HANDLE_VALUE, "open staged frozen PMM");
    return PublishFrozenProjectPair(target, source.value, frozen, data, createOnly, keepPrevious, step);
}

effect_save::PublishedPair PublishFrozenProjectPair(const fs::path& target,HANDLE stagedMain,
    const effect_save::CapturedEffects& frozen,PluginProject* data,bool createOnly,bool keepPrevious,
    const std::function<void(unsigned)>& step) {
    const auto& request=frozen.GetRequest();
    const auto expectedEffect=pmm_paths::Effect(target);
    if (!SafeFrozenPath(target) || !stagedMain || stagedMain==INVALID_HANDLE_VALUE ||
        !SafeFrozenPath(request.pmmPath) || !SafeFrozenPath(request.emmPath) ||
        !pmm_paths::IsProject(target) || !SamePath(target,request.pmmPath) ||
        !SamePath(expectedEffect,request.emmPath) ||
        (!createOnly && (request.kind==effect_save::SaveKind::Incremental ||
                         request.kind==effect_save::SaveKind::Backup)))
        throw std::invalid_argument("frozen EMM request does not name the final project generation");
    const auto bytes=frozen.Bytes();
    const auto effectHash=FrozenEffectSha256(bytes);
    if (effectHash!=frozen.Digest()) throw std::runtime_error("frozen EMM SHA-256 changed");

    Lock lock(target);
    CheckArchiveOwner(target);
    Recover(target); // Use the same lock for SAVE-01 and SAVE-02.
    const auto id=StorageId();
    const FrozenPaths paths(target,id,data!=nullptr);
    effects::Generation generation{{},{},data!=nullptr};
    generation.previous=ObserveFrozen(paths,generation).active;
    const auto& previous=generation.previous;
    if ((createOnly || previous[effects::Main].empty()) &&
        (!previous[effects::Effect].empty() || !previous[effects::Plugin].empty()))
        throw std::runtime_error("an existing companion reserves the frozen project name");
    if (createOnly && !previous[effects::Main].empty()) throw std::runtime_error("project already exists");
    if (!data && !FrozenMemberHash(paths.active[effects::Plugin]).empty())
        throw std::runtime_error("cannot freeze a project with an unmanaged plugin sidecar");
    if (data && !previous[effects::Plugin].empty() &&
        DecodeProject(ReadFile(paths.active[effects::Plugin],kMaxSidecar)).mainHash!=previous[effects::Main])
        throw std::runtime_error("existing plugin sidecar does not match PMM");

    auto& fresh=generation.fresh;
    fresh[effects::Effect]=HexBytes(effectHash.data(),effectHash.size());
    effect_save::PublishedPair proof{request,{},effectHash};
    PluginProject publishedData;
    if (data) {
        publishedData=*data;
        if (publishedData.projectId.empty()) publishedData.projectId=StorageId();
        publishedData.saveId=id;
    }
    std::array<StageIdentity,effects::MemberCount> identities;
    const bool retained = keepPrevious && !previous[effects::Main].empty();
    const auto archiveStages = paths.ArchiveStages();
    Archive archive;
    std::array<StageIdentity,effects::MemberCount> archiveIdentities;
    std::array<Handle,effects::MemberCount> freshStages, retainedStages;
    std::array<FILE_BASIC_INFO,effects::MemberCount> retainedMetadata{};
    JournalRecord record;
    bool journalPublished=false, guarded=false;
    const auto checkpoint=[&](unsigned n) { if (step) step(n); };
    const auto requireUnchanged=[&](bool pinnedStages=false) {
        const auto observed=ObserveFrozen(paths,generation,pinnedStages);
        if (observed.active!=previous || observed.staged!=fresh || observed.displaced!=effects::Hashes{})
            throw std::runtime_error("frozen project changed before publication");
        // Original profile does not publish or discard a plugin sidecar.
        if (!data && !FrozenMemberHash(paths.active[effects::Plugin]).empty())
            throw std::runtime_error("plugin sidecar appeared before frozen project publication");
        return effects::Resolve(generation,observed,true);
    };
    const auto fields=[&](const effects::Hashes& hashes) {
        auto result="[\""+hashes[0]+"\",\""+hashes[1]+"\"";
        if (data) result+=",\""+hashes[2]+"\"";
        return result+"]";
    };
    try {
        auto& main=freshStages[effects::Main];
        if (!retained || CanGuardFrozenArchive(paths,previous)) {
            // Opening with this flag makes even an interruption immediately
            // after CREATE_NEW self-cleaning. Once the recovery record is
            // durable, the same handles can transfer ownership to recovery.
            OpenStage(main,paths.staged[effects::Main],identities[effects::Main],true);
            guarded=SetStageDeleteOnClose(main.value,true)!=FALSE;
            if (!guarded) {
                const auto error=GetLastError();
                main.Close();
                identities[effects::Main].reset();
                if(error!=ERROR_INVALID_FUNCTION&&error!=ERROR_INVALID_PARAMETER&&error!=ERROR_NOT_SUPPORTED&&
                   error!=ERROR_CALL_NOT_IMPLEMENTED&&error!=ERROR_INVALID_LEVEL)
                    throw FileFailure("probe guarded save stages",error);
            }
        }
        if (!guarded) OpenStage(main,paths.staged[effects::Main],identities[effects::Main]);
        if (retained) archive.PrepareFrozen(archiveStages,previous,[&](const fs::path& source,const fs::path& stage,size_t i) {
            if(guarded) {
                OpenStage(retainedStages[i],stage,archiveIdentities[i],true);
                CopyGuardedArchive(source,retainedStages[i].value,retainedMetadata[i],previous[i]);
            } else {
                CopyDurable(source,stage,archiveIdentities[i]);
                if(MemberHash(stage)!=previous[i])throw std::runtime_error("staged frozen archive member changed");
            }
        });
        fresh[effects::Main]=CopyFrozenMain(stagedMain,main.value);
        if (!guarded) main.Close();
        proof.pmmSha256=fresh[effects::Main];
        const auto writeFresh=[&](size_t member,std::string_view payload) {
            auto& stage=freshStages[member];
            OpenStage(stage,paths.staged[member],identities[member],guarded);
            WriteStage(stage.value,payload);
            if (!guarded)stage.Close();
        };
        writeFresh(effects::Effect,{reinterpret_cast<const char*>(bytes.data),bytes.size});
        if (data) {
            publishedData.mainHash=fresh[effects::Main];
            writeFresh(effects::Plugin,EncodeProject(publishedData));
            if (guarded) {
                const auto side=freshStages[effects::Plugin].value;
                Check(SetFilePointerEx(side,LARGE_INTEGER{},nullptr,FILE_BEGIN)!=FALSE,"rewind frozen sidecar stage");
                fresh[effects::Plugin]=HashOpenFile(side);
            } else fresh[effects::Plugin]=FrozenMemberHash(paths.staged[effects::Plugin]);
        }
        checkpoint(0); // Stages exist, no public journal or change.
        requireUnchanged(guarded);
        if (retained) archive.Align(archiveStages,true,true,nullptr,guarded?&previous:nullptr);
        record.bytes=std::string("{\"schemaVersion\":4,\"members\":\"")+
            (data?"pmm-emm-json":"pmm-emm")+"\",\"saveId\":\""+id+
            "\",\"fresh\":"+fields(fresh)+",\"previous\":"+fields(previous)+
            (retained ? archive.Fields() : std::string{})+",\"decision\":\"rollback\"}";
        if (guarded) {
            Handle journal;
            OpenStage(journal,paths.journal.tempJournal,record.identity,true);
            WriteStage(journal.value,record.bytes);
            RenamePinnedMember(journal.value,paths.journal.journal);
            Check(FlushFileBuffers(journal.value)!=FALSE,"flush guarded recovery record");
            Check(SetStageDeleteOnClose(journal.value,false)!=FALSE,"publish guarded recovery record");
            journalPublished=true;
            journal.Close();
            for (size_t i=0;i<effects::MemberCount;++i) {
                auto& stage=freshStages[i];
                if (stage.value!=INVALID_HANDLE_VALUE) {
                    Check(SetStageDeleteOnClose(stage.value,false)!=FALSE,"hand frozen stage to recovery");
                    stage.Close();
                }
                auto& historical=retainedStages[i];
                if (historical.value!=INVALID_HANDLE_VALUE) {
                    Check(SetStageDeleteOnClose(historical.value,false)!=FALSE,"hand archive stage to recovery");
                    auto& metadata=retainedMetadata[i];
                    Check(SetFileInformationByHandle(historical.value,FileBasicInfo,&metadata,sizeof(metadata))!=FALSE,
                        "restore frozen archive metadata");
                    Check(FlushFileBuffers(historical.value)!=FALSE,"flush frozen archive metadata");
                    historical.Close();
                }
            }
        } else {
            WriteDurable(paths.journal.tempJournal,record.bytes,record.identity);
            Move(paths.journal.tempJournal,paths.journal.journal,false);journalPublished=true;
        }
        checkpoint(1); // A recoverer still chooses the untouched old generation.
        const auto plan=requireUnchanged();
        if (retained) archive.Align(archiveStages, true, true);
        ChangeDecision(paths.journal,record,true);
        checkpoint(2); // Forward decision is durable before the first rename.
        ApplyFrozen(paths,generation,plan,step);
        if (retained) {
            archive.Align(archiveStages, true, false, &fresh[effects::Effect]);
            archive.Verify(true);
        }
        checkpoint(9); // All members installed; evidence remains until cleanup.
        CleanupFrozen(paths,generation,record);
    } catch (...) {
        if (!journalPublished && !guarded) {
            for (auto& stage:freshStages) stage.Close();
            for (std::size_t i=0;i<effects::MemberCount;++i)
                DiscardUnpublishedStage(paths.staged[i],identities[i]);
            DiscardUnpublishedStage(paths.journal.tempJournal,record.identity);
            if (retained) {
                DiscardUnpublishedStage(archiveStages.oldMain, archiveIdentities[effects::Main]);
                DiscardUnpublishedStage(archiveStages.OldEffect(), archiveIdentities[effects::Effect]);
                DiscardUnpublishedStage(archiveStages.oldSide, archiveIdentities[effects::Plugin]);
            }
        }
        // After journal publication an independent open owns recovery; a
        // thrown or interrupted writer never emits a completion receipt.
        throw;
    }
    if (data) *data=std::move(publishedData);
    return proof;
}

void PublishProjectPair(const fs::path& target,const fs::path& stagedMain,PluginProject& data,bool createOnly,const std::function<void(unsigned)>& step,bool keepPrevious){
    Lock lock(target);CheckArchiveOwner(target);Recover(target);
    if(!SamePath(fs::absolute(target).parent_path(),fs::absolute(stagedMain).parent_path()))throw std::invalid_argument("staged PMM must share directory");
    // Capture the expected pair before staging. A sidecar created during
    // a long PMM copy is not part of the generation we agreed to replace.
    const auto side = PluginSidecar(target);
    const auto oldMain = MemberHash(target), oldSide = MemberHash(side);
    if (createOnly && (!oldMain.empty() || !oldSide.empty()))
        throw std::runtime_error("project already exists");
    if (!oldSide.empty() && DecodeProject(ReadFile(side,kMaxSidecar)).mainHash != oldMain)
        throw std::runtime_error("existing plugin sidecar does not match PMM");
    if(data.projectId.empty())data.projectId=StorageId();data.saveId=StorageId();data.mainHash=FileHash(stagedMain);
    const Paths p(target,data.saveId,true);
    bool journalPublished=false,firstMoveAttempted=false,destinationChanged=false;
    Archive archive;
    bool retained=false,archiveRollback=false,changingDecision=false;
    StageIdentity createdNewMain,createdNewSide,createdOldMain,createdOldSide,createdEffect;
    std::string newSideHash;
    JournalRecord journal;
    auto checkpoint=[&](unsigned n){if(step)step(n);};
    try{
        CopyDurable(stagedMain,p.newMain,createdNewMain);
        WriteDurable(p.newSide,EncodeProject(data),createdNewSide);
        if(!oldMain.empty())CopyDurable(target,p.oldMain,createdOldMain);
        if(!oldSide.empty())CopyDurable(p.side,p.oldSide,createdOldSide);
        Check((oldMain.empty()||Matches(p.oldMain,oldMain))&&(oldSide.empty()||Matches(p.oldSide,oldSide)),"verify previous pair backup");
        checkpoint(0);
        newSideHash=FileHash(p.newSide);
        Check(Matches(p.newMain,data.mainHash),"verify staged PMM");
        retained=keepPrevious&&!createOnly&&!oldMain.empty();
        const auto base=RecordBase(retained?2:1,data.saveId,data.mainHash,newSideHash,oldMain,oldSide);
        if(retained)archive.Prepare(p,oldMain,oldSide,createdEffect);
        journal.bytes=retained?ArchiveRecord(p,base,archive):base+"}";
        WriteDurable(p.tempJournal,journal.bytes,journal.identity);
        Move(p.tempJournal,p.journal,false);journalPublished=true;
        if(retained) {
            archiveRollback=true;
            archive.Align(p,true);
            archive.Verify(true);
            changingDecision=true;
            ChangeDecision(p,journal,true);
            changingDecision=false;
            archiveRollback=false;
        }
        checkpoint(1);
        if (MemberHash(p.side) != oldSide || MemberHash(p.main) != oldMain)
            throw std::runtime_error("active project changed before publication");
        firstMoveAttempted=true;
        Move(p.newMain,p.main,!oldMain.empty());
        destinationChanged=true;
        checkpoint(2);
        if (MemberHash(p.side) != oldSide)
            throw std::runtime_error("plugin sidecar changed during publication");
        Move(p.newSide,p.side,!oldSide.empty());
        checkpoint(3);
        Check(Matches(p.main,data.mainHash)&&Matches(p.side,newSideHash),"verify published pair");
        if(retained)archive.Verify(true);
        Cleanup(p,{data.mainHash,newSideHash,oldMain,oldSide},journal);checkpoint(4);
    }catch(...){
        // A failed first Move can leave the complete old pair untouched. Abort
        // that live attempt rather than silently publishing its rejected new
        // pair on a later read. Never infer this from a checkpoint interruption
        // or after any successful destination move: those retain crash recovery.
        if(journalPublished&&!changingDecision&&(archiveRollback||(firstMoveAttempted&&!destinationChanged))){
            try{
                const auto intact=[](const fs::path& f,const std::string& hash){return hash.empty()?!fs::exists(f):Matches(f,hash);};
                if(intact(p.main,oldMain)&&intact(p.side,oldSide)){
                    if(retained) {
                        if(!archiveRollback)ChangeDecision(p,journal,false);
                        archive.Align(p,false);
                        archive.Verify(false);
                        Cleanup(p,{data.mainHash,newSideHash,oldMain,oldSide},journal,[&]{archive.DiscardRolledBackEffect(p);});
                    } else Cleanup(p,{data.mainHash,newSideHash,oldMain,oldSide},journal);
                }
            }catch(...){/* Keep recovery evidence when verification/cleanup is uncertain. */}
        }
        // Before journal publication, only successful creations belong to this
        // attempt. After publication the recovery path owns cleanup, even if
        // it just completed a rollback above.
        if(!journalPublished) {
            DiscardUnpublishedStage(p.newMain,createdNewMain);
            DiscardUnpublishedStage(p.newSide,createdNewSide);
            DiscardUnpublishedStage(p.oldMain,createdOldMain);
            DiscardUnpublishedStage(p.oldSide,createdOldSide);
            DiscardUnpublishedStage(p.tempJournal,journal.identity);
            DiscardUnpublishedStage(p.oldEffect,createdEffect);
        }
        throw;
    }
}
}

namespace mikumikustudio::pmm_versions {
bool Publish(const fs::path& temporary,const fs::path& target) noexcept {
    try {
        plugins::PublishOriginal(fs::absolute(temporary),fs::absolute(target));
        return true;
    } catch(const plugins::FileFailure& failure) {
        SetLastError(failure.error);
    } catch(const std::bad_alloc&) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    } catch(...) {
        SetLastError(ERROR_INVALID_DATA);
    }
    return false;
}
}
