// MAINTENANCE: regression-keep; purpose and cleanup conditions in tests/README.md.
// Real ModelLoadPMD / LoadPMX, a test-owned hidden Win32 window and an actual
// D3D9 device. This does not claim full InitMainWindow, rendering or GPU timing
// acceptance. No global input is generated and no native loader is replaced.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>
#include "../src/model/model_geometry_cache.hpp"
#include "../src/model/model_index_storage.hpp"
#include "../src/model/pmx_vertex_parallel.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/model_load_ui.hpp"
#include "mikumikustudio/path_workspace.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "model_geometry_reference.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <fcntl.h>
#include <io.h>
#include <share.h>
using namespace mikumikustudio;
namespace gc=model_geometry_cache;
namespace ref=geometry_test_reference;
namespace fs=std::filesystem;
namespace {
unsigned checks=0,serial=0;
const char* stage="setup";
fs::path root;
void Check(bool ok,const char* why){++checks;if(!ok){std::fprintf(stderr,"FAIL [%s] %s win32=%lu\n",stage,why,GetLastError());std::exit(1);}}
void Write(const fs::path& path,const ref::Bytes& bytes){std::ofstream out(path,std::ios::binary|std::ios::trunc);Check(bool(out),"open private model fixture");
    out.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));out.close();Check(bool(out),"write complete private model fixture");}
struct Environment {
    std::wstring previous;bool present=false;
    Environment(){const auto n=GetEnvironmentVariableW(L"MMS_MODEL_GEOMETRY_CACHE_DISABLE",nullptr,0);if(n){previous.resize(n);GetEnvironmentVariableW(L"MMS_MODEL_GEOMETRY_CACHE_DISABLE",previous.data(),n);previous.resize(n-1);present=true;}Set(false);}
    void Set(bool disabled){Check(SetEnvironmentVariableW(L"MMS_MODEL_GEOMETRY_CACHE_DISABLE",disabled?L"1":nullptr)!=FALSE,"set only process-local cache mode");}
    ~Environment(){SetEnvironmentVariableW(L"MMS_MODEL_GEOMETRY_CACHE_DISABLE",present?previous.c_str():nullptr);}
};
struct ProcessEnvironment {
    std::string key,previous;bool present=false;
    explicit ProcessEnvironment(const char* name):key(name){if(const char* value=std::getenv(name)){previous=value;present=true;}}
    void Set(const std::string& value){Check(_putenv_s(key.c_str(),value.c_str())==0,"set only this test process environment");}
    ~ProcessEnvironment(){Check(_putenv_s(key.c_str(),present?previous.c_str():"")==0,"restore inherited process environment");}
};
struct DirectoryRestore {
    fs::path previous=fs::current_path();
    ~DirectoryRestore(){Check(SetCurrentDirectoryW(previous.c_str())!=FALSE,"restore cwd changed by the ordinary PMD loader");}
};
LRESULT CALLBACK UnexpectedDialog(int code,WPARAM wp,LPARAM lp) {
    if(code>=0) {
        const auto& message=*reinterpret_cast<const CWPRETSTRUCT*>(lp);
        if(message.message==WM_INITDIALOG) {
            wchar_t cls[40]{};GetClassNameW(message.hwnd,cls,40);
            if(!std::wcscmp(cls,L"#32770")) {
                wchar_t title[256]{},text[2048]{};GetWindowTextW(message.hwnd,title,256);GetDlgItemTextW(message.hwnd,65535,text,2048);
                std::fwprintf(stderr,L"Unexpected same-thread loader dialog: %ls / %ls\n",title,text);
                Check(false,"unexpected native modal dialog during an isolated model load");
            }
        }
    }
    return CallNextHookEx(nullptr,code,wp,lp);
}
struct Host {
    HWND window=nullptr;HHOOK hook=nullptr;
    std::unique_ptr<D3DRenderer> renderer=std::make_unique<D3DRenderer>();
    std::unique_ptr<MMDApp> app=std::make_unique<MMDApp>();
    MMDApp* previousApp=g_Block;
    Host() {
        window=CreateWindowExW(0,L"STATIC",L"MMS geometry cache isolated loader",WS_OVERLAPPEDWINDOW,
            0,0,96,96,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        Check(window&&GetWindowThreadProcessId(window,nullptr)==GetCurrentThreadId()&&!IsWindowVisible(window),
            "create a test-owned hidden window on the inherited desktop");
        renderer->hwnd=window;renderer->d3d9=Direct3DCreate9(D3D_SDK_VERSION);Check(renderer->d3d9!=nullptr,"create actual D3D9 runtime");
        D3DPRESENT_PARAMETERS p{};p.Windowed=TRUE;p.SwapEffect=D3DSWAPEFFECT_DISCARD;p.hDeviceWindow=window;
        p.BackBufferWidth=p.BackBufferHeight=64;p.BackBufferFormat=D3DFMT_UNKNOWN;p.PresentationInterval=D3DPRESENT_INTERVAL_IMMEDIATE;
        const DWORD flags=D3DCREATE_SOFTWARE_VERTEXPROCESSING|D3DCREATE_FPU_PRESERVE;
        HRESULT hr=renderer->d3d9->CreateDevice(D3DADAPTER_DEFAULT,D3DDEVTYPE_HAL,window,flags,&p,&renderer->device);
        if(FAILED(hr))hr=renderer->d3d9->CreateDevice(D3DADAPTER_DEFAULT,D3DDEVTYPE_REF,window,flags,&p,&renderer->device);
        Check(SUCCEEDED(hr)&&renderer->device,"create a real device; unavailable D3D9 is a failed prerequisite, never a skipped pass");
        std::memset(&app->state,0,sizeof app->state);app->Hwnd()=window;app->HInstance()=GetModuleHandleW(nullptr);app->Renderer()=renderer.get();app->EnglishUI()=1;g_Block=app.get();
        hook=SetWindowsHookExW(WH_CALLWNDPROCRET,UnexpectedDialog,nullptr,GetCurrentThreadId());Check(hook!=nullptr,"guard only this test thread against unexpected native dialogs");
    }
    ~Host() {
        if(hook)UnhookWindowsHookEx(hook);app->Renderer()=nullptr;g_Block=previousApp;
        // These fixtures have no external texture names. Still release any
        // renderer-owned resource should the native path add one in future.
        for(auto& entry:renderer->resourcePool){if(entry.comObject)entry.comObject->Release();if(entry.heapBuffer)std::free(entry.heapBuffer);entry={};}
        if(renderer->device)renderer->device->Release();if(renderer->d3d9)renderer->d3d9->Release();
        renderer->device=nullptr;renderer->d3d9=nullptr;Check(DestroyWindow(window)!=FALSE,"destroy only the test-owned hidden host window");
    }
};
struct Model {
    std::unique_ptr<mdl::ModelRecord> value=std::make_unique<mdl::ModelRecord>();
    Model(){ModelInitDefaults(Raw());}
    ~Model(){ModelDispose(Raw());}
    unsigned char* Raw()const{return reinterpret_cast<unsigned char*>(value.get());}
};
enum class Route { PmdEntry,DirectPmx };
bool Load(Host& host,Model& object,const fs::path& path,Route route) {
    Check(path.native().size()<256,"real loader path satisfies its original fixed-width field");
    DirectoryRestore cwd;PathResolutionWorkspace paths{};object.value->hwnd=host.window;
    wcscpy_s(object.value->path,std::size(object.value->path),path.c_str());
    const auto directory=path.parent_path().native()+L"\\";
    wcscpy_s(object.value->modelDirectory,std::size(object.value->modelDirectory),directory.c_str());
    model_load_ui::DeferredRefresh deferred(host.window);
    if(route==Route::PmdEntry)return ModelLoadPMD(object.Raw(),host.window,path.c_str(),host.renderer.get(),0,0,1,nullptr,paths);
    int fd=-1;Check(!_wsopen_s(&fd,path.c_str(),_O_RDONLY|_O_BINARY,_SH_DENYNO,0)&&fd>=0,"open a real direct PMX loader input");
    Check(_lseeki64(fd,3,SEEK_SET)==3,"direct PMX entry receives the original post-magic file position");
    return LoadPMX(object.Raw(),host.renderer.get(),0,1,paths,fd); // Production reader owns fd.
}
ref::Bytes VertexBuffer(void* storage) {
    auto* buffer=static_cast<IDirect3DVertexBuffer9*>(storage);Check(buffer!=nullptr,"native loader returned a real vertex buffer");
    D3DVERTEXBUFFER_DESC desc{};Check(SUCCEEDED(buffer->GetDesc(&desc))&&desc.Size,"query actual vertex-buffer storage");
    // The native edge buffer is WRITEONLY. READONLY conflicts with that usage;
    // use an ordinary non-discard lock for its device-specific byte witness.
    const DWORD lockFlags=(desc.Usage&D3DUSAGE_WRITEONLY)?0:D3DLOCK_READONLY;
    void* data=nullptr;Check(SUCCEEDED(buffer->Lock(0,0,&data,lockFlags))&&data,"lock real native vertex-buffer bytes with usage-compatible flags");
    const auto* p=static_cast<const unsigned char*>(data);ref::Bytes result(p,p+desc.Size);Check(SUCCEEDED(buffer->Unlock()),"unlock real native vertex buffer");return result;
}
ref::Bytes IndexBuffer(void* storage) {
    auto* buffer=static_cast<IDirect3DIndexBuffer9*>(storage);Check(buffer!=nullptr,"native loader returned a real index buffer");
    D3DINDEXBUFFER_DESC desc{};Check(SUCCEEDED(buffer->GetDesc(&desc))&&desc.Size,"query actual index-buffer storage");
    void* data=nullptr;Check(SUCCEEDED(buffer->Lock(0,0,&data,D3DLOCK_READONLY))&&data,"lock real native index-buffer bytes");
    const auto* p=static_cast<const unsigned char*>(data);ref::Bytes result(p,p+desc.Size);Check(SUCCEEDED(buffer->Unlock()),"unlock real native index buffer");return result;
}
struct Snapshot {ref::Bytes cpu,main,edge,indices;std::uint32_t vertices=0,indexCount=0;};
Snapshot Capture(const Model& object,const ref::Fixture& fixture) {
    const auto& model=*object.value;Snapshot out;out.vertices=model.vertexCount;out.indexCount=model.indexCount;
    Check(model.loadComplete&&model.vertexCount==fixture.vertices&&model.indexCount==fixture.indices&&model.materialCount==1&&model.boneCount==1,
        "real loader completed geometry and subsequent material/bone sections");
    const auto append=[&](const void* source,std::size_t bytes){const auto* p=static_cast<const unsigned char*>(source);out.cpu.insert(out.cpu.end(),p,p+bytes);};
    if(fixture.pmd) {
        Check(model.rawVertices&&model.indices,"real PMD working arrays exist");append(model.rawVertices,fixture.vertices*sizeof(mdl::PmdVertex));
        const auto* indices=static_cast<const std::uint16_t*>(model.indices);
        for(std::uint32_t i=0;i<fixture.indices;++i){Check(indices[i*2+1]==0,"actual PMD loader keeps the four-byte CPU index stride");append(indices+i*2,4);}
    } else {
        Check(model.pmxVertices&&model.indices,"real PMX working arrays exist");
        for(std::uint32_t i=0;i<fixture.vertices;++i){const auto fields=ref::ParsedFields(model.pmxVertices[i],fixture.uv);out.cpu.insert(out.cpu.end(),fields.begin(),fields.end());}
        append(model.indices,fixture.indices*sizeof(std::int32_t));
    }
    out.main=VertexBuffer(model.vertexBuffer);out.edge=VertexBuffer(model.vertexBuffer2);out.indices=IndexBuffer(model.indexBuffer);return out;
}
void Equal(const Snapshot& a,const Snapshot& b) {
    Check(a.vertices==b.vertices&&a.indexCount==b.indexCount&&a.cpu==b.cpu,"actual parser CPU geometry matches cold/warm/disabled paths");
    Check(a.main==b.main&&a.edge==b.edge&&a.indices==b.indices,"actual D3D9 main/edge/index buffer contents match all cache modes");
}
Snapshot Actual(Host& host,const fs::path& path,const ref::Fixture& fixture,Route route) {
    Snapshot snapshot;
    const void* address = nullptr;
    const auto bytes = std::size_t(fixture.indices) * sizeof(std::uint32_t);
    {
        Model model;
        Check(Load(host,model,path,route),"the actual production loader accepts the complete private fixture");
        snapshot = Capture(model,fixture);
        address = model.value->indices;
        const auto revision = model_indices::Observe(address, bytes);
        if (revision) {
            Check(model_indices::Observe(address, bytes) == revision, "clean loader indices keep their revision");
            auto* tail = static_cast<unsigned char*>(model.value->indices) + bytes - 1;
            *tail ^= 1;
            const auto changed = model_indices::Observe(address, bytes);
            *tail ^= 1;
            Check(changed && changed != revision && model_indices::Observe(address, bytes) != changed,
                  "last-record writes and restoration are both detected");
            std::printf("INDEX_WATCH format=%s bytes=%zu\n",fixture.pmd ? "PMD" : "PMX",bytes);
        }
    }
    Check(!model_indices::Observe(address, bytes), "disposing a model retires its index registration");
    return snapshot;
}
FILETIME LastWrite(const fs::path& path){WIN32_FILE_ATTRIBUTE_DATA info{};Check(GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&info)!=FALSE,"read own source mtime");return info.ftLastWriteTime;}
void RestoreWrite(const fs::path& path,FILETIME time){const auto file=CreateFileW(path.c_str(),FILE_WRITE_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    Check(file!=INVALID_HANDLE_VALUE&&SetFileTime(file,nullptr,nullptr,&time),"restore own fixture mtime after same-sized mutation");CloseHandle(file);}
void FullRoundTrip(Host& host,Environment& environment,ref::Fixture fixture,Route route,const char* label) {
    stage=label;std::printf("STAGE %s\n",label);const auto path=root/(L"loader-"+std::to_wstring(++serial)+(fixture.pmd?L".pmd":L".pmx"));Write(path,fixture.bytes);
    environment.Set(false);const auto initial=gc::GetProcessStatistics();const auto cold=Actual(host,path,fixture,route);const auto first=gc::GetProcessStatistics();
    const auto warm=Actual(host,path,fixture,route);const auto second=gc::GetProcessStatistics();Equal(cold,warm);
    if(build_profile::original)Check(first.hits==initial.hits&&first.stores==initial.stores&&second.hits==first.hits,"original production profile keeps its process geometry cache disabled");
    else Check(first.misses==initial.misses+1&&first.stores==initial.stores+1&&second.hits==first.hits+1,
        "actual full first load publishes exactly one miss and second actual load hits");
    environment.Set(true);const auto disabled=Actual(host,path,fixture,route);const auto third=gc::GetProcessStatistics();Equal(cold,disabled);
    Check(third.hits==second.hits&&third.stores==second.stores,"disabled real parser neither hits nor publishes a snapshot");environment.Set(false);
    const auto oldTime=LastWrite(path);const float changed=42.25f;std::memcpy(fixture.bytes.data()+fixture.vertexStart,&changed,4);Write(path,fixture.bytes);RestoreWrite(path,oldTime);
    const auto changedSnapshot=Actual(host,path,fixture,route);const auto fourth=gc::GetProcessStatistics();
    Check(changedSnapshot.cpu!=cold.cpu&&changedSnapshot.main!=cold.main,"real CPU and GPU arrays both reflect the completed source mutation");
    if(!build_profile::original)Check(fourth.hits==third.hits&&fourth.stores==third.stores+1&&fourth.invalidations>third.invalidations,
        "same-size same-mtime source edit invalidates an actual cached full import");
    const auto changedWarm=Actual(host,path,fixture,route);Equal(changedSnapshot,changedWarm);
    Check(!IsWindowVisible(host.window),"real loader validation never displays the test-owned host");std::printf("PASS %s\n",label);
}
void PmdTailAdmission(Host& host, Environment& environment) {
    stage = "real-PMD-tail-admission";
    std::printf("STAGE %s\n", stage);
    const auto fixture = ref::Pmd(3, true);
    constexpr std::size_t extensionBytes = 1 + 10 * 100 + 2 * sizeof(std::uint32_t);
    const auto path = root / L"pmd-tail.pmd";
    environment.Set(false);
    const auto mandatoryEnd = fixture.bytes.size() - extensionBytes;
    for (const auto cut : {mandatoryEnd - 1, fixture.bytes.size() - 7, fixture.bytes.size() - 1}) {
        auto shortFile = fixture.bytes;
        shortFile.resize(cut);
        Write(path, shortFile);
        const auto before = gc::GetProcessStatistics();
        {
            Model model;
            Load(host, model, path, Route::PmdEntry);
            Check(model.value->vertexBuffer && model.value->indexBuffer,
                "truncation test reached the real native geometry setup");
        }
        const auto after = gc::GetProcessStatistics();
        Check(after.stores == before.stores && !after.pendingBytes,
            "partial mandatory display count, rigid count or joint count cannot publish geometry");
    }

    // Both EOF boundaries predate the optional physics extension.
    for (const auto cut : {mandatoryEnd, fixture.bytes.size() - 8}) {
        auto legacy = fixture.bytes;
        legacy.resize(cut);
        Write(path, legacy);
        const auto before = gc::GetProcessStatistics();
        const auto cold = Actual(host, path, fixture, Route::PmdEntry);
        const auto warm = Actual(host, path, fixture, Route::PmdEntry);
        const auto after = gc::GetProcessStatistics();
        Equal(cold, warm);
        if (!build_profile::original)
            Check(after.stores == before.stores + 1 && after.hits == before.hits + 1,
                "legacy PMD with no optional extension still stores and hits");
    }
    std::printf("PASS %s\n", stage);
}
void LaterFailureDoesNotPublish(Host& host,Environment& environment,const ref::Fixture* large=nullptr) {
    stage=large?"actual-parallel-PMX-late-section-failure":"actual-PMX-late-section-failure";std::printf("STAGE %s\n",stage);
    const auto localFixture=large?ref::Fixture{}:ref::Pmx(3,2,2,2,true);
    const auto& fixture=large?*large:localFixture;const auto path=root/(large?L"parallel-late-failure.pmx":L"late-failure.pmx");
    auto broken=fixture.bytes;broken.resize(static_cast<std::size_t>(fixture.indexEnd));
    ref::Put(broken,1u);ref::Put(broken,3u);broken.insert(broken.end(),{0,0,0}); // Odd UTF16 texture name after geometry.
    Write(path,broken);environment.Set(false);const auto before=gc::GetProcessStatistics();
    {
        Model model;Check(!Load(host,model,path,Route::DirectPmx),"actual PMX loader rejects malformed later text after preparing real geometry");
        Check(model.value->vertexBuffer&&model.value->indexBuffer,"failure happened after both actual GPU geometry resources were created");
    }
    const auto failed=gc::GetProcessStatistics();Check(failed.stores==before.stores&&!failed.pendingBytes,"failed complete native import releases pending geometry without storing");
    Write(path,fixture.bytes);const auto restored=Actual(host,path,fixture,Route::DirectPmx);const auto after=gc::GetProcessStatistics();
    if(!build_profile::original)Check(after.hits==failed.hits&&after.stores==failed.stores+1,"first successful restored full import still misses and stores only now");
    Equal(restored,Actual(host,path,fixture,Route::DirectPmx));std::printf("PASS %s\n",stage);
}
ref::Fixture LargePmx() {
    // Keep the 17-batch workload independent of the tunable parallel threshold.
    auto fixture=ref::Pmx(131073,4,4,4,true);
    const auto oldEnd=fixture.vertexEnd;
    ref::Bytes bytes(fixture.bytes.begin(),fixture.bytes.begin()+static_cast<std::ptrdiff_t>(fixture.vertexStart));
    for(std::uint32_t i=0;i<fixture.vertices;++i) {
        for(float v:{float(i%3),float((i+1)%3),float(i%2),0.f,0.f,1.f,float(i%2),float((i+1)%2)})ref::Put(bytes,v);
        for(unsigned uv=0;uv<4;++uv)for(unsigned c=0;c<4;++c)ref::Put(bytes,float(i*17+uv*4+c)*.125f);
        const auto type=static_cast<std::uint8_t>(i%4);ref::Put(bytes,type);ref::SignedIndex(bytes,0,4);
        if(type==1||type==3) {
            ref::SignedIndex(bytes,0,4);ref::Put(bytes,.3f);
            if(type==3)for(float v:{1.f,2.f,3.f,.1f,.2f,.3f,1.3f,-2.7f,3.1f})ref::Put(bytes,v);
        } else if(type==2) {
            for(unsigned b=0;b<3;++b)ref::SignedIndex(bytes,0,4);
            for(float v:{.1f,.2f,.3f,.4f})ref::Put(bytes,v);
        }
        ref::Put(bytes,.75f);
    }
    fixture.vertexEnd=static_cast<std::int64_t>(bytes.size());
    bytes.insert(bytes.end(),fixture.bytes.begin()+static_cast<std::ptrdiff_t>(oldEnd),fixture.bytes.end());
    fixture.indexEnd+=fixture.vertexEnd-oldEnd;fixture.bytes=std::move(bytes);return fixture;
}
std::vector<std::string> PreparationLines(const fs::path& path) {
    std::ifstream in(path);std::vector<std::string> result;std::string line;
    while(std::getline(in,line))if(line.find("PMX_PREPARE ")!=std::string::npos)result.push_back(std::move(line));
    return result;
}
void ParallelRoundTrip(Host& host,Environment& environment) {
    stage="actual-large-PMX-parallel-cache-serial";std::printf("STAGE %s\n",stage);
    auto fixture=LargePmx();const auto path=root/L"parallel-round-trip.pmx",trace=root/L"parallel-trace.log";Write(path,fixture.bytes);
    ProcessEnvironment policy("MMS_PARALLEL_PREPARE_DISABLE"),diagnostic("MIKUMIKUSTUDIO_TRACE_FILE");
    diagnostic.Set(trace.string());policy.Set("");environment.Set(true);
    const auto parallel=Actual(host,path,fixture,Route::DirectPmx);const auto lines=PreparationLines(trace);
    if(build_profile::original)Check(lines.empty(),"original production loader never enters the CPU worker helper");
    else Check(lines.size()==1&&lines[0].find("result=0 workers=2 batches=17 vertices=131073 bytes=")!=std::string::npos,
        "actual large cache-disabled production load joined two real CPU workers and all seventeen batches");
    policy.Set("1");const auto serial=Actual(host,path,fixture,Route::DirectPmx);Equal(parallel,serial);
    Check(PreparationLines(trace)==lines,"process disable uses the original field parser without entering workers");
    policy.Set("");environment.Set(false);const auto before=gc::GetProcessStatistics();
    const auto cold=Actual(host,path,fixture,Route::DirectPmx);const auto afterCold=gc::GetProcessStatistics();const auto coldLines=PreparationLines(trace);Equal(parallel,cold);
    if(build_profile::original)Check(coldLines.empty()&&afterCold.stores==before.stores,"original large loader keeps both optimizations disabled");
    else Check(coldLines.size()==lines.size()+1&&afterCold.stores==before.stores+1&&afterCold.hits==before.hits,
        "actual parallel cold miss publishes one complete geometry cache entry");
    const auto warm=Actual(host,path,fixture,Route::DirectPmx);Equal(cold,warm);
    Check(PreparationLines(trace)==coldLines,"warm geometry clone does not prepare or launch CPU workers");
    if(!build_profile::original)Check(gc::GetProcessStatistics().hits==afterCold.hits+1,"actual large warm load uses its cached parsed geometry");
    LaterFailureDoesNotPublish(host,environment,&fixture);
    std::printf("PASS actual large PMX serial/parallel/cache and later failure profile=%s\n",build_profile::original?"original-disabled":"full-workers");
}
}
int wmain(int argc,wchar_t** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0);Check(argc==2,"provide a private evidence directory");
    root=fs::absolute(argv[1])/(L"host-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));root.make_preferred();
    Check(root.native().size()+48<256&&fs::create_directories(root),"create fresh bounded native-loader fixture directory");
    Environment environment;Host host;
    FullRoundTrip(host,environment,ref::Pmd(3,true),Route::PmdEntry,"real-PMD-entry");
    FullRoundTrip(host,environment,ref::Pmd(12000,true),Route::PmdEntry,"real-PMD-large-index-stream");
    PmdTailAdmission(host,environment);
    FullRoundTrip(host,environment,ref::Pmx(3,0,1,1,true),Route::PmdEntry,"real-PMX-via-PMD-entry");
    FullRoundTrip(host,environment,ref::Pmx(3,2,2,2,true),Route::DirectPmx,"real-direct-PMX-two-UV");
    FullRoundTrip(host,environment,ref::Pmx(3,4,4,4,true),Route::DirectPmx,"real-direct-PMX-four-UV-wide-index");
    LaterFailureDoesNotPublish(host,environment);
    ParallelRoundTrip(host,environment);
    std::printf("PASS actual hidden Win32/D3D9 loader geometry cache: %u checks profile=%s\n",checks,build_profile::original?"original-disabled":"full-cache");return 0;
}
