#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mms/evaluation.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <new>
#include <thread>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
constexpr wchar_t WindowClass[] = L"MMSSignedSceneProbe";
constexpr UINT Inspect = WM_APP + 0x66;
constexpr MmsString Service{"mms.scene.evaluate", 18};
constexpr MmsTime Zero{0, 1}, Fraction{-13, 60}, Hidden{-4, 15}, Visible{-2, 15};
constexpr MmsTime JustBeforeVisible{-((int64_t(2) << 58) + 1), uint64_t(15) << 58};
constexpr MmsHandle Canary = 0x12345678;
constexpr double RotationY = .7071067811865475244;
constexpr std::array<double, 3> Eye{2, -3, -17}, Angles{.25, -.5, .375};

struct Lease {
    explicit Lease(const MmsEvaluationApiV1_4& table) : api(table) {}
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    ~Lease() { Close(); }
    MmsResult Close() {
        if (!handle) return MMS_OK;
        const auto result = api.release(api.context, handle);
        if (result == MMS_OK) handle = 0;
        return result;
    }
    const MmsEvaluationApiV1_4& api;
    MmsHandle handle = 0;
};

struct Probe {
    explicit Probe(const MmsHostV1* host) : host(host), retainedSource(scene), retainedFrame(scene), retainedCamera(scene) {}
    const MmsHostV1* host;
    MmsEvaluationApiV1_4 scene{};
    MmsEvaluationApiV1_7 mesh{};
    MmsEvaluationApiV1_10 boneEdit{};
    MmsEvaluationApiV1_12 morphEdit{};
    MmsEvaluationApiV1_14 cameraEdit{};
    MmsEvaluationApiV1_16 cameraSampling{};
    MmsEvaluationApiV1_19 transform{};
    MmsEvaluationApiV1_20 signedScene{};
    Lease retainedSource, retainedFrame, retainedCamera;
    MmsCameraTransformV1 retainedTransform{};
    MmsEvaluationMeshVertexV1 retainedVertex{};
    MmsEvaluationMaterialV1 retainedMaterial{};
    MmsObjectRef parent{};
    MmsId bone{};
    uint32_t projectOpens = 0;
    HMODULE module = nullptr;
    HWND window = nullptr;

    void* Context() const { return scene.context; }
    void Log(const char* text) const { host->log(host->context, 1, {text, std::strlen(text)}); }
    MmsResult Fail(const char* text) const { Log(text); return MMS_E_FAILED; }
    MmsResult Report(const char* operation, MmsResult result) const {
        if (result != MMS_OK) {
            char text[160];
            std::snprintf(text, sizeof(text), "signed scene %s returned %d", operation, int(result));
            Log(text);
        }
        return result;
    }
    MmsResult Capture(uint32_t kind, Lease& out) const {
        const MmsEvaluationSignedSceneQueryV1 query{Header<MmsEvaluationSignedSceneQueryV1>(), 0, kind, 0};
        return signedScene.createSignedSceneSource(Context(), &query, &out.handle);
    }
    MmsResult Evaluate(const Lease& source, MmsTime time, Lease& out) const {
        const MmsEvaluationFrameQueryV1 query{Header<MmsEvaluationFrameQueryV1>(), source.handle, time, 0, 0, 0, 0};
        return signedScene.evaluateSignedFrame(Context(), &query, &out.handle);
    }
    MmsResult Camera(Lease& out) const {
        const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
        return cameraSampling.createCameraSamplingSource(Context(), &query, &out.handle);
    }
    MmsResult Transform(const Lease& camera, const Lease& frame, MmsTime time, MmsCameraTransformV1& out) const {
        return transform.sampleCameraTransform(Context(), camera.handle, frame.handle, time, &out);
    }
};

bool Equal(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
bool Near(double a, double b, double tolerance = 2e-5) { return std::abs(a - b) <= tolerance; }

MmsResult SeedBone(Probe& p) {
    Lease source{p.scene};
    const auto& api = p.boneEdit.base.base;
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), {}, 0, 0, 0};
    if (const auto result = api.createBoneMotionSource(p.Context(), &query, &source.handle); result != MMS_OK) return result;
    MmsBoneMotionInfoV1 info{};
    MmsBoneMotionTrackV1 track{};
    MmsBoneMotionKeyV1 key{};
    if (api.describeBoneMotion(p.Context(), source.handle, &info) != MMS_OK || info.trackCount != 2 ||
        !(info.flags & MMS_MOTION_ACTIVE_MODEL) ||
        api.boneMotionTrackAt(p.Context(), source.handle, 1, &track) != MMS_OK || track.keyCount != 1 ||
        api.readBoneMotionKeys(p.Context(), source.handle, track.firstKey, 1, &key) != MMS_OK || key.frame)
        return p.Fail("signed scene could not locate both real PMX bone tracks");
    p.parent = info.object;
    p.bone = track.bone;
    key.frame = -8;
    key.flags = MMS_MOTION_KEY_NATIVE_CONTROLS | MMS_MOTION_KEY_PHYSICS_KNOWN;
    key.position[0] = 4;
    key.position[1] = -2;
    key.position[2] = 6;
    key.rotation[0] = key.rotation[2] = 0;
    key.rotation[1] = key.rotation[3] = RotationY;
    key.scale[0] = 2;
    key.scale[4] = 3;
    key.scale[8] = .5;
    constexpr uint8_t linear[]{20, 20, 107, 107};
    for (unsigned point = 0; point < 4; ++point)
        std::fill_n(key.interpolation + 4 * point, 4, linear[point]);
    std::copy_n(linear, 4, key.scaleInterpolation);
    auto next = key;
    next.frame = -4;
    next.position[0] = 8;
    const MmsBoneMotionKeyV1 keys[]{key, next};
    const MmsBoneMotionTrackEditV1 row{track.bone, {keys, std::size(keys), sizeof(key), 1}};
    const MmsBoneMotionReplaceV1 request{Header<MmsBoneMotionReplaceV1>(), -8, -4, {&row, 1, sizeof(row), 1}};
    const auto result = p.boneEdit.replaceSignedBoneMotionRange(p.Context(), source.handle, &request);
    if (result == MMS_OK) p.Log("signed scene seeded translating rotating scaled negative bone keys via 1.10");
    return result;
}

MmsResult SeedMorphs(Probe& p) {
    Lease source{p.scene};
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), {}, 0, 0, 0};
    const auto& api = p.morphEdit.base;
    if (const auto result = api.createMorphMotionSource(p.Context(), &query, &source.handle); result != MMS_OK) return result;
    MmsMorphMotionInfoV1 info{};
    if (const auto result = api.describeMorphMotion(p.Context(), source.handle, &info); result != MMS_OK) return result;
    std::array<MmsMorphMotionTrackEditV1, 3> tracks{};
    if (info.trackCount != tracks.size() || !(info.flags & MMS_MOTION_ACTIVE_MODEL) || !Equal(info.object.id, p.parent.id))
        return p.Fail("signed scene expected vertex, material and bone morph tracks in the editing model");
    const MmsMorphMotionKeyV1 keys[]{
        {Header<MmsMorphMotionKeyV1>(), -8, 0, .5f, 0},
        {Header<MmsMorphMotionKeyV1>(), -4, 0, 1.f, 0},
    };
    for (uint32_t i = 0; i < tracks.size(); ++i) {
        MmsMorphMotionTrackV1 track{};
        if (const auto result = api.morphMotionTrackAt(p.Context(), source.handle, i, &track); result != MMS_OK) return result;
        tracks[i] = {track.morph, {keys, std::size(keys), sizeof(keys[0]), 1}};
    }
    const MmsMorphMotionReplaceV1 request{Header<MmsMorphMotionReplaceV1>(), -8, -4,
        {tracks.data(), tracks.size(), sizeof(tracks[0]), 1}};
    const auto result = p.morphEdit.replaceSignedMorphMotionRange(p.Context(), source.handle, &request);
    if (result == MMS_OK) p.Log("signed scene seeded negative bone vertex and material morph keys via 1.12");
    return result;
}

MmsResult SeedCamera(Probe& p) {
    Lease source{p.scene};
    const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
    if (const auto result = p.cameraEdit.base.createCameraMotionSource(p.Context(), &query, &source.handle);
        result != MMS_OK) return result;
    MmsCameraMotionInfoV1 info{};
    if (p.cameraEdit.base.describeCameraMotion(p.Context(), source.handle, &info) != MMS_OK ||
        !(info.flags & MMS_CAMERA_MOTION_ACTIVE_CAMERA) || !p.parent.generation)
        return p.Fail("signed scene expected camera editing mode after selecting its ordinary combo row");
    MmsCameraMotionKeyV1 key{};
    key.h = Header<MmsCameraMotionKeyV1>();
    key.frame = -8;
    std::copy(Eye.begin(), Eye.end(), key.position);
    std::copy(Angles.begin(), Angles.end(), key.rotation);
    key.distance = -31;
    key.fovDegrees = 48;
    key.parentModel = p.parent;
    key.parentBone = p.bone;
    key.parentKind = MMS_CAMERA_MOTION_PARENT_BONE;
    auto next = key;
    next.frame = -4;
    const MmsCameraMotionKeyV1 keys[]{key, next};
    const MmsCameraMotionReplaceV1 request{Header<MmsCameraMotionReplaceV1>(), -8, -4,
        {keys, std::size(keys), sizeof(keys[0]), 1}};
    const auto result = p.cameraEdit.replaceSignedCameraMotionRange(p.Context(), source.handle, &request);
    if (result == MMS_OK) p.Log("signed scene seeded a negative camera parent using real BIND identities via 1.14");
    return result;
}

MmsResult CheckVisibility(Probe& p, const Lease& source, MmsTime time, uint32_t expected) {
    Lease frame{p.scene};
    if (const auto result = p.Evaluate(source, time, frame); result != MMS_OK) return result;
    MmsEvaluationSceneModelV1 model{};
    if (p.scene.frameModelAt(p.Context(), frame.handle, 0, &model) != MMS_OK ||
        !(model.flags & MMS_EVALUATION_SCENE_VISIBILITY_VALID) || model.visibility != expected)
        return p.Fail("signed scene visibility stepped at the wrong negative time");
    return MMS_OK;
}

MmsResult CheckChannels(Probe& p, const Lease& frame, const Lease& zero,
    MmsEvaluationMeshVertexV1* vertex, MmsEvaluationMaterialV1* material) {
    MmsEvaluationScenePoseV1 root{}, parent{}, zeroRoot{}, zeroParent{};
    const auto readPose = [&](const Lease& handle, uint32_t index, MmsEvaluationScenePoseV1& out) {
        return p.scene.readBonePose(p.Context(), handle.handle, 0, index, &out) == MMS_OK;
    };
    if (!readPose(frame, 0, root) || !readPose(frame, 1, parent) ||
        !readPose(zero, 0, zeroRoot) || !readPose(zero, 1, zeroParent) || !Equal(parent.bone, p.bone) ||
        !Near(root.jointPosition[1] - zeroRoot.jointPosition[1], 2.75) ||
        !Near(parent.jointPosition[0], 6.5) || !Near(parent.jointPosition[1], -2) ||
        !Near(parent.jointPosition[2], 6) || !Near(zeroParent.jointPosition[0], 1) ||
        !Near(parent.scaled[5], 3) || !Near(parent.rigid[5], 1) || std::abs(parent.rigid[2]) < .99)
        return p.Fail("signed scene fractional native bone, scale or bone morph differed from its zero-based oracle");
    if (vertex) {
        MmsEvaluationMeshVertexV1 base{};
        if (p.mesh.readMeshVertices(p.Context(), frame.handle, 0, 0, 1, vertex) != MMS_OK ||
            p.mesh.readMeshVertices(p.Context(), zero.handle, 0, 0, 1, &base) != MMS_OK ||
            !Near(vertex->position[0] - base.position[0], 2.75) ||
            !Near(vertex->position[1] - base.position[1], 2.75))
            return p.Fail("signed scene vertex did not receive the signed vertex and skeletal morphs together");
    }
    if (material) {
        MmsEvaluationMaterialV1 base{};
        if (p.mesh.readFrameMaterials(p.Context(), frame.handle, 0, 0, 1, material) != MMS_OK ||
            p.mesh.readFrameMaterials(p.Context(), zero.handle, 0, 0, 1, &base) != MMS_OK ||
            material->flags != MMS_EVALUATION_MATERIAL_FORMAT_PMX || !Equal(material->material, base.material) ||
            !Near(material->diffuseMirrorAndAlpha[0] - base.diffuseMirrorAndAlpha[0], .275) ||
            !Near(material->diffuseMirrorAndAlpha[1] - base.diffuseMirrorAndAlpha[1], .1375) ||
            !Near(material->diffuseMirrorAndAlpha[3] - base.diffuseMirrorAndAlpha[3], -.275))
            return p.Fail("signed scene material did not receive its negative morph weight");
    }
    return MMS_OK;
}

MmsResult CheckTransform(Probe& p, const Lease& camera, const Lease& frame, MmsCameraTransformV1& out) {
    if (const auto result = p.Transform(camera, frame, Fraction, out); result != MMS_OK) return result;
    if (out.h.size != sizeof(out) || out.h.major != 1 || out.h.minor ||
        out.local.parentKind != MMS_CAMERA_MOTION_PARENT_BONE ||
        !Equal(out.local.parentModel.id, p.parent.id) || !Equal(out.local.parentBone, p.bone) ||
        !std::equal(Eye.begin(), Eye.end(), out.local.position) || out.local.fovDegrees != 48)
        return p.Fail("signed scene returned the wrong negative camera binding");
    constexpr double joint[]{6.5, -2, 6};
    for (unsigned column = 0; column < 3; ++column) {
        double transformed = out.worldToView[12 + column], eye = transformed;
        for (unsigned axis = 0; axis < 3; ++axis) {
            transformed += joint[axis] * out.worldToView[axis * 4 + column];
            eye += out.viewToWorld[12 + axis] * out.worldToView[axis * 4 + column];
        }
        if (!Near(transformed, -Eye[column]) || !Near(eye, 0))
            return p.Fail("signed scene world transform did not pivot on the sampled joint or invert its eye position");
    }
    return MMS_OK;
}

MmsResult CheckGates(Probe& p, const Lease& signedSource) {
    Lease legacySource{p.scene};
    const MmsEvaluationSceneQueryV1 legacyQuery{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
    if (const auto result = p.scene.createSceneSource(p.Context(), &legacyQuery, &legacySource.handle); result != MMS_OK)
        return result;
    MmsEvaluationFrameQueryV1 frame{Header<MmsEvaluationFrameQueryV1>(), signedSource.handle, Fraction, 0, 0, 0, 0};
    MmsHandle unchanged = Canary;
    if (p.scene.evaluateFrame(p.Context(), &frame, &unchanged) != MMS_E_ARGUMENT || unchanged != Canary)
        return p.Fail("signed scene inherited evaluateFrame accepted negative input or wrote its failure output");
    frame.source = legacySource.handle;
    if (p.signedScene.evaluateSignedFrame(p.Context(), &frame, &unchanged) != MMS_E_UNSUPPORTED || unchanged != Canary)
        return p.Fail("signed scene evaluated an unsigned capture with negative input");
    frame.source = signedSource.handle;
    frame.maxRetainedBytes = 1;
    if (p.signedScene.evaluateSignedFrame(p.Context(), &frame, &unchanged) != MMS_E_MEMORY || unchanged != Canary)
        return p.Fail("signed scene exceeded the frame budget or modified its rejection output");
    const MmsEvaluationSignedSceneQueryV1 query{Header<MmsEvaluationSignedSceneQueryV1>(), 1,
        MMS_EVALUATION_SIGNED_SCENE_SKELETON, 0};
    if (p.signedScene.createSignedSceneSource(p.Context(), &query, &unchanged) != MMS_E_MEMORY || unchanged != Canary)
        return p.Fail("signed scene exceeded the source budget or modified its rejection output");
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = p.signedScene.createSignedSceneSource(p.Context(), &query, &unchanged); });
    worker.join();
    if (workerResult != MMS_E_THREAD || unchanged != Canary)
        return p.Fail("signed scene worker could enter the live capture task");
    p.Log("signed scene 1.20 preserved inherited negative rejection and enforced signed handles thread and budgets");
    return MMS_OK;
}

MmsResult InspectSeeded(Probe& p) {
    if (auto result = p.Camera(p.retainedCamera); result != MMS_OK) return result;
    for (uint32_t kind = MMS_EVALUATION_SIGNED_SCENE_SKELETON; kind <= MMS_EVALUATION_SIGNED_SCENE_REFERENCES; ++kind) {
        Lease temporarySource{p.scene}, temporaryFrame{p.scene}, zero{p.scene};
        auto& source = kind == MMS_EVALUATION_SIGNED_SCENE_REFERENCES ? p.retainedSource : temporarySource;
        auto& frame = kind == MMS_EVALUATION_SIGNED_SCENE_REFERENCES ? p.retainedFrame : temporaryFrame;
        if (auto result = p.Capture(kind, source); result != MMS_OK) return p.Report("capture kind", result);
        if (auto result = p.Evaluate(source, Fraction, frame); result != MMS_OK) return p.Report("evaluate kind", result);
        if (auto result = p.Evaluate(source, Zero, zero); result != MMS_OK) return p.Report("evaluate zero", result);
        MmsEvaluationMeshVertexV1 vertex{};
        MmsEvaluationMaterialV1 material{};
        if (auto result = CheckChannels(p, frame, zero, kind >= MMS_EVALUATION_SIGNED_SCENE_MESH ? &vertex : nullptr,
                kind >= MMS_EVALUATION_SIGNED_SCENE_MATERIALS ? &material : nullptr); result != MMS_OK) return result;
        if (kind == MMS_EVALUATION_SIGNED_SCENE_REFERENCES) {
            MmsEvaluationMaterialReferencesV1 refs{};
            if (p.mesh.readMaterialReferences(p.Context(), source.handle, 0, 0, &refs) != MMS_OK ||
                !Equal(refs.material, material.material))
                return p.Fail("signed scene reference identity disagrees with the evaluated material");
            p.retainedVertex = vertex;
            p.retainedMaterial = material;
        }
    }
    p.Log("signed scene 1.20 evaluated all four source kinds and matched fractional bone, vertex and material morphs");
    for (const auto time : {Hidden, Fraction, JustBeforeVisible})
        if (auto result = CheckVisibility(p, p.retainedSource, time, 0); result != MMS_OK) return result;
    if (auto result = CheckVisibility(p, p.retainedSource, Visible, 1); result != MMS_OK) return result;
    if (auto result = CheckVisibility(p, p.retainedSource, Zero, 1); result != MMS_OK) return result;
    p.Log("signed scene 1.20 resolved UI-registered visibility and its exact negative step boundary");
    if (auto result = CheckGates(p, p.retainedSource); result != MMS_OK) return result;
    if (auto result = CheckTransform(p, p.retainedCamera, p.retainedFrame, p.retainedTransform); result != MMS_OK) return result;

    MmsResult workerResult = MMS_E_FAILED;
    MmsCameraTransformV1 workerTransform{};
    MmsEvaluationFrameInfoV1 workerInfo{};
    std::thread worker([&] {
        const MmsTime equivalent{-26, 120};
        Lease frame{p.scene};
        workerResult = p.Evaluate(p.retainedSource, equivalent, frame);
        if (workerResult == MMS_OK)
            workerResult = p.scene.describeFrame(p.Context(), frame.handle, &workerInfo);
        if (workerResult == MMS_OK)
            workerResult = p.Transform(p.retainedCamera, frame, Fraction, workerTransform);
    });
    worker.join();
    if (workerResult != MMS_OK || workerInfo.time.numerator != Fraction.numerator ||
        workerInfo.time.denominator != Fraction.denominator ||
        std::memcmp(&workerTransform, &p.retainedTransform, sizeof(workerTransform)))
        return p.Fail("signed scene worker did not round-trip normalized negative time and camera world data");
    p.Log("signed scene 1.20 resolved a bound negative camera on UI and worker using same-time frozen deformation");
    return MMS_OK;
}

MmsResult InspectReload(Probe& p) {
    if (p.projectOpens != 1) return MMS_E_NOT_READY;
    Lease source{p.scene}, frame{p.scene}, zero{p.scene}, camera{p.scene}, replayedOldFrame{p.scene};
    if (auto result = p.Capture(MMS_EVALUATION_SIGNED_SCENE_REFERENCES, source); result != MMS_OK) return result;
    if (auto result = p.Evaluate(source, Fraction, frame); result != MMS_OK) return result;
    if (auto result = p.Evaluate(source, Zero, zero); result != MMS_OK) return result;
    if (auto result = p.Evaluate(p.retainedSource, Fraction, replayedOldFrame); result != MMS_OK) return result;
    if (auto result = p.Camera(camera); result != MMS_OK) return result;
    MmsEvaluationMeshVertexV1 vertex{};
    MmsEvaluationMaterialV1 material{};
    if (auto result = CheckChannels(p, frame, zero, &vertex, &material); result != MMS_OK) return result;
    if (std::memcmp(&vertex, &p.retainedVertex, sizeof(vertex)) ||
        std::memcmp(&material, &p.retainedMaterial, sizeof(material)))
        return p.Fail("signed scene PMM reopen changed evaluated geometry or materials");
    MmsCameraTransformV1 fresh{}, old{};
    if (auto result = CheckTransform(p, camera, frame, fresh); result != MMS_OK) return result;
    if (p.Transform(p.retainedCamera, replayedOldFrame, Fraction, old) != MMS_OK ||
        std::memcmp(&old, &p.retainedTransform, sizeof(old)) ||
        fresh.local.parentModel.generation == old.local.parentModel.generation)
        return p.Fail("signed scene live reopen altered retained results or did not advance the model lifetime");
    for (size_t i = 0; i < 16; ++i)
        if (!Near(fresh.worldToView[i], old.worldToView[i]) || !Near(fresh.viewToWorld[i], old.viewToWorld[i]))
            return p.Fail("signed scene reopened camera pose changed after saving");
    if (p.Transform(camera, replayedOldFrame, Fraction, old) != MMS_E_STALE ||
        p.Transform(p.retainedCamera, frame, Fraction, old) != MMS_E_STALE ||
        std::memcmp(&old, &p.retainedTransform, sizeof(old)))
        return p.Fail("signed scene accepted mixed capture revisions or changed the stale output");
    if (auto result = CheckVisibility(p, source, JustBeforeVisible, 0); result != MMS_OK) return result;
    if (auto result = CheckVisibility(p, source, Visible, 1); result != MMS_OK) return result;
    p.Log("signed scene 1.20 verified ordinary PMM reopen and replayed the original source after scene replacement");
    return MMS_OK;
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM action, LPARAM data) {
    if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA,
        reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(data)->lpCreateParams));
    if (message != Inspect) return DefWindowProcW(window, message, action, data);
    auto& p = *reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    try {
        switch (action) {
        case 1: return p.Report("seed bone", SeedBone(p));
        case 2: return p.Report("seed morphs", SeedMorphs(p));
        case 3: return p.Report("seed camera", SeedCamera(p));
        case 4: return p.Report("verify negative scenes", InspectSeeded(p));
        case 5: return p.Report("verify reopened project", InspectReload(p));
        default: return MMS_E_ARGUMENT;
        }
    } catch (...) { return p.Fail("signed scene probe threw an exception"); }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe(host);
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* state) {
    auto& p = *static_cast<Probe*>(state);
    static_assert(offsetof(MmsEvaluationApiV1_20, createSignedSceneSource) == sizeof(MmsEvaluationApiV1_19));
    static_assert(sizeof(MmsEvaluationApiV1_20) == 536 && sizeof(MmsEvaluationSignedSceneQueryV1) == 24);
    const auto query = [&](uint32_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, Service, 1, minor, bytes, out);
    };
    struct Previous { MmsEvaluationApiV1_19 api{}; uint64_t canary = Canary; } previous;
    if (query(19, sizeof(previous), &previous) != MMS_OK || previous.canary != Canary ||
        !previous.api.sampleCameraTransform ||
        query(20, sizeof(previous.api), &previous) != MMS_E_ARGUMENT || previous.canary != Canary ||
        query(4, sizeof(p.scene), &p.scene) != MMS_OK || query(7, sizeof(p.mesh), &p.mesh) != MMS_OK ||
        query(10, sizeof(p.boneEdit), &p.boneEdit) != MMS_OK || query(12, sizeof(p.morphEdit), &p.morphEdit) != MMS_OK ||
        query(14, sizeof(p.cameraEdit), &p.cameraEdit) != MMS_OK ||
        query(16, sizeof(p.cameraSampling), &p.cameraSampling) != MMS_OK ||
        query(19, sizeof(p.transform), &p.transform) != MMS_OK ||
        query(20, sizeof(p.signedScene), &p.signedScene) != MMS_OK ||
        !p.signedScene.createSignedSceneSource || !p.signedScene.evaluateSignedFrame)
        return p.Fail("signed scene probe could not negotiate required service versions");

    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&WindowProc), &p.module)) return MMS_E_FAILED;
    WNDCLASSW klass{};
    klass.lpfnWndProc = WindowProc;
    klass.hInstance = p.module;
    klass.lpszClassName = WindowClass;
    if (!RegisterClassW(&klass)) return MMS_E_FAILED;
    p.window = CreateWindowExW(0, WindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, p.module, &p);
    if (!p.window) { UnregisterClassW(WindowClass, p.module); return MMS_E_FAILED; }
    return MMS_OK;
}

MmsResult MMS_CALL Stop(void* state) {
    auto& p = *static_cast<Probe*>(state);
    if (p.window) {
        DestroyWindow(p.window);
        UnregisterClassW(WindowClass, p.module);
        p.window = nullptr;
    }
    const auto camera = p.retainedCamera.Close(), frame = p.retainedFrame.Close(), source = p.retainedSource.Close();
    if (camera == MMS_OK && frame == MMS_OK && source == MMS_OK)
        p.Log("signed scene retained camera frame and source released on normal stop");
    return camera != MMS_OK ? camera : frame != MMS_OK ? frame : source;
}

void MMS_CALL Event(void* state, const MmsEventV1* event) {
    if (event->kind == MMS_EVENT_PROJECT_OPENED) ++static_cast<Probe*>(state)->projectOpens;
}
void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
