#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <mms/scene.h>
#include <mms/render_image.h>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <thread>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
constexpr wchar_t WindowClass[] = L"MMSModelImportProbe";
constexpr UINT Inspect = WM_APP + 0x69;
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
bool Same(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
bool Same(MmsObjectRef a, MmsObjectRef b) { return Same(a.id, b.id) && a.generation == b.generation; }

std::wstring InputPath(bool second) {
    wchar_t path[256]{};
    const auto length = GetEnvironmentVariableW(second ? L"MMS_TEST_MODEL_B" : L"MMS_TEST_MODEL_A", path, 256);
    return length && length < 256 ? std::wstring(path, length) : std::wstring{};
}

std::string Utf8(const std::wstring& path) {
    const auto size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path.data(), int(path.size()), nullptr, 0, nullptr, nullptr);
    std::string text(size, '\0');
    if (size) WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path.data(), int(path.size()), text.data(), size, nullptr, nullptr);
    return text;
}

struct Probe {
    const MmsHostV1& host;
    MmsSceneApiV1 scene{};
    MmsSceneEditApiV1 edit{};
    MmsObjectRef a{}, b{}, output{}, frozenA{}, removed{};
    MmsHandle frozen = 0;
    MmsSnapshotV1 textureSnapshot{};
    MmsId diffuseTexture{};
    MmsSceneApiV1 sceneImages{};
    MmsRenderImageApiV1 images{};
    MmsResult sceneImageVersion = MMS_E_NOT_READY;
    MmsObjectRef originalTextureObject{};
    MmsId originalTexture{};
    MmsHandle originalImage{};
    MmsRenderImageInfoV1 originalInfo{};
    MmsRenderImageMapV1 originalMapping{};
    MmsHandle beforeReload{};
    MmsObjectRef beforeReloadObject{};
    MmsId beforeReloadTexture{};
    unsigned opened = 0;
    bool pending = false, second = false;
    MmsResult result = MMS_E_NOT_READY;
    HWND window = nullptr;
    HMODULE module = nullptr;

    MmsResult Fail(const char* detail) const {
        host.log(host.context, 1, {detail, std::strlen(detail)});
        return MMS_E_FAILED;
    }
};

MmsResult ReadMesh(Probe& p, MmsHandle handle, MmsObjectRef object) {
    MmsSpan meshes{};
    if (const auto r = p.scene.readChannel(p.scene.context, handle, object, MMS_CHANNEL_MESH, &meshes)) return r;
    if (meshes.count != 1 || meshes.stride != sizeof(MmsMeshV1) || !meshes.data) return p.Fail("model mesh missing");
    const auto& mesh = *static_cast<const MmsMeshV1*>(meshes.data);
    return mesh.vertices.count >= 3 && mesh.triangles.count >= 1 ? MMS_OK : p.Fail("model mesh has no indexed triangle");
}

MmsResult InspectTexture(Probe& p, unsigned action, uint64_t channels) {
    const bool retained = action == 19;
    if (channels != MMS_CHANNEL_MATERIALS && channels != MMS_CHANNEL_TEXTURES &&
        channels != (MMS_CHANNEL_MATERIALS | MMS_CHANNEL_TEXTURES)) return MMS_E_ARGUMENT;
    if ((retained && !p.textureSnapshot.handle) || (action == 17 && p.textureSnapshot.handle)) return MMS_E_CONFLICT;
    MmsSnapshotV1 snapshot = p.textureSnapshot;
    if (!retained) {
        const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME, channels};
        if (const auto r = p.scene.acquire(p.scene.context, &query, &snapshot)) return r;
    }
    struct Lease {
        Probe& p;
        MmsHandle handle;
        ~Lease() { if (handle) p.scene.release(p.scene.context, handle); }
    } lease{p, retained ? 0 : snapshot.handle};
    MmsSpan objects{};
    if (const auto r = p.scene.objects(p.scene.context, snapshot.handle, &objects)) return r;
    if (objects.count != 1 || objects.stride != sizeof(MmsObjectV1) || !objects.data) return MMS_E_NOT_READY;
    const auto& model = *static_cast<const MmsObjectV1*>(objects.data);
    const auto object = model.object;
    if (!retained) {
        MmsSceneRevisionsV1 current{Header<MmsSceneRevisionsV1>()};
        if (p.scene.queryRevisions(p.scene.context, object, model.kind, 0, &current) != MMS_OK ||
            (current.observedChannels & channels) != channels || (current.dirtyChannels & channels) ||
            current.materialRevision != model.materialRevision ||
            ((channels & MMS_CHANNEL_TEXTURES) && !current.textureRevision))
            return p.Fail("texture revision probe disagrees with fresh bind data");
    }
    MmsId id = p.diffuseTexture;
    if (channels & MMS_CHANNEL_MATERIALS) {
        MmsSpan materials{};
        if (const auto r = p.scene.readChannel(p.scene.context, snapshot.handle, object, MMS_CHANNEL_MATERIALS, &materials)) return r;
        if (materials.count != 1 || materials.stride != sizeof(MmsMaterialV1) || !materials.data)
            return p.Fail("expected one textured material");
        id = static_cast<const MmsMaterialV1*>(materials.data)->texture;
        if (!id.hi && !id.lo) return p.Fail("material has no diffuse texture");
    }
    std::string line = "SCENE_TEXTURE\t" + std::to_string(channels) + "\t" + std::to_string(snapshot.sceneRevision)
        + "\t" + std::to_string(snapshot.structureRevision) + "\t" + std::to_string(model.materialRevision)
        + "\t" + std::to_string(id.hi) + "\t" + std::to_string(id.lo);
    if (channels & MMS_CHANNEL_TEXTURES) {
        MmsSpan textures{};
        if (const auto r = p.scene.readChannel(p.scene.context, snapshot.handle, object, MMS_CHANNEL_TEXTURES, &textures)) return r;
        if (textures.stride != sizeof(MmsTextureV1) || !textures.data) return p.Fail("texture channel is unavailable");
        const auto* rows = static_cast<const MmsTextureV1*>(textures.data);
        const MmsTextureV1* match = nullptr;
        for (size_t i = 0; i < textures.count; ++i) if (Same(id, rows[i].id)) {
            if (match) return p.Fail("duplicate diffuse texture identity");
            match = &rows[i];
        }
        if (!match || !match->path.data) return p.Fail("material references an absent scene texture");
        line += "\t" + std::to_string(match->width) + "\t" + std::to_string(match->height)
            + "\t" + std::to_string(match->format) + "\t" + std::to_string(match->colorSpace)
            + "\t" + std::to_string(match->revision) + "\t";
        line.append(match->path.data, match->path.bytes);
    }
    if (!retained && (channels & MMS_CHANNEL_MATERIALS)) p.diffuseTexture = id;
    if (action == 17) {
        p.textureSnapshot = snapshot;
        p.originalTextureObject = object;
        p.originalTexture = id;
        lease.handle = 0;
    }
    p.host.log(p.host.context, 1, {line.data(), line.size()});
    return MMS_OK;
}

MmsResult LogPixels(Probe& p, const char* label, const MmsRenderImageInfoV1& info,
                    const MmsRenderImageMapV1& mapping) {
    if (!mapping.pixels || !mapping.mapping || mapping.rowStride != uint64_t(info.width) * 4 ||
        mapping.rowStride != info.rowStride || mapping.byteCount != info.byteCount ||
        mapping.byteCount != info.rowStride * info.height || mapping.byteCount > 512)
        return p.Fail("unexpected pitched texture image in probe fixture");
    static constexpr char hex[] = "0123456789abcdef";
    const auto* bytes = static_cast<const unsigned char*>(mapping.pixels);
    std::string line = std::string("SCENE_IMAGE\t") + label + "\t" + std::to_string(GetCurrentThreadId()) +
        "\t" + std::to_string(info.width) + "\t" + std::to_string(info.height) +
        "\t" + std::to_string(info.format) + "\t" + std::to_string(info.colorSpace) +
        "\t" + std::to_string(info.alphaMode) + "\t" + std::to_string(mapping.rowStride) + "\t";
    for (uint64_t i = 0; i < mapping.byteCount; ++i) {
        line.push_back(hex[bytes[i] >> 4]);
        line.push_back(hex[bytes[i] & 15]);
    }
    p.host.log(p.host.context, 1, {line.data(), line.size()});
    return MMS_OK;
}

MmsResult ReadImage(Probe& p, MmsHandle image, const char* label, bool keepMapping) {
    MmsRenderImageInfoV1 info{};
    if (const auto r = p.images.describe(p.images.context, image, &info)) return r;
    MmsRenderImageMapV1 mapping{};
    if (const auto r = p.images.mapRead(p.images.context, image, &mapping)) return r;
    MmsResult r = MMS_E_FAILED;
    try { r = LogPixels(p, label, info, mapping); } catch (...) { r = MMS_E_MEMORY; }
    if (keepMapping && r == MMS_OK) {
        p.originalMapping = mapping;
        p.originalInfo = info;
        return MMS_OK;
    }
    const auto unmap = p.images.unmap(p.images.context, mapping.mapping);
    return r ? r : unmap;
}

MmsResult InspectTextureImage(Probe& p, unsigned mode) {
    const bool keep = mode == 1;
    if (p.sceneImageVersion != MMS_OK) return p.sceneImageVersion;
    const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME, MMS_CHANNEL_TEXTURES};
    MmsSnapshotV1 snapshot{};
    const auto& scene = p.sceneImages;
    if (const auto r = scene.acquire(scene.context, &query, &snapshot)) return r;
    struct Lease { const MmsSceneApiV1& api; MmsHandle handle; ~Lease() { if (handle) api.release(api.context, handle); } };
    Lease lease{scene, snapshot.handle};
    MmsSpan objects{};
    if (const auto r = scene.objects(scene.context, snapshot.handle, &objects)) return r;
    if (objects.count != 1 || objects.stride != sizeof(MmsObjectV1) || !objects.data) return MMS_E_NOT_READY;
    const auto object = static_cast<const MmsObjectV1*>(objects.data)->object;
    const auto capture = p.sceneImages.acquireTextureImage;
    if (keep) {
        if (p.originalImage) return MMS_E_CONFLICT;
        const auto rejected = [&](MmsHandle source, MmsId id, MmsResult expected) {
            MmsHandle sentinel = 31;
            return capture(scene.context, source, object, id, &sentinel) == expected && sentinel == 31;
        };
        MmsId absent = p.diffuseTexture;
        absent.lo ^= 1;
        if (!rejected(snapshot.handle, absent, MMS_E_NOT_FOUND)) return p.Fail("unknown texture did not preserve output");
        auto materialQuery = query;
        materialQuery.channels = MMS_CHANNEL_MATERIALS;
        MmsSnapshotV1 material{};
        if (const auto r = scene.acquire(scene.context, &materialQuery, &material)) return r;
        Lease materialLease{scene, material.handle};
        if (!rejected(material.handle, p.diffuseTexture, MMS_E_NOT_READY)) return p.Fail("unrequested texture channel did not preserve output");
        bool threadRejected = false;
        std::thread worker([&] { threadRejected = rejected(snapshot.handle, p.diffuseTexture, MMS_E_THREAD); });
        worker.join();
        if (!threadRejected) return p.Fail("background texture capture did not preserve output");
    }
    MmsHandle image = 0;
    if (const auto r = capture(scene.context, snapshot.handle, object, p.diffuseTexture, &image)) return r;
    struct ImageLease {
        const MmsRenderImageApiV1& api;
        MmsHandle handle;
        ~ImageLease() { if (handle) api.release(api.context, handle); }
    } pixels{p.images, image};
    MmsResult read = MMS_E_FAILED;
    std::thread reader([&] {
        try { read = ReadImage(p, image, "current", keep); } catch (...) { read = MMS_E_FAILED; }
    });
    reader.join();
    if (read != MMS_OK) return read;
    if (keep) { p.originalImage = image; pixels.handle = 0; }
    if (mode == 2) {
        if (p.beforeReload) return MMS_E_CONFLICT;
        p.beforeReload = snapshot.handle;
        p.beforeReloadObject = object;
        p.beforeReloadTexture = p.diffuseTexture;
        lease.handle = 0;
    }
    return MMS_OK;
}

MmsResult VerifyOriginalImage(Probe& p, bool finish) {
    if (!p.originalImage || !p.originalMapping.mapping || !p.textureSnapshot.handle) return MMS_E_NOT_READY;
    MmsHandle sentinel = 31;
    const auto stale = p.sceneImages.acquireTextureImage(p.sceneImages.context, p.textureSnapshot.handle,
        p.originalTextureObject, p.originalTexture, &sentinel);
    if (stale != MMS_E_STALE || sentinel != 31) return p.Fail("old texture snapshot did not report stale with unchanged output");
    if (!finish) return MMS_OK;
    p.scene.release(p.scene.context, p.textureSnapshot.handle);
    p.textureSnapshot = {};
    MmsResult status = MMS_E_FAILED;
    std::thread reader([&] {
        try {
            status = ReadImage(p, p.originalImage, "retained", false);
            if (status != MMS_OK) return;
            status = p.images.release(p.images.context, p.originalImage);
            if (status != MMS_OK) return;
            p.originalImage = 0;
            status = LogPixels(p, "mapping", p.originalInfo, p.originalMapping);
        } catch (...) { status = MMS_E_FAILED; }
    });
    reader.join();
    const auto unmap = p.images.unmap(p.images.context, p.originalMapping.mapping);
    p.originalMapping = {};
    return status ? status : unmap;
}

MmsResult InspectMaterials(Probe& p, bool reportFlags) {
    const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME,
        MMS_CHANNEL_MATERIALS};
    MmsSnapshotV1 snapshot{};
    if (const auto status = p.scene.acquire(p.scene.context, &query, &snapshot)) return status;
    struct Lease {
        Probe& p;
        MmsHandle handle;
        ~Lease() { p.scene.release(p.scene.context, handle); }
    } lease{p, snapshot.handle};
    MmsSpan objects{}, materials{};
    if (const auto status = p.scene.objects(p.scene.context, snapshot.handle, &objects)) return status;
    if (objects.count != (reportFlags ? 2u : 1u) || objects.stride != sizeof(MmsObjectV1) || !objects.data)
        return MMS_E_NOT_READY;
    if (reportFlags) {
        const auto* models = static_cast<const MmsObjectV1*>(objects.data);
        for (size_t i = 0; i < objects.count; ++i) {
            const auto& object = models[i];
            if (object.kind != MMS_OBJECT_MODEL || !object.sourcePath.data)
                return p.Fail("expected loaded PMD and PMX models");
            if (const auto r = p.scene.readChannel(p.scene.context, snapshot.handle, object.object,
                                                    MMS_CHANNEL_MATERIALS, &materials)) return r;
            if (!materials.data || materials.stride != sizeof(MmsMaterialV1))
                return p.Fail("invalid material channel layout");
            std::string line = "MODEL_MATERIAL_FLAGS\t";
            line.append(object.sourcePath.data, object.sourcePath.bytes);
            const auto* values = static_cast<const MmsMaterialV1*>(materials.data);
            for (size_t j = 0; j < materials.count; ++j) line += "\t" + std::to_string(values[j].flags);
            p.host.log(p.host.context, 1, {line.data(), line.size()});
        }
        return MMS_OK;
    }
    const auto& object = *static_cast<const MmsObjectV1*>(objects.data);
    if (const auto status = p.scene.readChannel(p.scene.context, snapshot.handle, object.object, MMS_CHANNEL_MATERIALS, &materials)) return status;
    if (materials.count != 3 || materials.stride != sizeof(MmsMaterialV1) || !materials.data)
        return p.Fail("expected three PMD materials");
    const auto facade = GetModuleHandleW(L"MMDFacade.dll");
    const auto modelId = reinterpret_cast<uint32_t (__cdecl*)(int)>(
        facade ? GetProcAddress(facade, "ExpGetPmdID") : nullptr);
    const auto legacyName = reinterpret_cast<const wchar_t*(WINAPI*)(uint64_t, uint32_t, int)>(
        facade ? GetProcAddress(facade, "GetMaterialName") : nullptr);
    const bool checkMme = GetEnvironmentVariableW(L"MMS_TEST_PMD_MME", nullptr, 0) != 0;
    if (!p.scene.readName || (checkMme && (!modelId || !legacyName)))
        return p.Fail("native or Facade material name interface missing");
    const auto id = checkMme ? modelId(0) : 0;
    if (checkMme && !id) return MMS_E_NOT_READY;
    for (unsigned i = 0; i < materials.count; ++i) {
        wchar_t expected[128]{};
        if (i != 1) GetEnvironmentVariableW(i == 0 ? L"MMS_TEST_PMD_FIRST" : L"MMS_TEST_PMD_LAST", expected, 128);
        const auto utf8 = Utf8(expected);
        const auto& material = static_cast<const MmsMaterialV1*>(materials.data)[i];
        const auto value = material.name;
        if (value.bytes != utf8.size() || (value.bytes && (!value.data || std::memcmp(value.data, utf8.data(), value.bytes))))
            return p.Fail("native scene snapshot returned the wrong PMD subset name");
        for (unsigned language : {0u, 1u}) {
            const MmsSceneNameQueryV1 nameQuery{Header<MmsSceneNameQueryV1>(), object.object,
                material.id, MMS_SCENE_NAME_MATERIAL, i, language, MMS_SCENE_NAME_DISPLAY};
            MmsSceneNameInfoV1 nameInfo{Header<MmsSceneNameInfoV1>()};
            if (const auto status = p.scene.readName(p.scene.context, &nameQuery, &nameInfo, nullptr, 0)) return status;
            if (nameInfo.h.size != sizeof(nameInfo) || nameInfo.h.major != 1 || nameInfo.h.minor ||
                !Same(nameInfo.element, material.id) || nameInfo.utf8Bytes != utf8.size() ||
                nameInfo.utf8Bytes > MMS_SCENE_NAME_MAX_UTF8_BYTES)
                return p.Fail("live native PMD name metadata differs from snapshot");
            std::string live(static_cast<size_t>(nameInfo.utf8Bytes) + 1, '\0');
            if (const auto status = p.scene.readName(p.scene.context, &nameQuery, &nameInfo, live.data(), live.size())) return status;
            if (nameInfo.h.size != sizeof(nameInfo) || nameInfo.h.major != 1 || nameInfo.h.minor ||
                !Same(nameInfo.element, material.id) || nameInfo.utf8Bytes != utf8.size() ||
                live.size() != utf8.size() + 1 || live.back() ||
                (utf8.size() && std::memcmp(live.data(), utf8.data(), utf8.size())))
                return p.Fail("live native PMD name differs from snapshot");
            if (!checkMme) continue;
            const auto* label = legacyName(id, i, language);
            if (*expected && !label) return MMS_E_NOT_READY; // Legacy MME observes models on render.
            if (std::wcscmp(label ? label : L"", expected)) return p.Fail("Facade PMD name differs from snapshot");
        }
    }
    return MMS_OK;
}

MmsResult CheckMmeRows(Probe& p, HWND list, bool expand) {
    wchar_t className[64]{};
    if (GetWindowThreadProcessId(list, nullptr) != GetCurrentThreadId() ||
        !GetClassNameW(list, className, 64) || _wcsicmp(className, WC_LISTVIEWW)) return MMS_E_ARGUMENT;
    wchar_t first[128]{}, last[128]{};
    GetEnvironmentVariableW(L"MMS_TEST_PMD_FIRST", first, 128);
    GetEnvironmentVariableW(L"MMS_TEST_PMD_LAST", last, 128);
    int firstRow = -1;
    std::wstring firstText, middleText;
    for (int row = 0; row < ListView_GetItemCount(list); ++row) {
        wchar_t text[512]{};
        LVITEMW item{};
        item.iSubItem = 0; item.pszText = text; item.cchTextMax = 512;
        SendMessageW(list, LVM_GETITEMTEXTW, row, reinterpret_cast<LPARAM>(&item));
        if (expand && std::wcsstr(text, L"fixture.pmd")) {
            ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_SetItemState(list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            PostMessageW(GetAncestor(list, GA_ROOT), WM_COMMAND, 40006, 0);
            return MMS_OK;
        }
        if (expand) continue;
        if (*first && std::wcsstr(text, first)) {
            firstRow = row;
            firstText = text;
        } else if (firstRow >= 0 && row == firstRow + 1) {
            middleText = text;
        }
        if (*last && std::wcsstr(text, last) && firstRow >= 0 && row == firstRow + 2) {
            for (const auto& label : {firstText, middleText, std::wstring(text)}) {
                const auto line = std::string("MMEffect subset row: ") + Utf8(label);
                p.host.log(p.host.context, 1, {line.data(), line.size()});
            }
            return MMS_OK;
        }
    }
    return MMS_E_NOT_READY;
}

MmsResult InspectScene(Probe& p, unsigned stage) {
    if (p.frozen && ReadMesh(p, p.frozen, p.frozenA) != MMS_OK) return p.Fail("frozen source mesh changed");
    if (stage == 8 && !p.opened) return MMS_E_NOT_READY;
    const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME,
        MMS_CHANNEL_MESH | MMS_CHANNEL_RIGIDS | MMS_CHANNEL_JOINTS | MMS_CHANNEL_DRAW_ORDER};
    MmsSnapshotV1 view{};
    if (const auto r = p.scene.acquire(p.scene.context, &query, &view)) return r;
    struct Lease {
        Probe& p;
        MmsHandle handle;
        ~Lease() { if (handle) p.scene.release(p.scene.context, handle); }
    } lease{p, view.handle};
    MmsSpan objects{};
    if (const auto r = p.scene.objects(p.scene.context, view.handle, &objects)) return r;
    if (stage == 3) return objects.count ? MMS_E_NOT_READY : MMS_OK;
    if (objects.count != 1 || objects.stride != sizeof(MmsObjectV1)) return MMS_E_NOT_READY;
    const auto& model = *static_cast<const MmsObjectV1*>(objects.data);
    if (model.kind != MMS_OBJECT_MODEL) return p.Fail("import did not publish a model");
    const bool second = stage >= 6;
    const auto expectedPath = Utf8(InputPath(second));
    if (model.sourcePath.bytes != expectedPath.size() || std::memcmp(model.sourcePath.data, expectedPath.data(), expectedPath.size()))
        return p.Fail("import resolved a different source path");
    if (const auto r = ReadMesh(p, view.handle, model.object)) return r;
    MmsSpan order{};
    if (const auto r = p.scene.readChannel(p.scene.context, view.handle, model.object, MMS_CHANNEL_DRAW_ORDER, &order)) return r;
    if (!order.data || order.count != 1 || static_cast<const MmsDrawOrderV1*>(order.data)->slot != 0)
        return p.Fail("single model did not occupy the original slot");
    MmsSceneRevisionsV1 current{Header<MmsSceneRevisionsV1>()};
    if (p.scene.queryRevisions(p.scene.context, model.object, MMS_OBJECT_MODEL, 0, &current) != MMS_OK ||
        (current.observedChannels & query.channels) != query.channels || (current.dirtyChannels & query.channels) ||
        current.structureRevision != model.structureRevision || current.meshRevision != model.meshRevision ||
        !current.topologyRevision || !current.vertexRevision)
        return p.Fail("published model revision probe disagrees with snapshot");
    if (!second) {
        MmsSpan rigids{}, joints{};
        if (const auto r = p.scene.readChannel(p.scene.context, view.handle, model.object, MMS_CHANNEL_RIGIDS, &rigids)) return r;
        if (const auto r = p.scene.readChannel(p.scene.context, view.handle, model.object, MMS_CHANNEL_JOINTS, &joints)) return r;
        if (rigids.count != 2 || joints.count != 1) return p.Fail("PMX physics disappeared across import history");
    }
    auto& previous = second ? p.b : p.a;
    if (stage == 4 || stage == 6) {
        if ((p.output.generation && !Same(model.object, p.output)) || (second && Same(model.object.id, p.a.id)))
            return p.Fail("import output or new logical identity disagrees with the scene");
    } else if (!Same(model.object.id, previous.id) || model.object.generation == previous.generation) {
        return p.Fail("replay/reopen did not keep the logical ID and issue a fresh runtime generation");
    }
    previous = model.object;
    if (stage == 4) { p.frozenA = model.object; p.frozen = view.handle; lease.handle = 0; }
    return MMS_OK;
}

void MMS_CALL Import(void* user) {
    auto& p = *static_cast<Probe*>(user);
    const auto source = Utf8(InputPath(p.second));
    const auto directory = source.substr(0, source.find_last_of("/\\") + 1);
    const auto rejected = [&](MmsString input, MmsResult expected) {
        const MmsObjectRef sentinel{{3, 7}, 13};
        auto out = sentinel;
        return p.edit.importModel(p.edit.context, input, &out) == expected && Same(sentinel, out);
    };
    const auto rejectsFile = [&](const char* name, MmsResult expected) {
        const auto path = directory + name;
        return rejected({path.data(), path.size()}, expected);
    };
    const auto result = [&]() -> MmsResult {
        if (source.empty() || !rejected({"relative.pmx", 12}, MMS_E_ARGUMENT) ||
            !rejected({"\xff", 1}, MMS_E_ARGUMENT) || !rejectsFile("missing.pmx", MMS_E_NOT_FOUND) ||
            !rejectsFile("invalid.pmx", MMS_E_ARGUMENT) || !rejectsFile("model.x", MMS_E_UNSUPPORTED))
            return p.Fail("bad model import changed the output or reported a wrong status");
        return p.edit.importModel(p.edit.context, {source.data(), source.size()}, &p.output);
    }();
    p.result = result;
    p.pending = false;
}

MmsResult Queue(Probe& p, bool second, bool remove) {
    if (p.pending) return MMS_E_CONFLICT;
    p.second = second;
    if (!remove) {
        void* context = p.edit.context;
        if (p.edit.importModel(context, {}, &p.output) != MMS_E_BUSY) return p.Fail("direct callback imported a model");
        MmsResult outside = MMS_OK;
        std::thread worker([&] { outside = p.edit.importModel(context, {}, &p.output); });
        worker.join();
        if (outside != MMS_E_THREAD) return p.Fail("background thread imported a model");
    }
    const auto run = remove ? +[](void* user) {
        auto& p = *static_cast<Probe*>(user);
        p.result = p.edit.removeModel(p.edit.context, p.a);
        p.pending = false;
    } : Import;
    MmsHandle task{};
    const auto status = p.host.enqueueUi(p.host.context, run, [](void* user) {
        auto& p = *static_cast<Probe*>(user);
        p.result = MMS_E_CANCELLED;
        p.pending = false;
    }, &p, &task);
    p.pending = status == MMS_OK;
    return status;
}

MmsResult QueueRemovalByPath(Probe& p) {
    if (p.pending) return MMS_E_CONFLICT;
    const auto path = Utf8(InputPath(false));
    if (path.empty()) return MMS_E_ARGUMENT;
    const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME, MMS_CHANNEL_DRAW_ORDER};
    MmsSnapshotV1 view{};
    if (const auto status = p.scene.acquire(p.scene.context, &query, &view)) return status;
    MmsObjectRef target{};
    unsigned matches = 0;
    MmsSpan objects{};
    const auto status = p.scene.objects(p.scene.context, view.handle, &objects);
    if (status == MMS_OK && objects.stride == sizeof(MmsObjectV1)) {
        const auto* entries = static_cast<const MmsObjectV1*>(objects.data);
        for (size_t i = 0; i < objects.count; ++i) {
            const auto& entry = entries[i];
            if (entry.kind == MMS_OBJECT_MODEL && entry.sourcePath.bytes == path.size() &&
                std::memcmp(entry.sourcePath.data, path.data(), path.size()) == 0) {
                target = entry.object;
                ++matches;
            }
        }
    }
    p.scene.release(p.scene.context, view.handle);
    if (status != MMS_OK) return status;
    if (matches != 1) return p.Fail("expected a unique model matching the removal path");
    p.a = target;
    return Queue(p, false, true);
}

MmsResult DropSource(HWND editor) {
    if (!IsWindow(editor) || GetWindowThreadProcessId(editor, nullptr) != GetCurrentThreadId()) return MMS_E_ARGUMENT;
    const auto source = InputPath(false);
    if (source.empty()) return MMS_E_ARGUMENT;
    const auto handle = GlobalAlloc(GHND, sizeof(DROPFILES) + (source.size() + 2) * sizeof(wchar_t));
    if (!handle) return MMS_E_MEMORY;
    auto* drop = static_cast<DROPFILES*>(GlobalLock(handle));
    if (!drop) { GlobalFree(handle); return MMS_E_FAILED; }
    drop->pFiles = sizeof(DROPFILES);
    drop->fWide = TRUE;
    std::memcpy(drop + 1, source.data(), source.size() * sizeof(wchar_t));
    GlobalUnlock(handle);
    // Window procedure takes ownership of the shell block.
    if (PostMessageW(editor, WM_DROPFILES, reinterpret_cast<WPARAM>(handle), 0)) return MMS_OK;
    GlobalFree(handle);
    return MMS_E_FAILED;
}

// Compare the two cache-validation strategies on an already opened PMM.
// The timed region stays on the UI thread and does not advance playback.
MmsResult MeasureBindProbes(Probe& p, LPARAM slotPlusOne) {
    if (slotPlusOne < 0 || slotPlusOne > 255) return MMS_E_ARGUMENT;
    auto& api = p.scene;
    constexpr uint64_t channels = MMS_CHANNEL_MESH | MMS_CHANNEL_BINDING | MMS_CHANNEL_BONES |
        MMS_CHANNEL_MATERIALS | MMS_CHANNEL_RIGIDS | MMS_CHANNEL_DRAW_ORDER;
    MmsObjectRef refs[255]{};
    uint32_t slots[255]{};
    MmsSceneRevisionsV1 baseline[255]{};
    unsigned count = 0, target = 0;
    enum class Capture { Discover, All, One, Order };
    auto capture = [&](Capture mode) -> MmsResult {
        const bool discover = mode == Capture::Discover;
        const bool filtered = mode == Capture::One || mode == Capture::Order;
        const unsigned first = filtered ? target : 0;
        const unsigned wanted = filtered ? 1 : count;
        MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME,
                              discover || mode == Capture::Order ? MMS_CHANNEL_DRAW_ORDER : channels};
        if (!discover) query.objects = {refs + first, wanted, sizeof(*refs), 1};
        MmsSnapshotV1 snap{};
        if (auto r = api.acquire(api.context, &query, &snap)) return r;
        struct Lease {
            MmsSceneApiV1& api; MmsHandle handle;
            ~Lease() { api.release(api.context, handle); }
        } lease{api, snap.handle};
        MmsSpan objects{};
        if (auto r = api.objects(api.context, snap.handle, &objects)) return r;
        if (objects.stride != sizeof(MmsObjectV1) || (objects.count && !objects.data) ||
            (!discover && objects.count != wanted)) return MMS_E_FAILED;
        const auto* rows = static_cast<const MmsObjectV1*>(objects.data);
        for (size_t i = 0; i < objects.count; ++i) {
            const auto& row = rows[i];
            const auto index = first + i;
            if (!discover) {
                const auto& stamps = baseline[index];
                if (row.kind != MMS_OBJECT_MODEL || !Same(refs[index], row.object) ||
                    (stamps.meshRevision && (stamps.meshRevision != row.meshRevision ||
                     stamps.structureRevision != row.structureRevision || stamps.poseRevision != row.poseRevision ||
                     stamps.materialRevision != row.materialRevision))) return MMS_E_STALE;
            }
            if (discover || filtered) {
                if (row.kind != MMS_OBJECT_MODEL) continue;
                MmsSpan order{};
                if (auto r = api.readChannel(api.context, snap.handle, row.object, MMS_CHANNEL_DRAW_ORDER, &order)) return r;
                if (order.count != 1 || order.stride != sizeof(MmsDrawOrderV1) || !order.data) return MMS_E_FAILED;
                const auto slot = static_cast<const MmsDrawOrderV1*>(order.data)->slot;
                if (discover) {
                    if (count == 255) return MMS_E_FAILED;
                    refs[count] = row.object;
                    slots[count++] = slot;
                } else if (slot != slots[target]) return MMS_E_STALE;
            }
            if (mode == Capture::One) return ReadMesh(p, snap.handle, row.object);
        }
        return MMS_OK;
    };
    if (auto r = capture(Capture::Discover)) return r;
    if (count < 2) return MMS_E_NOT_READY;
    if (slotPlusOne) {
        while (target < count && slots[target] != static_cast<uint32_t>(slotPlusOne - 1)) ++target;
        if (target == count) return MMS_E_NOT_FOUND;
    }
    if (auto r = capture(Capture::All)) return r;
    auto probe = [&](bool first) -> MmsResult {
        for (unsigned i = 0; i < count; ++i) {
            MmsSceneRevisionsV1 value{Header<MmsSceneRevisionsV1>()};
            if (auto r = api.queryRevisions(api.context, refs[i], MMS_OBJECT_MODEL, slots[i], &value)) return r;
            if ((value.observedChannels & channels) != channels || (value.dirtyChannels & channels)) return MMS_E_STALE;
            if (first) baseline[i] = value;
            else if (std::memcmp(&baseline[i], &value, sizeof(value))) return MMS_E_STALE;
        }
        return MMS_OK;
    };
    if (auto r = probe(true)) return r;
    if (slotPlusOne) {
        if (auto r = capture(Capture::One)) return r;
        if (auto r = capture(Capture::Order)) return r;
    }
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    constexpr unsigned repeats = 10000;
    for (unsigned cycle = 0; cycle < 5; ++cycle) {
        LARGE_INTEGER a{}, b{}, c{};
        QueryPerformanceCounter(&a);
        if (auto r = capture(Capture::All)) return r;
        QueryPerformanceCounter(&b);
        for (unsigned j = 0; j < repeats; ++j)
            if (auto r = probe(false)) return r;
        QueryPerformanceCounter(&c);
        char line[192]{};
        const int n = std::snprintf(line, sizeof(line), "BIND_PROBE models=%u repeats=%u capture_us=%.3f probe_us=%.6f",
            count, repeats, (b.QuadPart - a.QuadPart) * 1e6 / frequency.QuadPart,
            (c.QuadPart - b.QuadPart) * 1e6 / frequency.QuadPart / repeats);
        if (n <= 0 || n >= int(sizeof(line))) return MMS_E_FAILED;
        p.host.log(p.host.context, 1, {line, static_cast<uint64_t>(n)});
        if (!slotPlusOne) continue;
        constexpr unsigned orderRepeats = 20;
        QueryPerformanceCounter(&a);
        if (auto r = capture(Capture::One)) return r;
        QueryPerformanceCounter(&b);
        for (unsigned j = 0; j < orderRepeats; ++j)
            if (auto r = capture(Capture::Order)) return r;
        QueryPerformanceCounter(&c);
        if (auto r = probe(false)) return r;
        const int m = std::snprintf(line, sizeof(line),
            "BIND_FILTER slot=%u order_repeats=%u filtered_us=%.3f order_us=%.6f",
            slots[target], orderRepeats, (b.QuadPart - a.QuadPart) * 1e6 / frequency.QuadPart,
            (c.QuadPart - b.QuadPart) * 1e6 / frequency.QuadPart / orderRepeats);
        if (m <= 0 || m >= int(sizeof(line))) return MMS_E_FAILED;
        p.host.log(p.host.context, 1, {line, static_cast<uint64_t>(m)});
    }
    return MMS_OK;
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM action, LPARAM data) {
    if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA,
        reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(data)->lpCreateParams));
    if (message != Inspect) return DefWindowProcW(window, message, action, data);
    auto& p = *reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    try {
        if (action == 26) return MeasureBindProbes(p, data);
        if (action == 25) {
            struct { MmsSceneApiV1 api{}; uint64_t guard = 431; } table;
            const auto result = p.host.queryService(p.host.context, {"mms.scene", 9}, 1, 0, sizeof(table.api), &table.api);
            if (result != MMS_OK) return result;
            const auto& scene = table.api;
            if (table.guard != 431 || scene.h.size != sizeof(scene) || scene.h.major != 1 || scene.h.minor != 0 ||
                !scene.readEditorFlags || !scene.acquireTextureImage || !scene.acquire ||
                !scene.describeLiveObjects || !scene.readLiveObjects || !scene.readAccessoryAttachment)
                return p.Fail("invalid mms.scene 1.0 table");
            MmsSceneEditorFlagsV1 flags{};
            flags.h = Header<MmsSceneEditorFlagsV1>();
            if (const auto status = scene.readEditorFlags(scene.context, &flags)) return status;
            constexpr uint64_t expected = MMS_SCENE_EDITOR_GROUND_SHADOW | MMS_SCENE_EDITOR_CHARACTER_TRANSPARENCY |
                MMS_SCENE_EDITOR_CAMERA_LIGHT_TRACKING | MMS_SCENE_EDITOR_PLAY_FROM_CURRENT_FRAME |
                MMS_SCENE_EDITOR_GROUND_SHADOW_TRANSPARENCY | MMS_SCENE_EDITOR_SELF_SHADOW |
                MMS_SCENE_EDITOR_BLACK_BACKGROUND | MMS_SCENE_EDITOR_CHARACTER_HIDDEN |
                MMS_SCENE_EDITOR_WAV_ON_FRAME_MOVE | MMS_SCENE_EDITOR_FLOOR_VISIBLE | MMS_SCENE_EDITOR_WIREFRAME;
            if ((flags.known & expected) != expected || (flags.enabled & ~flags.known) != 0)
                return p.Fail("editor flags capability mask mismatch");
            return static_cast<LRESULT>(flags.enabled & expected);
        }
        if (action == 26) return QueueRemovalByPath(p);
        if (action == 1 || action == 10 || action == 11) return Queue(p, action == 10, action == 11);
        if (action == 2) {
            if (p.pending) return MMS_E_NOT_READY;
            if (p.result != MMS_OK) {
                char messageText[80];
                std::snprintf(messageText, sizeof(messageText), "scene edit failed: %d", p.result);
                return p.Fail(messageText);
            }
            return MMS_OK;
        }
        if (action == 9) return Same(p.removed, p.b) ? MMS_OK : MMS_E_NOT_READY;
        if (action == 12) return DropSource(reinterpret_cast<HWND>(data));
        if (action == 13 || action == 16) return InspectMaterials(p, action == 16);
        if (action >= 17 && action <= 19) return InspectTexture(p, unsigned(action), uint64_t(data));
        if (action == 20) return p.opened >= static_cast<unsigned>(data) ? MMS_OK : MMS_E_NOT_READY;
        if (action == 21) return p.sceneImageVersion;
        if (action == 22) return InspectTextureImage(p, unsigned(data));
        if (action == 23) return VerifyOriginalImage(p, data != 0);
        if (action == 24) {
            if (!p.beforeReload) return MMS_E_NOT_READY;
            MmsHandle unchanged = 31;
            const auto result = p.sceneImages.acquireTextureImage(p.sceneImages.context, p.beforeReload,
                p.beforeReloadObject, p.beforeReloadTexture, &unchanged);
            p.scene.release(p.scene.context, p.beforeReload);
            p.beforeReload = 0;
            return result == MMS_E_STALE && unchanged == 31 ? MMS_OK : p.Fail("same-project stale texture cache was accepted");
        }
        if (action == 14 || action == 15) return CheckMmeRows(p, reinterpret_cast<HWND>(data), action == 14);
        if (action >= 3 && action <= 8) return InspectScene(p, unsigned(action));
        return MMS_E_ARGUMENT;
    } catch (...) { return p.Fail("model import probe threw an exception"); }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe{*host};
    return *out ? MMS_OK : MMS_E_MEMORY;
}
MmsResult MMS_CALL Start(void* user) {
    auto& p = *static_cast<Probe*>(user);
    const auto query = [&](const char* id, unsigned minor, unsigned size, void* out) {
        return p.host.queryService(p.host.context, {id, std::strlen(id)}, 1, minor, size, out);
    };
    struct Table { MmsSceneEditApiV1 api{}; uint64_t canary = 431; } table;
    if (query("mms.scene", 0, sizeof(p.scene), &p.scene) != MMS_OK ||
        p.scene.h.size != sizeof(p.scene) || p.scene.h.major != 1 || p.scene.h.minor != 0 ||
        !p.scene.describeLiveObjects || !p.scene.readLiveObjects || !p.scene.readAccessoryAttachment || !p.scene.queryRevisions ||
        query(MMS_SCENE_EDIT_SERVICE, 0, sizeof(table.api), &table.api) != MMS_OK || table.canary != 431 ||
        table.api.h.major != 1 || table.api.h.minor != 0 || table.api.h.size != sizeof(table.api) ||
        !table.api.importModel || !table.api.removeModel || !table.api.importAccessory || !table.api.removeAccessory ||
        !table.api.setAccessoryAttachment)
        return p.Fail("scene edit table negotiation failed");
    const auto rejectedEdit = [&](unsigned minor, unsigned bytes, MmsResult expected) {
        Table unchanged;
        unchanged.api.h = {31, 7, 9};
        unsigned char original[sizeof(unchanged)];
        std::memcpy(original, &unchanged, sizeof(unchanged));
        return query(MMS_SCENE_EDIT_SERVICE, minor, bytes, &unchanged.api) == expected && unchanged.canary == 431 &&
            std::memcmp(original, &unchanged, sizeof(unchanged)) == 0;
    };
    if (!rejectedEdit(0, 24, MMS_E_ARGUMENT) || !rejectedEdit(0, 48, MMS_E_ARGUMENT) ||
        !rejectedEdit(0, 56, MMS_E_ARGUMENT) || !rejectedEdit(0, 64, MMS_E_ARGUMENT) ||
        !rejectedEdit(0, sizeof(MmsSceneEditApiV1) - 1, MMS_E_ARGUMENT))
        return p.Fail("scene edit prefix table query did not preserve output");
    for (unsigned minor = 1; minor <= 4; ++minor)
        if (!rejectedEdit(minor, sizeof(MmsSceneEditApiV1), MMS_E_VERSION))
            return p.Fail("scene edit nonzero minor query did not preserve output");
    p.edit = table.api;
    if (GetEnvironmentVariableW(L"MMS_TEST_TEXTURE_IMAGES", nullptr, 0)) {
        struct ImageSceneTable { MmsSceneApiV1 api{}; uint64_t canary = 431; } extended;
        p.sceneImageVersion = query("mms.scene", 0, sizeof(extended.api), &extended.api);
        if (p.sceneImageVersion != MMS_OK || p.scene.h.size != sizeof(p.scene) ||
            p.scene.h.major != 1 || p.scene.h.minor != 0 ||
            extended.api.h.size != sizeof(extended.api) || extended.api.h.major != 1 || extended.api.h.minor != 0 ||
            !extended.api.acquireTextureImage || !extended.api.readEditorFlags ||
            !extended.api.describeLiveObjects || !extended.api.readLiveObjects || !extended.api.readAccessoryAttachment ||
            extended.canary != 431 || query("mms.render.image", 0, sizeof(p.images), &p.images) != MMS_OK)
            return p.Fail("scene texture image service negotiation failed");
        const auto rejected = [&](unsigned minor, unsigned bytes, MmsResult expected) {
            ImageSceneTable unchanged;
            unchanged.api.h = {31, 7, 9};
            unsigned char original[sizeof(unchanged)];
            std::memcpy(original, &unchanged, sizeof(unchanged));
            return query("mms.scene", minor, bytes, &unchanged.api) == expected && unchanged.canary == 431 &&
                std::memcmp(original, &unchanged, sizeof(unchanged)) == 0;
        };
        if (!rejected(0, 64, MMS_E_ARGUMENT) || !rejected(0, 104, MMS_E_ARGUMENT) ||
            !rejected(0, sizeof(MmsSceneApiV1) - 1, MMS_E_ARGUMENT))
            return p.Fail("scene prefix table query did not preserve output");
        for (unsigned minor = 1; minor <= 3; ++minor)
            if (!rejected(minor, sizeof(MmsSceneApiV1), MMS_E_VERSION))
                return p.Fail("scene nonzero minor query did not preserve output");
        p.sceneImages = extended.api;
    }
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&WindowProc), &p.module)) return MMS_E_FAILED;
    WNDCLASSW klass{};
    klass.hInstance = p.module;
    klass.lpfnWndProc = WindowProc;
    klass.lpszClassName = WindowClass;
    if (!RegisterClassW(&klass)) return MMS_E_FAILED;
    p.window = CreateWindowExW(0, WindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, p.module, &p);
    if (p.window) return MMS_OK;
    UnregisterClassW(WindowClass, p.module);
    return MMS_E_FAILED;
}
void MMS_CALL Event(void* user, const MmsEventV1* event) {
    auto& p = *static_cast<Probe*>(user);
    if (event->kind == MMS_EVENT_PROJECT_OPENED) ++p.opened;
    if (event->kind == MMS_EVENT_OBJECT_REMOVED) p.removed = event->object;
}
MmsResult MMS_CALL Stop(void* user) {
    auto& p = *static_cast<Probe*>(user);
    if (p.frozen) p.scene.release(p.scene.context, p.frozen);
    if (p.textureSnapshot.handle) p.scene.release(p.scene.context, p.textureSnapshot.handle);
    if (p.beforeReload) p.scene.release(p.scene.context, p.beforeReload);
    if (p.originalImage) p.images.release(p.images.context, p.originalImage);
    if (p.originalMapping.mapping) p.images.unmap(p.images.context, p.originalMapping.mapping);
    if (p.window) { DestroyWindow(p.window); UnregisterClassW(WindowClass, p.module); }
    return MMS_OK;
}
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, [](void* user) { delete static_cast<Probe*>(user); }};
    return MMS_OK;
}
