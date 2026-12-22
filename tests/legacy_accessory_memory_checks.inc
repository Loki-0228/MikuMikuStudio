// Included in the test compiled against the independent reference header.
namespace {
using Accessory = mdl::AccessoryRecord;
using ReferenceAccessory = mmp::MMDAccessoryData;
static_assert(sizeof(Accessory) == sizeof(ReferenceAccessory));
#define ACCESSORY_FIELD(reference, native) \
    static_assert(offsetof(ReferenceAccessory, reference) == offsetof(Accessory, native)); \
    static_assert(sizeof(ReferenceAccessory::reference) == sizeof(Accessory::native));
ACCESSORY_FIELD(mesh, mesh)
ACCESSORY_FIELD(materials, materials)
ACCESSORY_FIELD(texture_paths, texturePaths)
ACCESSORY_FIELD(texture_types, textureTypes)
ACCESSORY_FIELD(directory, directory)
ACCESSORY_FIELD(display, visible)
ACCESSORY_FIELD(pos_x, position[0])
ACCESSORY_FIELD(pos_y, position[1])
ACCESSORY_FIELD(pos_z, position[2])
ACCESSORY_FIELD(rot_x, rotation[0])
ACCESSORY_FIELD(rot_y, rotation[1])
ACCESSORY_FIELD(rot_z, rotation[2])
ACCESSORY_FIELD(scale, scale)
ACCESSORY_FIELD(follow_model, parentModel)
ACCESSORY_FIELD(follow_bone, parentBone)
ACCESSORY_FIELD(filename, name)
ACCESSORY_FIELD(file_path, sourcePath)
ACCESSORY_FIELD(shadow, shadowEnabled)
ACCESSORY_FIELD(draw_order, order)
ACCESSORY_FIELD(additive, additiveBlend)
ACCESSORY_FIELD(transparency, opacity)
ACCESSORY_FIELD(material_count, materialCount)
ACCESSORY_FIELD(current_material, currentMaterial)
ACCESSORY_FIELD(is_selected, rowSelected)
static_assert(offsetof(Accessory, sourcePath) + sizeof(Accessory::sourcePath) == offsetof(Accessory, shadowEnabled));
static_assert(offsetof(ReferenceAccessory, file_path) + sizeof(ReferenceAccessory::file_path) ==
              offsetof(ReferenceAccessory, shadow));
#undef ACCESSORY_FIELD
#define ROOT_FIELD(reference, native) \
    static_assert(offsetof(mmp::MMDMainData, reference) == offsetof(MMDAppState, native)); \
    static_assert(sizeof(mmp::MMDMainData::reference) == sizeof(MMDAppState::native));
ROOT_FIELD(object_list, objectSlots)
ROOT_FIELD(builtin_accessory, axisMeshObject)
ROOT_FIELD(object_list_scroll, displayObjectListScrollPosition)
ROOT_FIELD(object_list_count, displayObjectListMatchCount)
ROOT_FIELD(object_pool_index, jointLineMap)
ROOT_FIELD(select_object, selectedObjectSlot)
ROOT_FIELD(max_keyframe_frame, lastRegisteredFrame)
#undef ROOT_FIELD

void CheckAccessoryOwnership() {
    auto state = std::make_unique<MMDAppState>();
    auto source = std::make_unique<Accessory>();
    auto empty = std::make_unique<Accessory>();
    D3DMATERIAL9 materials[2]{};
    using PathRow = char[2048];
    auto paths = std::make_unique<PathRow[]>(2);
    std::uint8_t types[2]{4, 2};
    for (unsigned i = 0; i < 2; ++i) {
        materials[i].Diffuse = {float(i) + .25f, .5f, .75f, .8f};
        materials[i].Ambient = {.2f, .3f, .4f, 1.f};
        materials[i].Specular = {.9f, .8f, .7f, 1.f};
        materials[i].Emissive = {.6f, .5f, .4f, .3f};
        materials[i].Power = float(i) + 13.f;
        auto* lanes = reinterpret_cast<wchar_t*>(paths[i]);
        // The reference pointer is opaque. Exercise the host's real 512-unit
        // lanes, including a name longer than the reference comment claims.
        std::wmemset(lanes, L'纹', 300); lanes[300] = wchar_t(L'0' + i);
        wcscpy_s(lanes + 512, 512, i ? L"光照.sph" : L"球面.spa");
    }
    source->mesh = reinterpret_cast<void*>(UINT_PTR{1});
    source->materials = materials; source->texturePaths = paths.get(); source->textureTypes = types;
    wcscpy_s(source->directory, L"D:\\配件\\");
    wcscpy_s(source->sourcePath, L"D:\\配件\\镜头.x");
    source->sourcePath[255] = L'末';
    std::memcpy(source->name, "camera.x", 9);
    source->visible = 255; source->shadowEnabled = 2;
    source->position[0] = 1.25f; source->position[1] = -3.f; source->position[2] = 4.5f;
    source->rotation[0] = -.25f; source->rotation[1] = .5f; source->rotation[2] = .75f;
    source->scale = 2.5f; source->opacity = .65f;
    source->parentModel = 7; source->parentBone = 321;
    source->order = 19; source->additiveBlend = 1; source->rowSelected = 3;
    source->materialCount = 2; source->currentMaterial = -1;
    state->objectSlots[0] = source.get(); state->objectSlots[254] = source.get();
    state->objectSlots[120] = empty.get(); state->axisMeshObject = source.get();
    state->displayObjectListScrollPosition = 4; state->displayObjectListMatchCount = 5;
    for (unsigned i = 0; i < 200; ++i) state->jointLineMap[i] = i == 199 ? 254 : -1;
    state->selectedObjectSlot = 254; state->lastRegisteredFrame = 1234;
    std::unique_ptr<plugins::LegacySceneMemory> snapshots[2];
    for (unsigned geometry = 0; geometry != 2; ++geometry) {
        snapshots[geometry] = std::make_unique<plugins::LegacySceneMemory>(*state,
            plugins::LegacyMemoryCapacities{}, 9, 10, geometry != 0);
        const auto& snapshot = *snapshots[geometry];
        auto* root = *reinterpret_cast<mmp::MMDMainData* const*>(snapshot.Descriptor().rootPointerAddress);
        const auto* value = static_cast<const ReferenceAccessory*>(root->object_list[0]);
        Check(value && value != reinterpret_cast<const ReferenceAccessory*>(source.get()) &&
            root->object_list[254] == value && root->builtin_accessory == value, "accessory slot and built-in aliases");
        Check(root->object_list[1] == nullptr && root->object_list[120] &&
            static_cast<const ReferenceAccessory*>(root->object_list[120])->material_count == 0, "accessory holes and empty object");
        Check(root->object_list_scroll == 4 && root->object_list_count == 5 &&
            root->select_object == 254 && root->max_keyframe_frame == 1234 &&
            root->object_pool_index[0] == -1 && root->object_pool_index[199] == 254, "accessory list and selected slot");
        Check(value->mesh == nullptr && value->display && value->shadow && value->draw_order == 19 &&
            value->additive == 1 && value->is_selected == 3, "accessory flags and excluded live COM pointer");
        Check(value->pos_x == 1.25f && value->pos_y == -3.f && value->pos_z == 4.5f &&
            value->rot_x == -.25f && value->rot_y == .5f && value->rot_z == .75f &&
            value->scale == 2.5f && value->transparency == .65f &&
            value->follow_model == 7 && value->follow_bone == 321, "accessory transform and attachment");
        Check(std::wcscmp(value->directory, source->directory) == 0 &&
            std::wcscmp(value->file_path, source->sourcePath) == 0 &&
            value->file_path[255] == L'末' && value->shadow &&
            std::strcmp(value->filename, "camera.x") == 0, "accessory paths and name");
        Check(value->material_count == 2 && value->current_material == -1 && value->materials != materials &&
            std::memcmp(value->materials, materials, sizeof(materials)) == 0, "accessory materials are copied by value");
        Check(value->texture_paths != paths.get() && std::memcmp(value->texture_paths, paths.get(), 4096) == 0 &&
            value->texture_types != types && value->texture_types[0] == 4 && value->texture_types[1] == 2, "accessory owned texture metadata");
        CheckRange(snapshot, value, sizeof(ReferenceAccessory));
        CheckRange(snapshot, value->materials, sizeof(materials));
        CheckRange(snapshot, value->texture_paths, 4096);
        CheckRange(snapshot, value->texture_types, 2);
        Check(*(reinterpret_cast<const unsigned char*>(value) + offsetof(ReferenceAccessory, display)) == 1 &&
            *(reinterpret_cast<const unsigned char*>(value) + offsetof(ReferenceAccessory, shadow)) == 1, "accessory bool normalization");
        auto* writable = const_cast<ReferenceAccessory*>(value);
        writable->pos_x = 9.f;
        Check(source->position[0] == 1.25f, "accessory snapshot write escaped");
        writable->pos_x = 1.25f;
    }
    source.reset(); empty.reset(); paths.reset(); state.reset();
    materials[0].Diffuse.r = 100.f; types[0] = 0;
    for (const auto& snapshot : snapshots) {
        auto* root = *reinterpret_cast<mmp::MMDMainData* const*>(snapshot->Descriptor().rootPointerAddress);
        const auto* value = static_cast<const ReferenceAccessory*>(root->object_list[254]);
        const auto* pathsCopy = static_cast<const wchar_t*>(value->texture_paths);
        Check(value->materials[0].Diffuse.r == .25f && value->materials[1].Power == 14.f &&
            value->texture_types[0] == 4 && pathsCopy[299] == L'纹' && pathsCopy[300] == L'0' &&
            std::wcscmp(pathsCopy + 512, L"球面.spa") == 0, "accessory survives source retirement");
    }
    auto invalidState = std::make_unique<MMDAppState>();
    auto invalid = std::make_unique<Accessory>(); invalidState->objectSlots[254] = invalid.get();
    for (const auto count : {2u, UINT32_MAX}) {
        invalid->materialCount = count;
        invalid->materials = count == UINT32_MAX ? reinterpret_cast<void*>(UINT_PTR{1}) : nullptr;
        bool rejected = false;
        try { plugins::LegacySceneMemory bad(*invalidState, {}, 1, 2); }
        catch (const std::runtime_error&) { rejected = true; }
        Check(rejected, "invalid accessory material extent accepted");
    }
    std::cout << "PASS accessory reference fields, materials/textures, sparse slots, aliases, ranges and ownership\n";
}
}
