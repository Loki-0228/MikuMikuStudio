#include "legacy_scene_memory.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include <cstring>
#include <iostream>
#include <stdexcept>

using namespace mikumikustudio;
void Check(bool valid, const char* reason) { if (!valid) throw std::runtime_error(reason); }

static size_t RangeBytes(const MmsLegacyMemorySnapshotV1& info, const void* pointer) {
    const auto* ranges = reinterpret_cast<const MmsLegacyMemoryRangeV1*>(info.ranges);
    for (uint32_t i = 0; i < info.rangeCount; ++i)
        if (ranges[i].address == reinterpret_cast<uint64_t>(pointer)) return ranges[i].byteSize;
    return 0;
}

static void CheckDetachedWorkerView() {
    constexpr size_t capacity = 128;
    std::unique_ptr<plugins::LegacySceneMemory> detached;
    plugins::LegacySceneMemoryView worker;
    {
        auto live = std::make_unique<MMDAppState>();
        auto keys = std::make_unique<mdl::CameraKey[]>(capacity);
        auto object = std::make_unique<mdl::AccessoryRecord>();
        D3DMATERIAL9 material{};
        material.Diffuse.r = .75f;
        object->materialCount = 1; object->materials = &material;
        live->objectSlots[2] = object.get(); live->axisMeshObject = object.get();
        live->currentFrame = 14; live->cameraKeyTrack = keys.get();
        keys[0].distance = -45.f;
        keys[capacity - 1].distance = 90.f; // Unreachable source slot.
        plugins::LegacyMemoryCapacities caps;
        caps.camera = capacity;
        plugins::LegacySceneMemory frozen(*live, caps, 19, 23);
        detached = frozen.CloneDetached();
        const auto& info = detached->Descriptor();
        Check(info.sceneGeneration == 19 && info.sceneRevision == 23 && detached->Root().currentFrame == 14,
              "detached frame and revisions");
        Check(info.ranges != frozen.Descriptor().ranges && info.rootPointerAddress != frozen.Descriptor().rootPointerAddress &&
              *reinterpret_cast<MMDAppState* const*>(info.rootPointerAddress) == &detached->Root(),
              "detached descriptor points into the source snapshot");
        const auto* copy = static_cast<const mdl::AccessoryRecord*>(detached->Root().objectSlots[2]);
        const auto* original = static_cast<const mdl::AccessoryRecord*>(frozen.Root().objectSlots[2]);
        Check(copy && copy != original && detached->Root().axisMeshObject == copy &&
              RangeBytes(info, copy) == sizeof(*copy) && RangeBytes(info, copy->materials) == sizeof(material) &&
              copy->materials != original->materials, "detached alias or nested allocation still belongs to source");
        Check(RangeBytes(info, detached->Root().cameraKeyTrack) == sizeof(mdl::CameraKey) &&
              detached->Root().cameraKeyTrack != frozen.Root().cameraKeyTrack, "detached compact key baseline");
        worker.Refresh(frozen.CloneDetached());
        auto* root = static_cast<MMDAppState*>(worker.Root());
        auto* pool = static_cast<mdl::CameraKey*>(root->cameraKeyTrack);
        Check(RangeBytes(worker.Descriptor(), pool) == capacity * sizeof(*pool) &&
              pool[capacity - 1].distance == 0.f, "worker projection lost the complete zeroed key pool");
        SYSTEM_INFO system{}; GetSystemInfo(&system);
        const auto* ranges = reinterpret_cast<const MmsLegacyMemoryRangeV1*>(worker.Descriptor().ranges);
        size_t budget = frozen.Bytes();
        for (uint32_t i = 0; i < worker.Descriptor().rangeCount; ++i)
            budget += (ranges[i].byteSize + system.dwPageSize - 1) / system.dwPageSize * system.dwPageSize;
        Check(frozen.WorkerViewBytes() == budget, "worker estimate omitted page-rounded projection capacity");
        pool[0].distance = -12.f; pool[capacity - 1].distance = 10.f;
        Check(worker.HasChanges() && keys[0].distance == -45.f && keys[capacity - 1].distance == 90.f &&
              static_cast<const mdl::CameraKey*>(frozen.Root().cameraKeyTrack)[0].distance == -45.f,
              "worker writes changed the live pool or frozen baseline");
        worker.DiscardChanges();
        Check(!worker.HasChanges() && pool[0].distance == -45.f && pool[capacity - 1].distance == 0.f,
              "worker failed to restore its private baseline and spare slot");
        material.Diffuse.r = 0.f; keys[0].distance = 1.f; live->currentFrame = 0;
    }
    const auto* object = static_cast<const mdl::AccessoryRecord*>(detached->Root().objectSlots[2]);
    Check(object && detached->Root().axisMeshObject == object &&
          static_cast<const D3DMATERIAL9*>(object->materials)->Diffuse.r == .75f &&
          static_cast<const mdl::CameraKey*>(detached->Root().cameraKeyTrack)[0].distance == -45.f &&
          detached->Root().currentFrame == 14, "detached graph expired with its snapshot or live scene");
    auto* previousRoot = static_cast<MMDAppState*>(worker.Root());
    const auto* previousKeys = previousRoot->cameraKeyTrack;
    worker.Refresh(std::move(detached));
    Check(worker.Root() == previousRoot && previousRoot->cameraKeyTrack == previousKeys,
          "refresh from same frozen snapshot moved cached worker addresses");
}

static void CheckDetachedWorkerBudget() {
    auto state = std::make_unique<MMDAppState>();
    mdl::CameraKey head{};
    state->cameraKeyTrack = &head;
    plugins::LegacyMemoryCapacities caps;
    // Only the head is reachable. No oversized pool is allocated by this fixture.
    const size_t oversized[] = {size_t(1024) * 1024 * 1024 / sizeof(head) + 1, SIZE_MAX / sizeof(head)};
    for (const auto capacity : oversized) {
        caps.camera = capacity;
        plugins::LegacySceneMemory frozen(*state, caps, 1, 1);
        Check(RangeBytes(frozen.Descriptor(), frozen.Root().cameraKeyTrack) == sizeof(head), "oversized baseline copied unused slots");
        bool estimateRejected = false, cloneRejected = false;
        try { (void)frozen.WorkerViewBytes(); } catch (const std::runtime_error&) { estimateRejected = true; }
        try { (void)frozen.CloneDetached(); } catch (const std::runtime_error&) { cloneRejected = true; }
        Check(estimateRejected && cloneRejected, "worker accepted a declared pool exceeding its allocation budgets");
    }
}

static void CheckNativeEditorFlagsProjection() {
    // Audited MMDMainData destinations from refs/mmd_plugin.h. Keep these
    // independent of the production Facade mapping and MMS source layout.
    static constexpr size_t offsets[]{0x13E8, 0x9FA72, 0x9FCA0, 0x9FCA1, 0x9FCA2,
        0xA10F8, 0xA1104, 0xA1105, 0xA1106, 0xA1107, 0xA1154};
    auto state = std::make_unique<MMDAppState>();
    state->groundShadowEnabled = state->characterTransparentMode = state->followCameraEnabled =
        state->playbackStartsAtCurrentFrame = state->projectedShadowBlendEnabled = state->selfShadowEnabled =
        state->blackBackgroundEnabled = state->modelNonDisplayMode = state->wavPlaysOnFrameMove =
        state->floorVisible = state->wireframeRenderingEnabled = 1;
    state->cameraPosX = 12.5f; state->cameraPosY = -3.f; state->cameraPosZ = 7.25f;
    state->cameraPitch = .25f; state->cameraYaw = -.5f; state->cameraRoll = .75f;
    state->cameraDistance = -57.125f; state->cameraFov = 48;
    state->currentFrame = 37; state->timelineStartFrame = 9;
    std::vector<unsigned char> sourceBefore(sizeof(*state));
    std::memcpy(sourceBefore.data(), state.get(), sourceBefore.size());
    plugins::LegacyMemoryCapacities caps;
    const plugins::LegacySceneMemory::EditorFlagsProjector zero = [](void* destination, uint64_t bytes) -> MmsResult {
        if (!destination || bytes != sizeof(MMDAppState)) return MMS_E_ARGUMENT;
        auto* output = static_cast<unsigned char*>(destination);
        for (const auto offset : offsets) output[offset] = 0;
        return MMS_OK;
    };
    const plugins::LegacySceneMemory::EditorFlagsProjector alternating = [](void* destination, uint64_t bytes) -> MmsResult {
        if (!destination || bytes != sizeof(MMDAppState)) return MMS_E_ARGUMENT;
        auto* output = static_cast<unsigned char*>(destination);
        for (size_t i = 0; i < sizeof(offsets) / sizeof(*offsets); ++i) output[offsets[i]] = i % 2;
        return MMS_OK;
    };
    const plugins::LegacySceneMemory::EditorFlagsProjector unavailable = [](void* destination, uint64_t bytes) -> MmsResult {
        if (!destination || bytes != sizeof(MMDAppState)) return MMS_E_ARGUMENT;
        static_cast<unsigned char*>(destination)[offsets[0]] = 0;
        return MMS_E_NOT_READY;
    };
    const auto checkUnrelatedFields = [&](const plugins::LegacySceneMemory& snapshot) {
        const auto* output = reinterpret_cast<const unsigned char*>(&snapshot.Root());
        const auto scalar = [&](size_t offset, float expected) {
            float actual = 0;
            std::memcpy(&actual, output + offset, sizeof(actual));
            Check(actual == expected, "native flags projection changed an unrelated camera scalar");
        };
        scalar(0x36C, 12.5f); scalar(0x370, -3.f); scalar(0x374, 7.25f);
        scalar(0x348, .25f); scalar(0x34C, -.5f); scalar(0x350, .75f);
        scalar(0xA1900, -57.125f); scalar(0x9F0B4, 48.f);
        Check(snapshot.Root().currentFrame == 37 && snapshot.Root().timelineStartFrame == 9,
              "native flags projection changed unrelated frame or camera fields");
        Check(snapshot.Descriptor().sceneGeneration == 19 && snapshot.Descriptor().sceneRevision == 23,
              "native flags projection changed snapshot identity");
    };
    plugins::LegacySceneMemory dark(*state, caps, 19, 23, false, nullptr, false, zero);
    const auto* darkBytes = reinterpret_cast<const unsigned char*>(&dark.Root());
    for (const auto offset : offsets)
        Check(darkBytes[offset] == 0, "native zero flags were replaced by enabled source-layout fields");
    checkUnrelatedFields(dark);
    plugins::LegacySceneMemory patterned(*state, caps, 19, 23, false, nullptr, false, alternating);
    const auto* patternedBytes = reinterpret_cast<const unsigned char*>(&patterned.Root());
    for (size_t i = 0; i < sizeof(offsets) / sizeof(*offsets); ++i)
        Check(patternedBytes[offsets[i]] == i % 2, "native flags did not reach their reference byte destinations");
    checkUnrelatedFields(patterned);

    std::unique_ptr<plugins::LegacySceneMemory> rejected;
    bool refused = false;
    try { rejected = std::make_unique<plugins::LegacySceneMemory>(*state, caps, 19, 23, false, nullptr, false, unavailable); }
    catch (const std::runtime_error&) { refused = true; }
    Check(refused && !rejected, "failed native flags projection published a source-layout fallback");
    for (const auto offset : offsets)
        Check(darkBytes[offset] == 0, "failed candidate changed an already published snapshot");
    Check(!std::memcmp(sourceBefore.data(), state.get(), sourceBefore.size()),
          "native flags projection modified source authoring state");
    std::cout << "native editor flags: source isolation, reference destinations and failed capture rejection passed\n";
}

int main() {
    try {
        CheckDetachedWorkerView();
        CheckDetachedWorkerBudget();
        CheckNativeEditorFlagsProjection();
        auto state = std::make_unique<MMDAppState>();
        mdl::CameraKey camera[4]{};
        mdl::LightKey light[2]{};
        mdl::SelfShadowKey shadow[3]{};
        mdl::GravityKey gravity[2]{};
        mdl::AccessoryKey accessory[3]{};
        camera[0].next = 3; camera[3].frame = 30;
        camera[3].distance = -57.1f; camera[3].eye[1] = 14.27f;
        camera[3].target[0] = .23f; camera[3].perspective = 1;
        camera[3].parentModel = -1; camera[3].interpolation[3][5] = 107;
        light[0].next = 1; light[1].frame = 10;
        light[1].direction[2] = -.75f; light[1].color[0] = .8f;
        shadow[0].next = 2; shadow[2].frame = 20;
        shadow[2].mode = 2; shadow[2].distance = .01f;
        std::memset(shadow[2].reserved0, 0xCD, sizeof(shadow[2].reserved0));
        gravity[0].next = 1; gravity[1].frame = 1;
        gravity[1].acceleration = 9.8f; gravity[1].direction[1] = -1;
        gravity[1].noise = 17; gravity[1].noiseEnabled = 1;
        accessory[0].next = 2; accessory[2].frame = 2;
        accessory[2].parentModel = 7; accessory[2].parentBone = 1;
        accessory[2].position[0] = 3; accessory[2].rotation[2] = .5f;
        accessory[2].scale = 2; accessory[2].opacity = .7f;
        state->cameraKeyTrack = camera; state->lightKeyTrack = light;
        state->selfShadowKeyTrack = shadow; state->gravityKeyTrack = gravity;
        state->accKeyTracks[9] = accessory;
        auto model = std::make_unique<mdl::ModelRecord>();
        mdl::BoneRecord bones[2]{};
        mdl::BoneKey keys[5]{};
        mdl::MorphKey morphs[1]{};
        mdl::DisplayKey display[2]{};
        unsigned char selected[2]{0, 1}, edited[2]{1, 0}, ik[1]{1};
        mdl::BoneReference parents[1]{{-1, -1}};
        std::memcpy(bones[1].name, "center", 7);
        bones[1].trans[0] = 99.f; // Evaluated pose must not replace authored keys.
        model->boneTable = bones;
        model->boneCount = 2;
        model->boneKeys = keys;
        model->morphCount = 1;
        model->morphKeys = morphs;
        model->ikChainCount = 1;
        model->displayKeys = display;
        model->boneOrderCount = 1;
        model->boneSelection = selected;
        model->bonePhysicsState = edited;
        model->selectedBone = 1;
        keys[1].next = 4;
        keys[4].previous = 1;
        keys[4].frame = 30;
        keys[4].position[0] = 3.5f;
        keys[4].allocated = 1;
        keys[4].physicsDisabled = 1;
        keys[4].interpolation[9] = 87;
        display[0].ikStates = ik;
        display[0].selectorStates = parents;
        state->modelSlots[7] = model.get();
        state->slotIdx = 7;
        state->currentFrame = 30;
        plugins::LegacyMemoryCapacities caps;
        caps.camera = 4; caps.light = 2; caps.shadow = 3; caps.gravity = 2;
        caps.accessories[9] = 3;
        caps.models[7] = {5, 1, 2};
        plugins::LegacySceneMemory snapshot(*state, caps, 11, 23);
        auto* copy = static_cast<const mdl::ModelRecord*>(snapshot.Root().modelSlots[7]);
        const auto* cameraCopy = static_cast<const mdl::CameraKey*>(snapshot.Root().cameraKeyTrack);
        const auto* lightCopy = static_cast<const mdl::LightKey*>(snapshot.Root().lightKeyTrack);
        const auto* shadowCopy = static_cast<const mdl::SelfShadowKey*>(snapshot.Root().selfShadowKeyTrack);
        const auto* gravityCopy = static_cast<const mdl::GravityKey*>(snapshot.Root().gravityKeyTrack);
        const auto* accessoryCopy = static_cast<const mdl::AccessoryKey*>(snapshot.Root().accKeyTracks[9]);
        Check(cameraCopy != camera && !std::memcmp(&cameraCopy[3], &camera[3], sizeof(camera[3])), "camera key fields");
        Check(lightCopy != light && !std::memcmp(&lightCopy[1], &light[1], sizeof(light[1])), "light key fields");
        Check(gravityCopy != gravity && !std::memcmp(&gravityCopy[1], &gravity[1], sizeof(gravity[1])), "gravity key fields");
        Check(accessoryCopy != accessory && !std::memcmp(&accessoryCopy[2], &accessory[2], sizeof(accessory[2])), "accessory key fields");
        int legacyShadowMode = -1;
        std::memcpy(&legacyShadowMode, &shadowCopy[2].mode, sizeof(legacyShadowMode));
        Check(shadowCopy != shadow && legacyShadowMode == 2 && shadowCopy[2].distance == .01f, "32-bit legacy shadow mode");
        Check(shadow[2].reserved0[0] == 0xCD, "shadow padding conversion must not mutate the host");
        Check(copy && copy != model.get(), "model isolation");
        Check(copy->boneTable != bones && copy->boneKeys != keys, "array isolation");
        Check(copy->boneSelection != selected && copy->boneSelection[1] == 1, "selection isolation");
        Check(copy->boneKeys[4].position[0] == 3.5f && copy->boneTable[1].trans[0] == 99.f, "authored key / pose separation");
        Check(copy->boneKeys[4].allocated == 1 && copy->boneKeys[4].physicsDisabled == 1, "selection / physics bytes");
        Check(copy->boneKeys[4].interpolation[9] == 87, "interpolation preservation");
        Check(copy->displayKeys[0].ikStates != ik && *copy->displayKeys[0].ikStates == 1, "IK pointer isolation");
        Check(copy->displayKeys[0].selectorStates != parents && copy->displayKeys[0].selectorStates[0].modelIndex == -1, "parent pointer isolation");
        Check(!copy->vertexBuffer && !copy->scenePtr, "unsupported pointers cleared");
        const auto& info = snapshot.Descriptor();
        Check(info.magic == MMS_LEGACY_MEMORY_MAGIC && info.sceneGeneration == 11 && info.sceneRevision == 23, "descriptor identity");
        Check(*reinterpret_cast<const MMDAppState* const*>(info.rootPointerAddress) == &snapshot.Root(), "legacy anchor");
        const auto* ranges = reinterpret_cast<const MmsLegacyMemoryRangeV1*>(info.ranges);
        bool keyRange = false;
        for (uint32_t i = 0; i < info.rangeCount; ++i)
            if (ranges[i].address == reinterpret_cast<uint64_t>(copy->boneKeys)) keyRange = ranges[i].byteSize == 5 * sizeof(mdl::BoneKey);
        Check(keyRange, "bounded published key range");
        keys[4].position[0] = 15.f; selected[1] = 0; ik[0] = 0;
        camera[3].distance = 0; light[1].color[0] = 0;
        gravity[1].noise = 0; accessory[2].scale = 0; shadow[2].mode = 0;
        model.reset(); state.reset();
        Check(copy->boneKeys[4].position[0] == 3.5f && copy->boneSelection[1] && *copy->displayKeys[0].ikStates, "snapshot survives source retirement");
        Check(cameraCopy[3].distance == -57.1f && lightCopy[1].color[0] == .8f &&
              gravityCopy[1].noise == 17 && accessoryCopy[2].scale == 2 && shadowCopy[2].mode == 2,
              "global keys survive source edits and retirement");

        auto invalid = std::make_unique<MMDAppState>();
        auto invalidModel = std::make_unique<mdl::ModelRecord>();
        invalidModel->boneCount = 2; invalidModel->boneTable = bones; invalidModel->boneKeys = keys;
        invalid->modelSlots[7] = invalidModel.get();
        for (auto next : {4u, 5u}) {
            keys[4].next = next; // Cycle, then one-past-allocation.
            bool rejected = false;
            try { plugins::LegacySceneMemory bad(*invalid, caps, 1, 1); }
            catch (const std::runtime_error&) { rejected = true; }
            Check(rejected, "invalid key chain rejected");
        }
        std::cout << "legacy memory: isolation, source retirement, authored keys, selection, bounds and corrupt chains passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
