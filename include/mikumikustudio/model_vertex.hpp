#pragma once
#include <cstddef>
#include <cstdint>

namespace mikumikustudio::mdl {

// PMD vertex and vertex-morph records contain no pointers. Their ABI is
// therefore unchanged between the original x86 program and its x64 twin.
struct PmdVertex {
    float position[3];
    float normal[3];
    float uv[2];
    std::int16_t bone[2];
    std::int8_t weightPercent;
    std::uint8_t edgeDisabled;
};
static_assert(sizeof(PmdVertex) == 40, "PMD vertex ABI");

enum class PmxWeightType : std::uint8_t {
    bdef1 = 0,
    bdef2 = 1,
    bdef4 = 2,
    sdef = 3,
    qdef = 4,
};

// PMX uses a loader-local working vertex rather than retaining its variable
// length on-disk form. Additional UVs are stored component first:
// additionalUvByComponent[c][uv] is written as dst[8 + 4 * uv + c].
// PMX stores SDEF as C, R0, R1.  The loader keeps C unchanged and replaces
// R0/R1 with offsets from the weighted SDEF pivot, exactly as consumed by the
// x64 vertex worker.  This makes the persistent representation explicit
// without exposing its byte layout to skinning code.
struct PmxSdefData {
    float center[3];
    float r0Offset[3];
    float r1Offset[3];
};
static_assert(sizeof(PmxSdefData) == 36, "PMX SDEF working data ABI");

struct PmxVertex {
    float position[3];
    float normal[3];
    float uv[2];
    float additionalUvByComponent[4][4];
    PmxWeightType weightType;
    unsigned char weightTypePadding[3];
    std::int32_t bone[4];
    float weight[4];
    PmxSdefData sdef;
    float edgeScale;
    // Set after PMX vertex input is complete. The x64 common skinning tail
    // tests this marker to choose the PMX material-driven outline expansion.
    std::uint8_t hasPmxEdgeData;
    unsigned char workPadding[3];
    // These supply Z/W in a UV-morph base record. Their producer is pending
    // recovery, so the name deliberately makes no stronger claim.
    float uvMorphBaseZW[2];
    std::int32_t materialIndex;
};
static_assert(sizeof(PmxVertex) == 188, "PMX working vertex ABI");
static_assert(offsetof(PmxVertex, weightType) == 96, "PMX weight type");
static_assert(offsetof(PmxVertex, bone) == 100, "PMX bones");
static_assert(offsetof(PmxVertex, weight) == 116, "PMX weights");
static_assert(offsetof(PmxVertex, sdef) == 132, "PMX SDEF working data");
static_assert(offsetof(PmxVertex, sdef.center) == 132, "PMX SDEF center");
static_assert(offsetof(PmxVertex, sdef.r0Offset) == 144, "PMX SDEF R0 offset");
static_assert(offsetof(PmxVertex, sdef.r1Offset) == 156, "PMX SDEF R1 offset");
static_assert(offsetof(PmxVertex, edgeScale) == 168, "PMX edge scale");
static_assert(offsetof(PmxVertex, hasPmxEdgeData) == 172,
              "PMX edge data marker");
static_assert(offsetof(PmxVertex, uvMorphBaseZW) == 176, "PMX UV base ZW");
static_assert(offsetof(PmxVertex, materialIndex) == 184, "PMX material");

}  // namespace mikumikustudio::mdl
