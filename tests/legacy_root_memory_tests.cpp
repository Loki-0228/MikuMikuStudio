#include <Windows.h>
#include <mmsystem.h>
#include MMS_MMD_REFERENCE_HEADER
#include "legacy_scene_memory.hpp"
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <type_traits>
#include <vector>

using namespace mikumikustudio;
using Reference = mmp::MMDMainData;
#define MMS_LEGACY_ROOT_FIELD(reference, native, offset, type) \
    static_assert(offsetof(Reference, reference) == offset, #reference " offset"); \
    static_assert(std::is_same_v<decltype(Reference::reference), type>, #reference " type");
#include "legacy_root_fields.inc"
#undef MMS_LEGACY_ROOT_FIELD
static_assert(offsetof(Reference, light) == 0x9F04C);
static_assert(sizeof(mmp::MMDLight9) == sizeof(D3DLIGHT9));
#define LIGHT_FIELD(reference, native) \
    static_assert(offsetof(mmp::MMDLight9, reference) == offsetof(D3DLIGHT9, native)); \
    static_assert(sizeof(mmp::MMDLight9::reference) == sizeof(D3DLIGHT9::native));
LIGHT_FIELD(type, Type)
LIGHT_FIELD(diffuse, Diffuse)
LIGHT_FIELD(specular, Specular)
LIGHT_FIELD(ambient, Ambient)
LIGHT_FIELD(position, Position)
LIGHT_FIELD(direction, Direction)
LIGHT_FIELD(range, Range)
LIGHT_FIELD(falloff, Falloff)
LIGHT_FIELD(attenuation0, Attenuation0)
LIGHT_FIELD(attenuation1, Attenuation1)
LIGHT_FIELD(attenuation2, Attenuation2)
LIGHT_FIELD(theta, Theta)
LIGHT_FIELD(phi, Phi)
#undef LIGHT_FIELD
// Keep a regression guard for the alignment defect, rather than only testing
// same-offset scalars. A direct copy of host bytes must fail these tests.
static_assert(offsetof(Reference, camera_pos) != offsetof(MMDAppState, cameraPosX));
static_assert(offsetof(Reference, character_transparency) != offsetof(MMDAppState, characterTransparentMode));

namespace {
constexpr size_t kScalarCount = 61;
void Check(bool valid, const char* message) { if (!valid) throw std::runtime_error(message); }
const Reference& View(const plugins::LegacySceneMemory& snapshot) {
    const auto& info = snapshot.Descriptor();
    return **reinterpret_cast<Reference* const*>(info.rootPointerAddress);
}
void CheckValues(const plugins::LegacySceneMemory& snapshot, const std::vector<double>& expected,
                 const D3DLIGHT9& light) {
    const auto& view = View(snapshot);
    size_t field = 0;
#define MMS_LEGACY_ROOT_FIELD(reference, native, offset, type) \
    Check(static_cast<double>(view.reference) == expected.at(field++), #reference " readback");
#include "legacy_root_fields.inc"
#undef MMS_LEGACY_ROOT_FIELD
    Check(field == kScalarCount, "all scalar readbacks exercised");
    Check(std::memcmp(&view.light, &light, sizeof(light)) == 0, "external light readback");
    Check(view.grid_vb == nullptr && view.grid_ib == nullptr && view.physics_manager == nullptr,
          "unsupported host pointers leaked");
}
void Exercise(unsigned boolPattern) {
    auto state = std::make_unique<MMDAppState>();
    std::vector<double> expected;
    unsigned ordinal = 0;
#define MMS_LEGACY_ROOT_FIELD(reference, native, offset, type) \
    { \
        using Native = std::remove_reference_t<decltype(state->native)>; \
        const auto value = std::is_same_v<type, bool> ? static_cast<double>(boolPattern) \
            : (std::is_floating_point_v<type> ? -static_cast<double>(++ordinal) - .25 \
                                              : static_cast<double>(++ordinal + 31)); \
        state->native = static_cast<Native>(value); \
        expected.push_back(static_cast<double>(static_cast<type>(state->native))); \
    }
#include "legacy_root_fields.inc"
#undef MMS_LEGACY_ROOT_FIELD
    state->groundGridVertices = reinterpret_cast<void*>(0x12345678);
    state->groundGridIndices = reinterpret_cast<void*>(0x23456789);
    state->physicsScene = reinterpret_cast<void*>(0x34567890);
    // The stale in-blob light must never override the separate x64 object.
    std::memset(&state->pad118, 0xA5, sizeof(state->pad118));
    state->lightColor[0] = 99.f;
    D3DLIGHT9 light{};
    light.Type = D3DLIGHT_DIRECTIONAL;
    light.Diffuse = {.1f, .2f, .3f, .4f};
    light.Specular = {.5f, .6f, .7f, .8f};
    light.Ambient = {.9f, 1.f, .25f, .75f};
    light.Position = {3.f, 4.f, 5.f};
    light.Direction = {-.5f, -1.f, .5f};
    light.Range = 80.f; light.Falloff = .1f;
    light.Attenuation0 = .2f; light.Attenuation1 = .3f; light.Attenuation2 = .4f;
    light.Theta = .6f; light.Phi = .7f;
    const D3DLIGHT9 saved = light;
    plugins::LegacySceneMemory snapshot(*state, {}, 5, 12, false, &light);
    CheckValues(snapshot, expected, saved);
    // Canonicalize byte-backed host flags before exposing C++ bool fields.
#define MMS_LEGACY_ROOT_FIELD(reference, native, offset, type) \
    if constexpr (std::is_same_v<type, bool>) \
        Check(*(reinterpret_cast<const unsigned char*>(&snapshot.Root()) + offset) == (boolPattern != 0), \
              #reference " canonical bool");
#include "legacy_root_fields.inc"
#undef MMS_LEGACY_ROOT_FIELD
    Check(state->lightColor[0] == 99.f && state->optflag[0] == boolPattern, "capture changed source");
    auto& mutableView = const_cast<Reference&>(View(snapshot));
    const float oldX = mutableView.camera_pos.x;
    mutableView.camera_pos.x = 12345.f;
    Check(state->cameraPosX == oldX, "snapshot write escaped into source");
    mutableView.camera_pos.x = oldX;
    std::memset(state.get(), 0, sizeof(*state));
    state.reset();
    light = {};
    CheckValues(snapshot, expected, saved);
    Check(snapshot.Descriptor().sceneGeneration == 5 && snapshot.Descriptor().sceneRevision == 12,
          "snapshot provenance changed");
}
}
int main() {
    try {
        for (const unsigned pattern : {0u, 1u, 2u, 255u}) Exercise(pattern);
        auto source = std::make_unique<MMDAppState>();
        source->lightColor[0] = .8f;
        plugins::LegacySceneMemory omitted(*source, {}, 1, 2);
        const mmp::MMDLight9 zero{};
        Check(std::memcmp(&View(omitted).light, &zero, sizeof(zero)) == 0,
              "missing light synthesized from unrelated padding");
        std::cout << kScalarCount << " scalar mappings and complete light: reference readback, bool normalization, "
                     "source lifetime and write isolation passed (4 flag patterns)\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
