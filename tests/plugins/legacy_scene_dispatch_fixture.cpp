#include <Windows.h>
#include <mmsystem.h>
#define MMDPLUGIN_D3DX9_HOOK
#include MMS_MMD_REFERENCE_HEADER
#include <stdexcept>
#include <cstring>
extern "C" __declspec(dllimport) int MMSNativeAutoDependency();

namespace {
// Exercise the actual reference-header import while the loader initializes the
// DLL, before any plugin factory or host scene callback can provide context.
const int providerVersionAtLoad = getMMDPluginVersion();
constexpr UINT probe = WM_APP + 0x511, command = WM_APP + 0x512;
constexpr UINT installEffect = WM_APP + 0x513;
constexpr UINT lightProbe = WM_APP + 0x518, lightCommand = 0x8620;
constexpr UINT boneProbe = WM_APP + 0x519, boneCommand = 0x8623;
constexpr UINT globalKeyProbe = WM_APP + 0x51a;
constexpr UINT cameraProbe = WM_APP + 0x51b, cameraCommand = 0x8626;
constexpr UINT viewFlagProbe = WM_APP + 0x51c;
mmp::MMDMainData* cached = nullptr;
mmp::BoneCurrentData* cachedBones = nullptr;
void Event(int event, const void* value = nullptr) {
    const auto callback = reinterpret_cast<void(__cdecl*)(int, const void*)>(
        GetProcAddress(GetModuleHandleW(nullptr), "MMSSceneDispatchEvent"));
    if (callback) callback(event, value);
}
__declspec(noinline) mmp::MMDMainData* Root() { return mmp::getMMDMainData(); }
mmp::MMDMainData& RequireRoot() {
    auto* root = Root();
    if (!root || !root->model_data[1] || !root->model_data[1]->bone_current_data)
        throw std::runtime_error("reference scene getter unavailable");
    return *root;
}
void Edit(mmp::MMDMainData& root) {
    root.camera_pos.x += 3;
    root.model_data[1]->bone_current_data[0].keyframe_position.x += 2;
    root.model_data[1]->bone_edited[0] = 1;
    // The reference exposes morph_data as an opaque 0xC0-stride array.
    auto* weight = static_cast<unsigned char*>(root.model_data[1]->morph_data) + 0xC0 + 0x38;
    float value; std::memcpy(&value, weight, sizeof(value)); value += .25f;
    std::memcpy(weight, &value, sizeof(value));
}
HWND effectWindow = nullptr;
int effectMode = 0;
bool insideEffect = false;
mmp::HookEffectGetDescPF originalDescription = nullptr;
HRESULT WINAPI SceneDescription(ID3DXEffect* effect, D3DXEFFECT_DESC* description) {
    auto& root = RequireRoot(); Event(10, &root); Edit(root);
    if (effectMode == 2) throw std::runtime_error("effect scene fixture");
    if (effectMode == 3) {
        if (SendMessageW(effectWindow, probe, 1, 0) != 0x701) throw std::runtime_error("effect nested window refused");
        Event(9, &root);
    }
    if (effectMode == 4) ++root.now_frame;
    if (effectMode == 5) {
        Event(50);
        if (Root()) throw std::runtime_error("effect stop did not cancel getter");
        Event(51, cached);
    }
    if (effectMode == 7 && !insideEffect) {
        insideEffect = true;
        const auto result = effect->GetDesc(description);
        insideEffect = false;
        if (result != S_OK) throw std::runtime_error("recursive effect call failed");
        Event(9, &root);
    }
    if (effectMode == 9) {
        SendMessageW(effectWindow, probe, 5, 0);
        if (Root()) throw std::runtime_error("nested window stop did not cancel effect getter");
        Event(51, cached);
    }
    return originalDescription(effect, description);
}
struct Plugin final : MMDPluginDLL3 {
    Plugin() {
        cached = &RequireRoot(); cachedBones = cached->model_data[1]->bone_current_data;
        Event(1, cached);
        if (GetEnvironmentVariableW(L"MMS_TEST_SCENE_FACTORY_WRITE", nullptr, 0)) Edit(*cached);
        if (GetEnvironmentVariableW(L"MMS_TEST_SCENE_FACTORY_THROW", nullptr, 0)) throw std::runtime_error("factory fixture");
    }
    const char* getPluginTitle() const override {
        auto& root = RequireRoot(); Event(3, &root);
        if (GetEnvironmentVariableW(L"MMS_TEST_SCENE_TITLE_WRITE", nullptr, 0)) Edit(root);
        return "scene getter fixture";
    }
    void start() override {
        if (providerVersionAtLoad != 40 || getMMDPluginVersion() != 40)
            throw std::runtime_error("reference provider version import mismatch");
        Event(2, &RequireRoot());
    }
    void stop() override {
        Event(4, &RequireRoot());
        cached->camera_pos.x = 99;
        if (GetEnvironmentVariableW(L"MMS_TEST_SCENE_STOP_THROW", nullptr, 0)) throw std::runtime_error("stop fixture");
    }
    ~Plugin() override { Event(5, Root()); if (cached) cached->camera_pos.x = 100; }
    void BeginScene() override {
        auto& root = RequireRoot(); root.camera_pos.x += 5; Event(8, &root);
    }
    void WndProc(CWPSTRUCT* message) override {
        if (message->message == probe && message->wParam != 6) Event(7, &RequireRoot());
    }
    std::pair<bool, LRESULT> WndProc(HWND window, UINT message, WPARAM wp, LPARAM lp) override {
        if (message == WM_APP + 0x515) {
            auto& root = RequireRoot();
            root.light_direction.x = -.27f; root.light.ambient[0] = .75f;
            root.light.direction[1] = -2.f; root.light.diffuse[2] = 10.f;
            return {true, 0x704};
        }
        if (message == WM_APP + 0x514) {
            auto& root = RequireRoot();
            auto* target = static_cast<unsigned char*>(root.model_data[1]->morph_data) + 0xC0 + 0x38;
            const float value = .53f; std::memcpy(target, &value, sizeof(value));
            return {true, 0x703};
        }
        if (message == installEffect) {
            effectWindow = window; effectMode = int(wp);
            originalDescription = mmp::HookEffectGetDesc(reinterpret_cast<ID3DXEffect*>(lp), SceneDescription);
            return {true, originalDescription ? 0x702 : 0};
        }
        if (message == WM_COMMAND && LOWORD(wp) == command) wp = 1;
        else if (message != probe) return {false, 0};
        if (wp == 6) {
            cached->camera_pos.x += 3; cachedBones[0].keyframe_position.x += 2;
            cached->model_data[1]->bone_edited[0] = 1;
            return {true, 0x701};
        }
        auto& root = RequireRoot();
        if (&root != cached) throw std::runtime_error("root moved between callbacks");
        if (wp == 0) {
            cachedBones = root.model_data[1]->bone_current_data;
            Event(6, cachedBones); return {true, LRESULT(root.camera_pos.x * 100)};
        }
        Edit(root);
        if (wp == 2) throw std::runtime_error("window callback fixture");
        if (wp == 3) {
            if (SendMessageW(window, probe, 1, 0) != 0x701) throw std::runtime_error("nested callback refused");
            Event(9, &root);
        }
        if (wp == 4) ++root.now_frame;
        if (wp == 5) {
            Event(50);
            if (Root()) throw std::runtime_error("stop did not withdraw active getter");
            Event(51, cached);
        }
        return {true, 0x701};
    }
};

bool OrdinaryProbe() { return GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_GETTER", nullptr, 0) != 0; }

struct OrdinaryGetterPlugin final : MMDPluginDLL3 {
    mmp::MMDMainData* main = nullptr;
    const void* model = nullptr;
    float camera = 0;
    bool lighting = false;
    bool cameraPose = false;
    bool bones = false;
    bool keys = false;
    bool insertKeys = false;
    bool restructureKeys = false;
    bool keyFlags = false;
    bool globalKeys = false;
    const char* getPluginTitle() const override { return "ordinary scene getter probe"; }
    void start() override {
        globalKeys = GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_GLOBAL_KEYS", nullptr, 0) != 0;
        if (GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_CAMERA", nullptr, 0)) {
            cameraPose = reserveWM_APP_ID(cameraCommand, cameraCommand + 4);
            if (!cameraPose) throw std::runtime_error("cannot reserve ordinary camera commands");
        }
        if (GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_LIGHTING", nullptr, 0)) {
            lighting = reserveWM_APP_ID(lightCommand, lightCommand + 2);
            if (!lighting) throw std::runtime_error("cannot reserve ordinary light commands");
        }
        insertKeys = GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_BONE_INSERT", nullptr, 0) != 0;
        restructureKeys = GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_BONE_RESTRUCTURE", nullptr, 0) != 0;
        keyFlags = GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_BONE_KEY_FLAGS", nullptr, 0) != 0;
        keys = insertKeys || restructureKeys || keyFlags ||
            GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_BONE_KEYS", nullptr, 0) != 0;
        if (keys || GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_BONES", nullptr, 0)) {
            bones = reserveWM_APP_ID(boneCommand, boneCommand + 2);
            if (!bones) throw std::runtime_error("cannot reserve ordinary bone commands");
        }
    }
    std::pair<bool, LRESULT> RestructureKeys(mmp::MMDMainData* root, UINT message, WPARAM command) {
        if (!root) return {true, 0x710};
        if (command == 4 && message == boneProbe) return {true, root->camera_mode ? 0x710 : 0x731};
        const auto find = [](const mmp::MMDModelData& model, int bone, int frame) {
            const auto* pool = model.bone_keyframe_pool;
            for (int at = bone, previous = -1; at >= 0 && at < 600000 && pool[at].frame_no > previous;) {
                previous = pool[at].frame_no;
                if (previous == frame) return at;
                if (previous > frame || !pool[at].next) break;
                at = pool[at].next;
            }
            return -1;
        };
        mmp::MMDModelData* model = nullptr;
        int dropped = -1, original = -1, moved = -1;
        for (auto* item : root->model_data) {
            if (!item || !item->bone_keyframe_pool) continue;
            for (int bone = 0; bone < item->bone_count; ++bone) {
                dropped = find(*item, bone, 15);
                original = find(*item, bone, 30);
                moved = find(*item, bone, 20);
                const auto* pool = item->bone_keyframe_pool;
                const bool initial = dropped >= 0 && original >= 0 &&
                    pool[dropped].next == original && pool[dropped].position[0] == 2.25f;
                const bool committed = moved >= 0 && pool[moved].position[0] == 4.75f;
                if (!initial && !committed) continue;
                model = item;
                break;
            }
            if (model) break;
        }
        if (!model) return {true, 0x710};
        auto* pool = model->bone_keyframe_pool;
        if (message == boneProbe) {
            const auto kept = moved >= 0 ? moved : original;
            const auto value = command == 0 ? float(root->now_frame) :
                command == 1 ? float(dropped >= 0 && model->bone_keyframe_slot_flags[dropped]) :
                command == 2 ? float(original >= 0 && model->bone_keyframe_slot_flags[original]) :
                command == 3 ? float(moved >= 0 && model->bone_keyframe_slot_flags[moved]) :
                command == 5 && kept >= 0 ? pool[kept].position[0] :
                command == 6 && kept >= 0 ? pool[kept].rotation[1] :
                command == 7 && kept >= 0 ? float(pool[kept].interpolation[0][0]) : 0.f;
            uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            return {true, bits};
        }
        if (root->camera_mode) return {true, 0x710};
        const auto id = LOWORD(command);
        if (id == boneCommand + 2) {
            if (moved >= 0) pool[moved].position[0] = 99.f;
            return {false, 0};
        }
        if (dropped < 0 || original < 0 || moved >= 0 || pool[dropped].next != original) return {true, 0x710};
        const auto prior = pool[dropped].prev;
        if (prior < 0 || prior >= 600000) return {true, 0x710};
        pool[prior].next = original;
        pool[original].prev = id == boneCommand ? prior : dropped;
        pool[original].frame_no = 20;
        pool[original].position[0] = 4.75f;
        pool[dropped] = {};
        model->bone_keyframe_slot_flags[dropped] = 0;
        return {true, 0x731};
    }
    std::pair<bool, LRESULT> CameraPose(UINT message, WPARAM command) {
        auto* root = Root();
        if (!root) return {true, 0x710};
        if (message == cameraProbe) {
            if (command == 20) return {true, root->camera_mode ? 0x731 : 0x710};
            const mmp::CameraKeyFrameData* key = nullptr;
            for (int slot = 0, lastFrame = -1; slot >= 0 && slot < 10000;) {
                const auto& candidate = root->camera_key_frame[slot];
                if (candidate.frame_no <= lastFrame || candidate.frame_no > root->now_frame) break;
                if (candidate.frame_no == root->now_frame) { key = &candidate; break; }
                lastFrame = candidate.frame_no;
                if (!candidate.next) break;
                slot = candidate.next;
            }
            const float values[] = {float(root->now_frame), root->camera_pos.x, root->camera_pos.y, root->camera_rot_x,
                root->camera_distance, root->fov, float(root->is_orthographic), key ? 1.f : 0.f,
                key ? key->pos[0] : 0.f, key ? key->pos[1] : 0.f, key ? key->rot[0] : 0.f,
                key ? key->distance : 0.f, key ? float(key->fov) : 0.f, key ? float(key->orthographic) : 0.f,
                key ? float(key->selected) : 0.f, key ? float(key->interpolation[0][0]) : 0.f};
            if (command >= ARRAYSIZE(values) / 2) return {true, 0x710};
            uint64_t bits = 0;
            std::memcpy(&bits, &values[2 * command], sizeof(bits));
            return {true, static_cast<LRESULT>(bits)};
        }
        if (!root->camera_mode) return {true, 0x710};
        const auto action = LOWORD(command) - cameraCommand;
        root->camera_pos.x = action ? 11.f : 7.25f;
        root->camera_rot_x = .27f;
        root->camera_distance = -67.f;
        root->fov = action == 3 ? 71.5f : 53.f;
        root->is_orthographic = !root->is_orthographic;
        if (action == 4) {
            root->camera_distance = 0.f;
            root->is_orthographic = true;
        }
        if (action == 1) root->show_axis = !root->show_axis;
        if (action == 2) return {false, 0};
        return {true, 0x731};
    }
    std::pair<bool, LRESULT> WndProc(HWND, UINT message, WPARAM command, LPARAM) override {
        if (message == viewFlagProbe) {
            const auto* root = Root();
            if (!root) return {true, 0x710};
            bool value;
            switch (command) {
            case 282: value = root->black_background; break;
            case 287: value = root->show_wireframe; break;
            case 283: value = root->character_hidden; break;
            case 284: value = root->menu_11c_flag; break;
            case 254: value = root->ground_shadow_transparency; break;
            case 214: value = root->character_transparency; break;
            case 247: value = root->camera_light_tracking; break;
            case 414: value = root->play_from_current_frame; break;
            case 279: value = root->self_shadow_enabled; break;
            case 285: value = root->menu_11d_flag; break;
            case 221: value = root->ground_shadow_enabled; break;
            default: return {true, 0x710};
            }
            return {true, 0x740 + value};
        }
        if (cameraPose && (message == cameraProbe || (message == WM_COMMAND &&
            LOWORD(command) >= cameraCommand && LOWORD(command) <= cameraCommand + 4)))
            return CameraPose(message, command);
        if (globalKeys && message == globalKeyProbe) {
            const auto* root = Root();
            if (!root || !root->camera_mode) return {true, -1};
            if (command == 1) return {true, static_cast<LRESULT>(root->now_frame)};
            unsigned mask = 0;
            const auto scan = [&](const auto* pool, int index, auto frame, auto next, auto expectedValue) {
                if (!pool) return false;
                for (int slot = pool[0].*next, previousFrame = 0; slot;) {
                    if (slot < 0 || slot >= 10000 || pool[slot].*frame <= previousFrame) return false;
                    const auto& key = pool[slot];
                    previousFrame = key.*frame;
                    if (previousFrame == 15) {
                        if (!expectedValue(key)) return false;
                        mask |= 1u << index;
                        if (key.selected) mask |= 1u << (index + 10);
                    }
                    if (previousFrame == 31 && !key.selected) mask |= 1u << (index + 5);
                    slot = key.*next;
                }
                return true;
            };
            const bool valid =
                scan(root->camera_key_frame, 0, &mmp::CameraKeyFrameData::frame_no, &mmp::CameraKeyFrameData::next,
                    [](const auto& key) {
                        return key.distance == -67 && key.pos[0] == 7.25f && key.fov == 53 && key.interpolation[0][0] == 12;
                    }) &&
                scan(root->light_keyframe_list, 1, &mmp::LightKeyFrameData::frame, &mmp::LightKeyFrameData::next_id,
                    [](const auto& key) { return key.color_r == .375f; }) &&
                scan(root->shadow_keyframe_list, 2, &mmp::ShadowKeyFrameData::frame, &mmp::ShadowKeyFrameData::next_id,
                    [](const auto& key) { return key.shadow_param == .125f; }) &&
                scan(root->gravity_keyframe_list, 3, &mmp::GravityKeyFrameData::frame, &mmp::GravityKeyFrameData::next_id,
                    [](const auto& key) { return key.gravity == 7.75f; }) &&
                scan(root->accessory_keyframe_lists[0], 4, &mmp::AccessoryKeyFrameData::frame, &mmp::AccessoryKeyFrameData::next_id,
                    [](const auto& key) { return key.pos_x == 3.75f && key.scale == 1.25f; });
            return {true, valid ? LRESULT(mask) : -1};
        }
        if (bones && (message == boneProbe ||
            (message == WM_COMMAND && LOWORD(command) >= boneCommand && LOWORD(command) <= boneCommand + 2))) {
            auto* root = Root();
            if (restructureKeys) return RestructureKeys(root, message, command);
            auto* model = root ? root->model_data[1] : nullptr;
            unsigned bone = 0, keyIndex = 0;
            if (keys && root) {
                model = nullptr;
                for (auto* item : root->model_data) {
                    if (!item || !item->bone_keyframe_pool || !item->bone_current_data) continue;
                    for (int index = 0; index < item->bone_count && !model; ++index) {
                        const auto* pool = item->bone_keyframe_pool;
                        int last = -1;
                        for (int at = int(index); at >= 0 && at < 600000 && pool[at].frame_no > last;) {
                            last = pool[at].frame_no;
                            if (last == 30) { model = item; bone = unsigned(index); keyIndex = unsigned(at); break; }
                            if (!pool[at].next || last > 30) break;
                            at = pool[at].next;
                        }
                    }
                    if (model) break;
                }
            }
            if (!model || !model->bone_count || !model->bone_current_data || !model->bone_keyframe_pool)
                return {true, 0x710};
            auto& pose = model->bone_current_data[bone];
            auto& key = model->bone_keyframe_pool[keyIndex];
            if (keyFlags) {
                if (message == boneProbe) {
                    if (command == 4) return {true, root->camera_mode ? 0x710 : 0x731};
                    const float value = command == 0 ? key.selected : command == 1 ? key.physics_disabled :
                        command == 2 ? key.position[0] : command == 3 ? float(root->now_frame) :
                        command == 6 ? float(pose.kf_flag) :
                        command == 7 ? float(model->bone_keyframe_pool[bone].physics_disabled) :
                        float(model->bone_keyframe_pool[bone].selected);
                    uint32_t bits = 0;
                    std::memcpy(&bits, &value, sizeof(bits));
                    return {true, bits};
                }
                if (root->camera_mode) return {true, 0x710};
                const auto id = LOWORD(command);
                key.selected = !key.selected;
                key.physics_disabled = id == boneCommand + 1 ? 2 : !key.physics_disabled;
                if (id == boneCommand + 2) return {false, 0};
                return {true, 0x731};
            }
            if (insertKeys) {
                auto* pool = model->bone_keyframe_pool;
                const auto prior = key.prev;
                if (prior < 0 || prior >= 600000) return {true, 0x710};
                const bool present = pool[prior].frame_no == 15;
                if (message == boneProbe) {
                    if (command == 4) return {true, root->camera_mode ? 0x710 : 0x731};
                    const float value = command == 0 ? float(root->now_frame) : command == 1 ? float(present) :
                        !present ? 0.f : command == 2 ? pool[prior].position[0] :
                        command == 3 ? pool[prior].rotation[1] : command == 5 ? float(pool[prior].interpolation[0][0]) :
                        float(model->bone_keyframe_slot_flags[prior]);
                    uint32_t bits = 0;
                    std::memcpy(&bits, &value, sizeof(bits));
                    return {true, bits};
                }
                if (root->camera_mode) return {true, 0x710};
                const auto id = LOWORD(command);
                if (id == boneCommand + 2) {
                    if (present) pool[prior].position[0] = 99.f;
                    return {false, 0};
                }
                if (present || pool[prior].frame_no >= 15) return {true, 0x710};
                int freeSlot = model->bone_count;
                while (freeSlot < 600000 && model->bone_keyframe_slot_flags[freeSlot]) ++freeSlot;
                if (freeSlot == 600000) return {true, 0x710};
                auto& added = pool[freeSlot];
                added = key;
                added.frame_no = 15;
                added.prev = id == boneCommand ? prior : freeSlot;
                added.next = int(keyIndex);
                added.position[0] = 2.25f;
                added.rotation[0] = added.rotation[2] = 0;
                added.rotation[1] = .6f; added.rotation[3] = .8f;
                added.interpolation[0][0] = 94;
                added.selected = 1;
                pool[prior].next = freeSlot;
                key.prev = freeSlot;
                model->bone_keyframe_slot_flags[freeSlot] = 1;
                return {true, 0x731};
            }
            if (message == boneProbe) {
                if (command == 4) return {true, root->camera_mode ? 0x710 : 0x731};
                const float value = command == 0 ? pose.keyframe_position.x : command == 1 ? key.position[0] :
                    command == 2 ? pose.keyframe_rotation.y : command == 3 ? key.rotation[1] :
                    float(key.interpolation[0][0]);
                uint32_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                return {true, bits};
            }
            if (root->camera_mode) return {true, 0x710};
            const auto id = LOWORD(command);
            if (keys) {
                key.position[0] = id == boneCommand ? 2.75f : 3.5f;
                key.rotation[0] = key.rotation[2] = 0;
                key.rotation[1] = .6f;
                key.rotation[3] = .8f;
                key.interpolation[0][0] = 96;
                if (id == boneCommand + 1) key.next = int(keyIndex);
            } else {
                pose.keyframe_position.x = id == boneCommand ? 1.25f : 3.5f;
                pose.keyframe_rotation = D3DXQUATERNION(0, .6f, 0, .8f);
                if (id == boneCommand + 1) pose.position.x += 5.f;
            }
            if (id == boneCommand + 2) return {false, 0};
            return {true, 0x731};
        }
        if (lighting && message == lightProbe) {
            auto* root = Root();
            if (!root) return {true, 0x710};
            uint32_t bits = 0;
            const float value = command == 0 ? root->light.ambient[0] : root->light_direction.x;
            std::memcpy(&bits, &value, sizeof(bits));
            return {true, bits};
        }
        if (lighting && message == WM_COMMAND && LOWORD(command) >= lightCommand && LOWORD(command) <= lightCommand + 2) {
            auto* root = Root();
            if (!root) return {true, 0x710};
            root->light.ambient[0] = LOWORD(command) == lightCommand ? .31f : .67f;
            root->light_direction.x = LOWORD(command) == lightCommand ? -.25f : -.63f;
            if (LOWORD(command) == lightCommand + 1) root->camera_pos.x += 5.f;
            if (LOWORD(command) == lightCommand + 2) return {false, 0};
            return {true, 0x731};
        }
        if (message != probe) return {false, 0};
        auto* root = Root();
        if (!root) return {true, 0x710};
        if (command == 3) {
            for (const auto* item : root->model_data) if (item) return {true, 0x716};
            return {true, 0x720};
        }
        const void* loaded = nullptr;
        unsigned models = 0;
        for (const auto* item : root->model_data) if (item && item->bone_current_data && item->index_array) {
            if (!loaded) loaded = item;
            ++models;
        }
        if (!models) return {true, 0x711};
        if (command == 0) {
            bool workerUnavailable = false;
            const auto worker = CreateThread(nullptr, 0, [](void* state) -> DWORD {
                *static_cast<bool*>(state) = Root() == nullptr; return 0;
            }, &workerUnavailable, 0, nullptr);
            if (!worker) return {true, 0x712};
            WaitForSingleObject(worker, INFINITE); CloseHandle(worker);
            if (!workerUnavailable) return {true, 0x713};
            main = root; model = loaded; camera = root->camera_pos.x;
            root->camera_pos.x += 987;
        } else if (command == 1) {
            if (root != main || loaded == model) return {true, 0x714};
        } else if (root != main || loaded != model || root->camera_pos.x != camera) return {true, 0x715};
        return {true, LRESULT(0x720 + models)};
    }
};
}
extern "C" __declspec(dllexport) int __cdecl version() {
    if (MMSNativeAutoDependency() != 42) return 99;
    if (OrdinaryProbe()) return 3;
    Event(0, &RequireRoot()); return 3;
}
extern "C" __declspec(dllexport) MMDPluginDLL3* __cdecl create3(IDirect3DDevice9*) {
    return OrdinaryProbe() ? static_cast<MMDPluginDLL3*>(new OrdinaryGetterPlugin) : new Plugin;
}
extern "C" __declspec(dllexport) void __cdecl destroy3(MMDPluginDLL3* plugin) { delete plugin; }
extern "C" __declspec(dllexport) float CachedSceneValue() { return cached ? cached->camera_pos.x : -1; }
