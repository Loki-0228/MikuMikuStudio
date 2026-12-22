// ===========================================================================
// VA 0x004089F0 - ResolveUserFilePath (original: sub_4089F0, 0x47D bytes)
// VA 0x00407DA0 - ConvertMaterialName (original: sub_407DA0, 0x280 bytes)
// VA 0x00407490 - LoadTextureShared  (original: sub_407490, 0x1CD bytes)
// ===========================================================================
// Path helpers of the model-load chain.
//
// 0x4089F0: __thiscall(appPathBuf, widePath).  Resolves a user file by
//   probing, in order: "%s%s"(buf+512 dir, tail-from-"UserFile"), the same
//   with buf+0, the raw path, then the UserFile\Model / UserFile\Wave /
//   UserFile\Accessory fallbacks by extension (pmd/wav/x/vac).  Result is
//   stored wide at buf wchar 1512 (byte 3024); 0 on failure.
//
// 0x407DA0: __thiscall(renderSub, ansiName, wideOut, sizeInWords, dirW).
//   Converts a narrow (SJIS) PMD material/texture name to wide, trying the
//   ACP conversion first and then four stored _locale_t handles at
//   renderSub dwords 30001..30004 (bytes 120004..120016), keeping the
//   first variant whose file exists.  NOTE: the original passes the wide
//   buffers to _sopen_s - the CRT entry is actually _wsopen_s (wide);
//   documented as an IDA FLIRT mislabel in docs/ARCHITECTURE.md.
//
// 0x407490: __thiscall(renderSub, widePath).  Shared texture cache: up to
//   10000 entries of (texture*, name*, pixel-colour) at renderSub dword 1
//   (byte 4), stride 12.  Loads via D3DXCreateTextureFromFileExW (mipmaps
//   1024 with a no-mipmap retry), stores the bottom-left pixel colour at
//   entry+12..14, returns 1 on success.
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cstring>

#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>

#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/accessory_import.hpp"
#include "mikumikustudio/d3d_wrapper.hpp"
#include "mikumikustudio/model_alpha_pass.hpp"
#include "mikumikustudio/path_workspace.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/text_encoding.hpp"

#include "mikumikustudio/texture_lookup.hpp"
#include "mikumikustudio/texture_prepare_cache.hpp"
#include "mikumikustudio/import_texture_cache.hpp"
#include "project_model_path.hpp"
#include "../plugins/legacy_file_callbacks.hpp"

#include "mikumikustudio/d3d9_resource_pool.hpp"

namespace mikumikustudio {
namespace {

// minimal D3DX constants/struct for the dynamic loader (no SDK headers)
constexpr UINT kD3dxDefault = 0xFFFFFFFFu;
struct ImgInfo {                    // first fields of D3DXIMAGE_INFO
    UINT Width, Height, Depth, MipLevels;
    UINT rest[16];
};

using legacy_mmd_plugin::files::ModelInput;
using ProbeMode = ModelInput::ProbeMode;
bool WsOpenOk(const wchar_t* path, ProbeMode mode = ProbeMode::Shared) {
    return ModelInput::Probe(path, mode);
}

}  // namespace

static const wchar_t* ResolveUserFilePathImpl(PathResolutionWorkspace& workspace,
                                            const wchar_t* path, bool allowRelativeRaw,
                                            ProbeMode mode = ProbeMode::Shared) {
    wchar_t* out = workspace.resolvedPath;
    const wchar_t* dirBase = workspace.executableDirectory;
    wchar_t tmp[256];
    if (path[0] == L'\0') {
        out[0] = L'\0';
        return out;
    }
    const wchar_t* uf = wcsstr(path, L"UserFile");
    if (uf != nullptr) {
        // A logical stream can also answer a speculative UserFile alias.
        // Preserve its original absolute identity before trying relocation.
        if (mode == ProbeMode::Model && std::filesystem::path(path).is_absolute() &&
            GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
            const auto error = GetLastError();
            if ((error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) &&
                WsOpenOk(path, ProbeMode::MissingModel)) {
                wcscpy_s(out, kPathFieldCapacity, path);
                return out;
            }
        }
        swprintf_s(tmp, 0x100, L"%s%s", dirBase, uf);
        bool ok = WsOpenOk(tmp, mode);
        if (!ok &&
            workspace.projectDirectory[0] != L'\0') {
        swprintf_s(tmp, 0x100, L"%s%s",
                       workspace.projectDirectory, uf);
            ok = WsOpenOk(tmp, mode);
        }
        if (ok) {
            wcscpy_s(out, 0x100, tmp);
            return out;
        }
    }
    if ((allowRelativeRaw || std::filesystem::path(path).is_absolute()) && WsOpenOk(path, mode)) {
        wcscpy_s(out, 0x100, path);
        return out;
    }
    const size_t len = wcslen(path);
    if (len < 3) {
        out[0] = L'\0';
        return out;
    }
    const wchar_t* ext = &path[len - 3];
    const wchar_t* scan = ext;
    const wchar_t* sub = nullptr;
    if (wcscmp(scan, L"pmd") == 0 || wcscmp(scan, L"P") == 0)
        sub = L"UserFile\\Model";
    else if (wcscmp(&path[len - 3], L"wav") == 0 ||
             wcscmp(&path[len - 3], L"WAV") == 0)
        sub = L"UserFile\\Wave";
    else if ((wcscmp(&path[len - 3], L"x") == 0 ||
              wcscmp(&path[len - 3], L"X") == 0) ||
             (wcscmp(&path[len - 3], L"vac") == 0 ||
              wcscmp(&path[len - 3], L"V") == 0))
        sub = L"UserFile\\Accessory";
    if (sub == nullptr) {
        out[0] = L'\0';
        return out;
    }
    // walk back to the last path separator (fail if none)
    while (scan > path && *scan != L'\\') --scan;
    if (*scan != L'\\') {
        out[0] = L'\0';
        return out;
    }
    swprintf_s(tmp, 0x100, L"%s%s%s", dirBase, sub, scan);
    if (WsOpenOk(tmp, mode)) {
        wcscpy_s(out, 0x100, tmp);
        return out;
    }
    out[0] = L'\0';
    return out;
}

const wchar_t* project_model::ResolvePath(PathResolutionWorkspace& workspace, const wchar_t* path) {
    return ResolveUserFilePathImpl(workspace, path, true, ProbeMode::Model);
}

const wchar_t* ResolveUserFilePath(PathResolutionWorkspace& workspace,
                                   const wchar_t* path) {      // 0x4089F0
    return ResolveUserFilePathImpl(workspace, path, true);
}

template<class Visit>
static bool VisitDecodedUserPaths(const char* mbName, size_t sizeWords, Visit visit) {
    if (!mbName || !*mbName) return false;
#if MMD_ORIGINAL_PROFILE
    std::wstring decoded;
    if (text_encoding::HasUtf8Bom(mbName) ||
        !text_encoding::Decode(mbName, 932, decoded) ||
        decoded.size() >= 256 || decoded.size() >= sizeWords) return false;
    return visit(decoded);
#else
    const bool utf8 = text_encoding::HasUtf8Bom(mbName);
    for (const auto cp : text_encoding::PathDecodingOrder()) {
        std::wstring decoded;
        if (!text_encoding::Decode(utf8 ? mbName + 3 : mbName,
                                   utf8 ? CP_UTF8 : cp, decoded))
            continue;
        if (decoded.size() >= 256 || decoded.size() >= sizeWords)
            continue;
        if (visit(decoded))
            return true;
        if (utf8) break;
    }
    return false;
#endif
}

bool ResolveAnsiUserFile(unsigned char*, const char* mbName, wchar_t* wideOut,
                         rsize_t sizeWords, PathResolutionWorkspace& paths) {
    wcscpy_s(wideOut, sizeWords, L"");
    return VisitDecodedUserPaths(mbName, sizeWords, [&](const std::wstring& decoded) {
        const auto value = ResolveUserFilePath(paths, decoded.c_str());
        if (!*value) return false;
        wcsncpy_s(wideOut, sizeWords, value, _TRUNCATE);
        return true;
    });
}

bool accessory_import::ResolveVacMeshPath(const char* reference, const wchar_t* descriptorDirectory,
                                          wchar_t* output, std::size_t capacity,
                                          PathResolutionWorkspace& workspace) {
    if (VisitDecodedUserPaths(reference, capacity, [&](const std::wstring& decoded) {
        std::filesystem::path mesh(decoded);
        if (!mesh.is_absolute()) {
            if (mesh.has_root_path()) return false;
            mesh = std::filesystem::path(descriptorDirectory) / mesh;
        }
        mesh = mesh.lexically_normal().make_preferred();
        return mesh.native().size() < capacity && WsOpenOk(mesh.c_str()) &&
            wcscpy_s(output, capacity, mesh.c_str()) == 0;
    })) return true;

    // The descriptor already anchored the relative attempt. Consult the
    // project and installation roots without consulting the process CWD.
    return VisitDecodedUserPaths(reference, capacity, [&](const std::wstring& decoded) {
        const auto legacy = ResolveUserFilePathImpl(workspace, decoded.c_str(), false);
        if (!*legacy) return false;
        const auto length = GetFullPathNameW(legacy, static_cast<DWORD>(capacity), output, nullptr);
        return length != 0 && length < capacity;
    });
}

namespace {
enum class FilePresence { File, Missing, Uncertain };

FilePresence ProbeFileReference(const std::wstring& path, bool* locallyMissing = nullptr) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES)
        return (attributes & FILE_ATTRIBUTE_DIRECTORY) ? FilePresence::Uncertain : FilePresence::File;
    switch (GetLastError()) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND:
        if (locallyMissing) *locallyMissing = true;
        return FilePresence::Missing;
    case ERROR_INVALID_DRIVE: case ERROR_BAD_NETPATH: case ERROR_BAD_NET_NAME:
        return FilePresence::Missing;
    default:
        return FilePresence::Uncertain;
    }
}
} // namespace

bool accessory_import::ResolveProjectReference(const char* storedPath, wchar_t* output,
        std::size_t capacity, PathResolutionWorkspace& workspace) {
    if (VisitDecodedUserPaths(storedPath, capacity, [&](const std::wstring& decoded) {
        const std::filesystem::path path(decoded);
        return path.is_absolute() && ProbeFileReference(decoded) == FilePresence::File &&
            wcscpy_s(output, capacity, decoded.c_str()) == 0;
    })) return true;
    return ResolveAnsiUserFile(nullptr, storedPath, output, capacity, workspace);
}

bool project_model::Reference::Confirm(project_relocation::RootMappings& roots, std::wstring_view loaded) const {
    if (missingSpellings.size() == 1)
        return roots.AddConfirmedFile(missingSpellings.front(), loaded);
    const auto leaf = [](std::wstring_view path) {
        const auto separator = path.find_last_of(L"/\\");
        return separator == path.npos ? path : path.substr(separator + 1);
    };
    const auto selectedName = leaf(loaded);
    const std::wstring* match = nullptr;
    for (const auto& original : missingSpellings) {
        if (!project_relocation::detail::Equal(leaf(original), selectedName)) continue;
        if (match) return false;
        match = &original;
    }
    return match && roots.AddConfirmedFile(*match, loaded);
}

project_model::Reference project_model::Locate(const char* wirePath,
        const std::filesystem::path& projectDirectory, const project_relocation::RootMappings& roots,
        Source source) {
    using namespace project_relocation;
    Reference result;
    std::vector<std::wstring> missing;
    bool uncertain = false;
    bool explicitRelative = false;
    bool locallyMissing = false;
    VisitDecodedUserPaths(wirePath, kPathFieldCapacity, [&](const std::wstring& decoded) {
        std::filesystem::path path(decoded);
#if !MMD_ORIGINAL_PROFILE
        if (text_encoding::HasUtf8Bom(wirePath) && !path.is_absolute()) {
            explicitRelative = true;
            // A marker is an explicit project-relative reference. Drive- or
            // root-relative names still depend on ambient process state.
            if (path.has_root_path() || !projectDirectory.is_absolute()) return false;
        }
#endif
        if (!path.has_root_path() && projectDirectory.is_absolute()) path = projectDirectory / path;
        auto original = NormalizeFile(path.native());
        if (original.empty()) return false; // ordinary resolver still supports legacy relative references
        if (std::find(missing.begin(), missing.end(), original) != missing.end()) return false;
        const auto presence = ProbeFileReference(original, &locallyMissing);
        if (presence == FilePresence::File) {
            result.tryLegacy = false;
            result.exactPath = std::move(original);
            return true;
        }
        if (presence == FilePresence::Missing)
            missing.push_back(std::move(original));
        else uncertain = true;
        return false;
    });
    if (!result.tryLegacy) return result;
    if (uncertain) { result.tryLegacy = false; return result; }
    result.missingSpellings = std::move(missing);
    std::vector<std::wstring> candidates;
    for (const auto& original : result.missingSpellings) {
        const auto inferred = roots.Infer(original, kPathFieldCapacity);
        if (inferred.status == Status::NoMatch) continue;
        result.tryLegacy = false;
        if (inferred.status != Status::Candidate) return result;
        if (std::find(candidates.begin(), candidates.end(), inferred.path) == candidates.end())
            candidates.push_back(inferred.path);
    }
    // A provider can return a generic model stream even if the original
    // resource directory is gone. Confirmed relocations must take precedence
    // over that probe, including an ambiguous or overlong result.
    if (result.tryLegacy && source == Source::ModelStream && locallyMissing &&
        result.missingSpellings.size() == 1 && result.missingSpellings.front().size() < kPathFieldCapacity &&
        WsOpenOk(result.missingSpellings.front().c_str(), ProbeMode::MissingModel)) {
        result.tryLegacy = false;
        result.exactPath = std::move(result.missingSpellings.front());
        result.missingSpellings.clear();
        return result;
    }
    if (candidates.size() == 1) {
        result.exactPath = std::move(candidates.front());
    } else {
        // Different code pages can describe different files under the same
        // confirmed root. Only a single existing, accessible spelling can win.
        for (const auto& candidate : candidates) {
            const auto presence = ProbeFileReference(candidate);
            if (presence == FilePresence::Missing) continue;
            if (presence == FilePresence::Uncertain || !result.exactPath.empty()) {
                result.exactPath.clear();
                break;
            }
            result.exactPath = candidate;
        }
    }
    // Preserve the anchored missing spellings and confirmed-root recovery
    // above, but never let a missing explicit reference fall back to CWD.
    if (explicitRelative) result.tryLegacy = false;
    return result;
}

errno_t ConvertMaterialName(unsigned char* sub, const char* mbName,
                            wchar_t* wideOut, rsize_t sizeWords,
                            const wchar_t* dirW) {             // 0x407DA0
    wchar_t probe[512];
    errno_t result = wcscpy_s(wideOut, sizeWords, L"");
    if (mbName[0] == '\0')
        return result;

#if MMD_ORIGINAL_PROFILE
    std::wstring decoded;
    if (text_encoding::HasUtf8Bom(mbName) ||
        !text_encoding::Decode(mbName, 932, decoded) || decoded.size() >= sizeWords)
        return ERROR_NO_UNICODE_TRANSLATION;
    return wcscpy_s(wideOut, sizeWords, decoded.c_str());
#else

    int cw = MultiByteToWideChar(0, 0, mbName, -1, nullptr, 0);
    wchar_t* tmp = static_cast<wchar_t*>(malloc(2 * cw));
    if (MultiByteToWideChar(0, 0, mbName,
                            static_cast<int>(strlen(mbName)) + 1, tmp, cw))
        wcsncpy_s(wideOut, sizeWords, tmp, _TRUNCATE);
    free(tmp);

    // probe ACP result, then the four stored locale conversions
    for (int li = 0; li < 5; ++li) {
        swprintf_s(probe, 0x200, L"%s%s", dirW, wideOut);
        if (WsOpenOk(probe))
            return 0;
        if (li < 4)
            _mbstowcs_s_l(nullptr, wideOut, sizeWords, mbName, _TRUNCATE,
                reinterpret_cast<D3DRenderer*>(sub)->localeTable[li]);
    }
    return result;
#endif
}

int LoadTextureShared(unsigned char* sub, wchar_t* path) {     // 0x407490
    if (path[0] == L'\0')
        return 0;
    D3DRenderer* r = reinterpret_cast<D3DRenderer*>(sub);
#if !MMD_ORIGINAL_PROFILE
    int capturedResult = 0;
    if (import_texture_cache::TryLoadCaptured(r, path, capturedResult)) return capturedResult;
#endif
    IDirect3DDevice9* dev = r->device;
    // Cache is the wrapper's 10000-entry resourcePool (stride 12 on x86, 24 on
    // x64; the original write base is sub+0 at 0x40750A): heapBuffer holds the name*,
    // comObject the texture*; the rgb triple is written to the tag
    // dword (originally +0xC..+0xE), which falls into the NEXT entry's first
    // dword in the flat view (never scanned). The original scan base is
    // sub+4 (0x4074AF), i.e. it reads {name, tex} pairs.
    // (Port fix: an earlier layout read the texture pointer as the name,
    // crashing the wcscmp scan on the second texture - found by desktop
    // runtime testing with Luka_Megurine.pmd, docs/ARCHITECTURE.md §8.)
    if (FindTextureResource(r, path) != nullptr)
        return 1;
    int used = 0;
    while (used < 10000 && r->resourcePool[used].heapBuffer != nullptr)
        ++used;
    // Deliberate hardening: the original counts pool entries against
    // 10000 (0x140008C45) but never checks the counter after the loop,
    // then derives the write base from it (0x140008C55 onward, used*24) and
    // writes the name, the texture and the colour there. A full pool
    // therefore writes one slot past the array, which on x64 lands on the
    // localeTable at +240008. This port instead refuses to add the entry.
    // Defect MB-26.
    if (used >= 10000)
        return 0;
    // The RGB sample occupies the low three bytes of this entry's tag.
    // Do not retain the original x86 wrapper-relative +0xC/+0xE offsets:
    // x64 pointer widening would otherwise overwrite the next cache entry.
    unsigned char* tagBytes =
        reinterpret_cast<unsigned char*>(&r->resourcePool[used].tag);
    auto* entryTex = reinterpret_cast<IDirect3DTexture9**>(
        &r->resourcePool[used].comObject);
    auto* entryName = reinterpret_cast<wchar_t**>(
        &r->resourcePool[used].heapBuffer);
    ImgInfo info = {};
    HRESULT hr;
    auto* d3dx = &d3dx::Get();
    if (!d3dx->Load() || d3dx->fromFileExW == nullptr)
        return 0;
    const auto load = [&](DWORD usage) {
#if MMD_ORIGINAL_PROFILE
        return d3dx->fromFileExW(dev, path, kD3dxDefault, kD3dxDefault, 1, LockableTextureUsage(dev, usage),
            D3DFMT_A8R8G8B8, SceneResourcePool(dev), kD3dxDefault, kD3dxDefault, 0, &info, nullptr, entryTex);
#else
        return texture_prepare_cache::Create(d3dx->fromFileExW, dev, path,
            kD3dxDefault, kD3dxDefault, 1, LockableTextureUsage(dev, usage), D3DFMT_A8R8G8B8, SceneResourcePool(dev),
            kD3dxDefault, kD3dxDefault, 0, &info, nullptr, entryTex);
#endif
    };
    hr = load(1024);
    if (info.Width == 1 && info.Height == 1 && hr == 0) {
        if (*entryTex != nullptr) {
            (*entryTex)->Release();
            *entryTex = nullptr;
        }
        hr = load(0);
    }
    if (FAILED(hr) &&
        FAILED(load(0))) {
        *entryTex = nullptr;
        return 0;
    }
    const size_t plen = wcslen(path) + 1;
    *entryName = static_cast<wchar_t*>(malloc(2 * plen));
    wcscpy_s(*entryName, plen, path);

    CacheTextureColorAndAlpha(*entryTex, tagBytes);
    InvalidateTextureLookup();
    return 1;
}

}  // namespace mikumikustudio
