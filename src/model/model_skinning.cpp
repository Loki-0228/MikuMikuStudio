#include "mikumikustudio/perf_timing.hpp"
#include "mikumikustudio/geometry_workers.hpp"
#include "mikumikustudio/gpu_model.hpp"
#include <xmmintrin.h>
#include "mikumikustudio/bind_vertices.hpp"
#include "mikumikustudio/skinning_backend.hpp"
#include "mikumikustudio/model_vertex_cache.hpp"
#include "mikumikustudio/outline_smooth_normals.hpp"
// ===========================================================================
// VA 0x004B0C50 / 0x004A9400 - per-frame model VB deformation
// ===========================================================================
// 0x4B0C50 restores and accumulates vertex morphs, locks model+8/model+12,
// and dispatches one of the 0x4A9400-family OpenMP skinning workers. This
// file closes the PMD path serially and the x64 PMX twin family in full:
// the five stride workers selected by the additional-UV count (x64
// 0x14011F3A0 / 0x140120D20 / 0x140122720 / 0x140124150 / 0x140125BF0),
// the per-frame PMX vertex/UV morph restore+apply pass that feeds them
// (x64 0x1400E1415..0x1400E2670), and the SDEF quaternion blend helper
// (x64 0x1400E2D20). The PMD arithmetic keeps its x87 __asm bit-parity
// branch; the PMX arithmetic follows the x64 SSE orderings, which is the
// behavior baseline for this port.
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <memory>
#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>

#include "mikumikustudio/affine_skinning.hpp"
#include "mikumikustudio/qdef_skinning.hpp"
#include "mikumikustudio/pmx21_morph.hpp"
#include "mikumikustudio/pmx21.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/display_preview.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/scene_sampling.hpp"
#include "mikumikustudio/bone_scale.hpp"

namespace mikumikustudio {
namespace {

// Porting-era VB dump under MIKUMIKUSTUDIO_VB_DUMP_DIR (CMake option
// MIKUMIKUSTUDIO_DIAG, default OFF); the OFF stub below keeps the call
// site valid and inlines away to nothing.
#ifdef MIKUMIKUSTUDIO_DIAG
bool ModelVbCaptureReady(char directory[MAX_PATH]) {
    const DWORD length = GetEnvironmentVariableA(
        "MIKUMIKUSTUDIO_VB_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return false;

    char stable[2]{};
    if (GetEnvironmentVariableA("MIKUMIKUSTUDIO_AB_STABLE_CAPTURE", stable,
                                sizeof(stable)) != 1 || stable[0] != '1')
        return true;

    char requireLine[2]{};
    const bool refreshed =
        GetEnvironmentVariableA("MIKUMIKUSTUDIO_AB_REQUIRE_LINE", requireLine,
                                sizeof(requireLine)) == 1 &&
        requireLine[0] == '1';
    char gate[MAX_PATH]{};
    std::snprintf(gate, sizeof(gate), "%s\\%s", directory,
                  refreshed ? "vb.capture.active" : "vb.capture.ready");
    const DWORD attributes = GetFileAttributesA(gate);
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

void WriteBytes(const char* path, const void* bytes, DWORD size) {
    HANDLE file = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(file, bytes, size, &written, nullptr);
    CloseHandle(file);
}

void DumpModelVertexBuffers(MMDApp* app, unsigned char* model,
                            const mdl::SkinnedVertexBase* mainVertices,
                            const mdl::EdgeVertex* edgeVertices,
                            std::uint32_t count,
                            std::uint32_t mainStride) {
    char directory[MAX_PATH]{};
    if (!ModelVbCaptureReady(directory))
        return;

    int slot = -1;
    // port diagnostic: bound = model-slot capacity (kModelSlotCount)
    for (int i = 0; i < kModelSlotCount; ++i) {
        if (app->ModelSlot(i) == model) {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return;

    // sized to the slot capacity: the old [100] let a slot >= 100 index past
    // the array (out-of-bounds InterlockedCompareExchange write)
    static LONG dumped[kModelSlotCount]{};
    if (InterlockedCompareExchange(&dumped[slot], 1, 0) != 0)
        return;

    CreateDirectoryA(directory, nullptr);
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\model.%03d.main.bin",
                  directory, slot);
    WriteBytes(path, mainVertices, mainStride * count);
    std::snprintf(path, sizeof(path), "%s\\model.%03d.edge.bin",
                  directory, slot);
    WriteBytes(path, edgeVertices, sizeof(*edgeVertices) * count);
    std::snprintf(path, sizeof(path), "%s\\model.%03d.meta.json",
                  directory, slot);
    char metadata[160]{};
    const mdl::ModelRecord& state = *mdl::Mdl(model);
    const int chars = std::snprintf(
        metadata, sizeof(metadata),
        "{\"schema\":1,\"slot\":%d,\"format\":%u,"
        "\"vertex_count\":%u,\"main_stride\":%u,\"edge_stride\":16}\n",
        slot, static_cast<unsigned>(state.physicsMode),
        count, mainStride);
    WriteBytes(path, metadata, static_cast<DWORD>(chars));
}
#else
inline void DumpModelVertexBuffers(MMDApp*, unsigned char*,
                                   const mdl::SkinnedVertexBase*,
                                   const mdl::EdgeVertex*, std::uint32_t,
                                   std::uint32_t) {}
#endif

// The skinning transforms, the weight blends and the SDEF quaternion blend
// live in mikumikustudio/affine_skinning.hpp together with the per-bone
// affine precomputation; this file keeps the model-record plumbing.
void TransformPosition(float out[3], const float in[3], const float* m) {
    affine::TransformPosition(out, in, m);
}

float EdgeComponent(float position, float normal, float amount) {
#if defined(_M_IX86)
    float result = 0.0f;
    __asm {
        fld dword ptr [normal]
        fmul dword ptr [amount]
        fadd dword ptr [position]
        fstp dword ptr [result]
    }
    return result;
#else
    return position + normal * amount;
#endif
}

// x64 fetches one matInit per referenced bone and only tests the sign of
// the index; a negative reference contributes an all-zero matrix, not an
// identity. The upper bound is a port-side guard against corrupt files -
// every loader-produced index is inside the table.
constexpr float kPmxZeroMatrix[16] = {
    0.0f, 0.0f, 0.0f, 0.0f,
    0.0f, 0.0f, 0.0f, 0.0f,
    0.0f, 0.0f, 0.0f, 0.0f,
    0.0f, 0.0f, 0.0f, 0.0f,
};

// Affine precomputation for a missing bone reference: rigid, identity stretch,
// the zero matrix's own inverse transpose, and the shader's missing-bone
// quaternion, so CPU and GPU agree even on corrupt files.
constexpr affine::BoneAux kMissingBoneAux = {
    {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f},
    {0.5f, 0.0f, 0.0f, 0.0f},
    0u,
};

affine::BoneRef PmxSkinBone(const mdl::BoneRecord* bones,
                            const affine::BoneAux* auxTable, int boneCount,
                            std::int32_t boneIndex) {
    if (boneIndex >= 0 && boneIndex < boneCount)
        return {bones[boneIndex].matInit, &auxTable[boneIndex]};
    return {kPmxZeroMatrix, &kMissingBoneAux};
}

// The affine_skinning SDEF kernels take their two D3DX entry points as
// parameters so the header stays D3DX-free; production injects the real ones
// (bit parity with the x64 original) and the tests inject the header's
// reference implementations.
void QuatFromMatrixD3dx(float out[4], const float matrix[16]) {
    d3dx::Get().quatFromMatrix(out,
                               reinterpret_cast<const d3dx::D3DXMATRIXF*>(matrix));
}

void MatrixFromQuaternionD3dx(float out[16], const float quaternion[4]) {
    d3dx::Get().matrixRotationQuaternion(
        reinterpret_cast<d3dx::D3DXMATRIXF*>(out), quaternion);
}

const affine::RotationOps kD3dxRotationOps = {QuatFromMatrixD3dx,
                                              MatrixFromQuaternionD3dx};

// Per-bone affine precomputation: polar factors, inverse-transpose normal
// matrix and the rigid test, computed once per bone per frame. The table is
// read-only inside the OpenMP loops and is a call-local allocation - no shared
// static cache.
void BuildPmxBoneAux(const mdl::BoneRecord* bones, int boneCount,
                     d3dx::Api& d3dxApi, std::vector<affine::BoneAux>& aux) {
    aux.resize(boneCount);
    for (int i = 0; i < boneCount; ++i) {
        float rotation[4];
        d3dxApi.quatFromMatrix(
            rotation, reinterpret_cast<const d3dx::D3DXMATRIXF*>(bones[i].matInit));
        affine::PrecomputeBone(bones[i].matInit, rotation, aux[i]);
    }
}

void BuildPmdBoneAux(const mdl::BoneRecord* bones, int boneCount,
                     std::vector<affine::BoneAux>& aux) {
    // PMD has no SDEF vertices, so no rotation quaternion is needed here.
    aux.resize(boneCount);
    for (int i = 0; i < boneCount; ++i)
        affine::PrecomputeBone(bones[i].matInit, nullptr, aux[i]);
}

void StoreSkinned(mdl::SkinnedVertexBase& destination,
                  const affine::Skinned& skinned) {
    std::memcpy(destination.position, skinned.position, sizeof(skinned.position));
    std::memcpy(destination.normal, skinned.normal, sizeof(skinned.normal));
}

// x64 PMX worker 0x14011F991: BDEF1 transforms position with the full
// matrix and normal without translation into the 32-byte base record. With
// bone scaling the normal runs through the per-bone inverse transpose and is
// normalized again (affine_skinning.hpp).
void SkinPmxBdef1(const mdl::PmxVertex& source,
                  const mdl::BoneRecord* bones,
                  const affine::BoneAux* auxTable, int boneCount,
                  mdl::SkinnedVertexBase& destination) {
    affine::Skinned skinned;
    affine::SkinBdef1(PmxSkinBone(bones, auxTable, boneCount, source.bone[0]),
                      source.position, source.normal, skinned);
    StoreSkinned(destination, skinned);
}

// x64 PMX worker 0x14011F513: BDEF2 uses bone 1 first with (1-weight),
// then adds bone 0 scaled by weight. affine::SkinBdef2 preserves that
// source order on the x64 path (and bit-exactly on the x87 path).
void SkinPmxBdef2(const mdl::PmxVertex& source,
                  const mdl::BoneRecord* bones,
                  const affine::BoneAux* auxTable, int boneCount,
                  mdl::SkinnedVertexBase& destination) {
    affine::Skinned skinned;
    affine::SkinBdef2(PmxSkinBone(bones, auxTable, boneCount, source.bone[0]),
                      PmxSkinBone(bones, auxTable, boneCount, source.bone[1]),
                      source.weight[0], source.position, source.normal, skinned);
    StoreSkinned(destination, skinned);
}

// x64 PMX worker 0x14011FB7F: BDEF4 retrieves all four matrices with the
// same negative-index zero fallback. The scalar chains are ordered
// differently for positions and normals in the original: the position
// accumulates bone 1 first and then bones 0, 2 and 3, while the normal
// starts from bone 0. Float addition does not associate, so both orders
// are spelled out in affine::SkinBdef4 instead of being hidden in one
// generic loop.
void SkinPmxBdef4(const mdl::PmxVertex& source,
                  const mdl::BoneRecord* bones,
                  const affine::BoneAux* auxTable, int boneCount,
                  mdl::SkinnedVertexBase& destination) {
    const affine::BoneRef refs[4] = {
        PmxSkinBone(bones, auxTable, boneCount, source.bone[0]),
        PmxSkinBone(bones, auxTable, boneCount, source.bone[1]),
        PmxSkinBone(bones, auxTable, boneCount, source.bone[2]),
        PmxSkinBone(bones, auxTable, boneCount, source.bone[3]),
    };
    affine::Skinned skinned;
    affine::SkinBdef4(refs, source.weight, source.position, source.normal,
                      skinned);
    StoreSkinned(destination, skinned);
}

// x64 PMX worker 0x140120285. The loader has already rebased R0/R1 onto the
// weighted SDEF midpoint, which makes the blend stable at the bind pose.
// For every component the original computes
//   Pc = M0(C)*w0 + M1(C)*(1-w0)            (full affine transforms)
//   U  = M0linear(R0)*w0 + M1linear(R1)*(1-w0)  (no translation)
//   center = ((U + Pc) + Pc) * 0.5          (exact x64 folding)
// and places the vertex at R * (position - C) + center, where R comes from
// D3DXQuaternionRotationMatrix on both bone matrices, the nlerp in
// affine::BlendSdefQuaternions, and D3DXMatrixRotationQuaternion - the very
// entry points the x64 imports, so even degenerate zero-matrix references
// produce identical bits. That exact path is kept verbatim for rigid bones;
// affine::SkinSdef switches to the polar rotation and the blended stretch as
// soon as one bone carries scaling or shear.
void SkinPmxSdef(const mdl::PmxVertex& source,
                 const mdl::BoneRecord* bones,
                 const affine::BoneAux* auxTable, int boneCount,
                 mdl::SkinnedVertexBase& destination) {
    affine::Skinned skinned;
    affine::SkinSdef(PmxSkinBone(bones, auxTable, boneCount, source.bone[0]),
                     PmxSkinBone(bones, auxTable, boneCount, source.bone[1]),
                     source.weight[0], source.position, source.normal,
                     source.sdef.center, source.sdef.r0Offset,
                     source.sdef.r1Offset, kD3dxRotationOps, skinned);
    StoreSkinned(destination, skinned);
}

// x64 PMX common tail 0x140120A01/0x140120A9C: both branches truncate the
// material's edge channels to 8 bits. The self-shadow render pass forces an
// opaque alpha word; the regular pass keeps the material's own edge alpha.
std::uint32_t PackPmxEdgeColor(const mdl::ModelMaterialRecord& material,
                               bool opaqueAlpha) {
    const auto channel = [](float value) -> std::uint32_t {
        return static_cast<std::uint8_t>(static_cast<std::int32_t>(
            value * 255.0f));
    };
    const std::uint32_t red = channel(material.edgeColor[0]);
    const std::uint32_t green = channel(material.edgeColor[1]);
    const std::uint32_t blue = channel(material.edgeColor[2]);
    const std::uint32_t alpha =
        opaqueAlpha ? 0xFFu : channel(material.edgeColor[3]);
    return (alpha << 24) | (red << 16) | (green << 8) | blue;
}

// The x64 worker ladder uses a 32-byte base record plus one contiguous
// float4 for every PMX additional UV set, transposed out of the loader's
// component-first source storage.
template <std::size_t AdditionalUvCount>
void CopyPmxAdditionalUvs(const mdl::PmxVertex& source,
                          mdl::SkinnedVertex<AdditionalUvCount>& destination) {
    destination.base.uv[0] = source.uv[0];
    destination.base.uv[1] = source.uv[1];
    if constexpr (AdditionalUvCount > 0) {
        for (std::size_t uv = 0; uv < AdditionalUvCount; ++uv)
            for (std::size_t component = 0; component < 4; ++component)
                destination.additionalUv[uv][component] =
                    source.additionalUvByComponent[component][uv];
    }
}

// One PMX morph's vertex/UV contribution (the x64 direct ladder at
// 0x1400E2030..0x1400E2659; group references 0x1400E1870 reuse it with the
// group weight folded in after the morph value, one multiply at a time).
// Bone (2) and material (8) morphs live in ModelApplyMorphs instead.
bool VertexPreparationCancelled(const std::atomic<bool>* stopping, unsigned entry) {
    return stopping && entry % 4096 == 0 && stopping->load(std::memory_order_relaxed);
}

void AccumPmxVertexMorph(mdl::PmxVertex* vertices,
                         std::uint32_t firstVertex, std::uint32_t lastVertex,
                         const mdl::MorphRecord& morph, float value,
                         float groupWeight, const std::atomic<bool>* stopping, MorphVertexChanges* changes) {
    if (morph.type == 1) {
        const int count = morph.offsetCount;
        for (int k = 0; k < count; ++k) {
            if (VertexPreparationCancelled(stopping, k)) return;
            const mdl::PmdVertexMorphEntry& entry = morph.vertexEntries[k];
            // Deliberate hardening: the original code multiplies the file-supplied
            // vertex index directly by the vertex stride and writes through the result
            // (verified at 0x1400C204A and 0x1400C205D) without checking it against
            // the model's vertex count, so a corrupt entry overwrites adjacent
            // model memory. This port drops such an entry.
            // Defect MB-05.
            if (entry.vertexIndex < firstVertex || entry.vertexIndex >= lastVertex)
                continue;
            if (changes) changes->Mark(entry.vertexIndex);
            mdl::PmxVertex& vertex = vertices[entry.vertexIndex];
            vertex.position[0] += entry.offset[0] * value * groupWeight;
            vertex.position[1] += entry.offset[1] * value * groupWeight;
            vertex.position[2] += entry.offset[2] * value * groupWeight;
        }
        return;
    }
    if (morph.type < 3 || morph.type > 7)
        return;
    const int family = morph.type - 3;
    const int count = morph.uvCounts[family];
    const mdl::PmxUvMorphEntry* entries = morph.uvEntries[family];
    for (int k = 0; k < count; ++k) {
        if (VertexPreparationCancelled(stopping, k)) return;
        const mdl::PmxUvMorphEntry& entry = entries[k];
        // Deliberate hardening: the original indexes the vertex array with this
        // file-supplied index without bounds checking (verified at 0x1400C204A and
        // 0x1400C205D for the vertex ladder); this record is signed, so negative
        // values are unchecked as well. The port drops the entry.
        // Defect MB-05.
        if (entry.vertexIndex < 0 ||
            static_cast<std::uint32_t>(entry.vertexIndex) < firstVertex ||
            static_cast<std::uint32_t>(entry.vertexIndex) >= lastVertex)
            continue;
        if (changes) changes->Mark(static_cast<unsigned>(entry.vertexIndex));
        mdl::PmxVertex& vertex = vertices[entry.vertexIndex];
        if (family == 0) {
            vertex.uv[0] += entry.offset[0] * value * groupWeight;
            vertex.uv[1] += entry.offset[1] * value * groupWeight;
        } else {
            for (int component = 0; component < 4; ++component)
                vertex.additionalUvByComponent[component][family - 1] +=
                    entry.offset[component] * value * groupWeight;
        }
    }
}

// 0x1400E1415..0x1400E17E8 plus 0x1400E17FE..0x1400E2670: the PMX twin of
// the PMD morph pass. Morph zero's aggregated position table and the five
// flattened UV base tables restore every morph-targeted component first,
// then each morph (including morph zero - unlike PMD) accumulates its
// weighted offsets; group morphs scale the vertex/UV morphs they reference.
struct VertexMorphSource {
    const mdl::PmdVertexMorphEntry* base = nullptr;
    std::uint32_t baseCount = 0;
    mdl::PmxUvMorphTables uv{};
    mdl::PmxUvMorphCounts uvCounts{};
    const mdl::MorphRecord* morphs = nullptr;
    int morphCount = 0;
    MorphVertexChanges* changes = nullptr;
};

VertexMorphSource LiveVertexMorphs(const mdl::ModelRecord& model, bool pmx) {
    VertexMorphSource source{model.morph0Table, model.morph0Count, {}, {},
                             model.morphs, static_cast<int>(model.morphCount)};
    if (pmx) {
        source.uv = model.uvMorphTables;
        source.uvCounts = model.uvMorphCounts;
    }
    return source;
}

void ApplyPmxVertexMorphRange(mdl::PmxVertex* vertices, const VertexMorphSource& source,
                              std::uint32_t firstVertex, std::uint32_t lastVertex,
                              const std::atomic<bool>* stopping = nullptr) {
    const auto* morphs = source.morphs;
    if (!morphs || !vertices) return;

    const auto* base = source.base;
    const auto baseCount = source.baseCount;
    if (base != nullptr) {
        for (std::uint32_t i = 0; i < baseCount; ++i) {
            if (VertexPreparationCancelled(stopping, i)) return;
            // Deliberate hardening: the original code multiplies this base-table index by
            // the vertex stride with no bounds check (verified at 0x1400C204A and
            // 0x1400C205D), then writes the restored position through the resulting
            // offset. This port drops the entry.
            // Defect MB-05.
            if (base[i].vertexIndex < firstVertex || base[i].vertexIndex >= lastVertex)
                continue;
            if (source.changes) source.changes->Mark(base[i].vertexIndex);
            mdl::PmxVertex& vertex = vertices[base[i].vertexIndex];
            vertex.position[0] = base[i].offset[0];
            vertex.position[1] = base[i].offset[1];
            vertex.position[2] = base[i].offset[2];
        }
    }

    for (int family = 0; family < 5; ++family) {
        const auto* entries = source.uv.byFamily[family];
        const auto count = source.uvCounts.byFamily[family];
        if (entries == nullptr || count <= 0)
            continue;
        for (int i = 0; i < count; ++i) {
            if (VertexPreparationCancelled(stopping, i)) return;
            // Deliberate hardening: this reuses the same unbounded
            // vertex index supplied by the file, as in the base table above (verified at
            // 0x1400C204A and 0x1400C205D); this record is signed, so negative
            // values are likewise unchecked. The port drops the entry.
            // Defect MB-05.
            if (entries[i].vertexIndex < 0 ||
                static_cast<std::uint32_t>(entries[i].vertexIndex) < firstVertex ||
                static_cast<std::uint32_t>(entries[i].vertexIndex) >=
                    lastVertex)
                continue;
            if (source.changes) source.changes->Mark(static_cast<unsigned>(entries[i].vertexIndex));
            mdl::PmxVertex& vertex = vertices[entries[i].vertexIndex];
            if (family == 0) {
                vertex.uv[0] = entries[i].offset[0];
                vertex.uv[1] = entries[i].offset[1];
            } else {
                for (int component = 0; component < 4; ++component)
                    vertex.additionalUvByComponent[component][family - 1] =
                        entries[i].offset[component];
            }
        }
    }

    const int morphCount = source.morphCount;
    const pmx21::MorphWeights weights(morphs, morphCount);
    for (int i = 0; i < morphCount; ++i) {
        if (VertexPreparationCancelled(stopping, i)) return;
        const mdl::MorphRecord& morph = morphs[i];
        const float weight = weights.Get(i, morph.value);
        if (weight == 0.0f)
            continue;
        if (morph.type != 0) {
            AccumPmxVertexMorph(vertices, firstVertex, lastVertex, morph, weight, 1.0f, stopping, source.changes);
            continue;
        }
        const int groupCount = morph.groupCount;
        for (int k = 0; k < groupCount; ++k) {
            if (VertexPreparationCancelled(stopping, k)) return;
            const mdl::PmxGroupMorphEntry& ref = morph.groupEntries[k];
            // Deliberately hardened: the original shifts this group reference's
            // morph index into the morph stride and dereferences it (verified at
            // 0x1400C187C, 0x1400C1884 and 0x1400C1888) with no check at all
            // against the morph count, not even a negative one. The port drops
            // the reference, consistent with the gate ModelApplyMorphs already
            // applies to the same field.
            // Defect MB-06.
            if (ref.morphIndex < 0 || ref.morphIndex >= morphCount)
                continue;
            AccumPmxVertexMorph(vertices, firstVertex, lastVertex, morphs[ref.morphIndex],
                                weight, ref.weight, stopping, source.changes);
        }
    }
}

void ApplyPmxVertexMorphs(unsigned char* model, MorphVertexChanges* changes = nullptr) {
    MMD_PERF_SCOPE(Morph);
    const auto& record = *mdl::Mdl(model);
    const std::uint32_t vertexCount = record.vertexCount;
    std::uint64_t restoreCount = mdl::BaseVertexMorphCount(model);
    for (const auto count : mdl::UvMorphCounts(model).byFamily)
        if (count > 0) restoreCount += count;
    if (restoreCount == 0) {
        if (changes) changes->ResetEmpty(vertexCount);
        return;
    }
    auto source = LiveVertexMorphs(record, true);
    if (changes) {
        changes->Reset(vertexCount, restoreCount);
        if (changes->Sparse()) source.changes=changes;
    }
    if (!record.pmxVertices || !source.morphs) return;
    // Each vertex belongs to one worker. Duplicate entries and overlapping
    // group morphs retain their original accumulation order within that worker.
    // Tables are read-only; all writes stay inside the assigned vertex range.
#pragma omp parallel if(vertexCount >= 32768 && restoreCount >= 16384) num_threads(GeometryWorkerCount())
    {
#ifdef _OPENMP
        const unsigned workers = omp_get_num_threads(), worker = omp_get_thread_num();
        // Assign complete mask words to workers. Two adjacent ranges must
        // never perform a read-modify-write on the same mask word.
        const auto boundary = [&](unsigned part) -> std::uint32_t {
            if (part==workers) return vertexCount;
            const auto index=static_cast<std::uint32_t>(std::uint64_t(vertexCount)*part/workers);
            return source.changes ? index & ~31u : index;
        };
        ApplyPmxVertexMorphRange(record.pmxVertices, source, boundary(worker), boundary(worker+1));
#else
        ApplyPmxVertexMorphRange(record.pmxVertices, source, 0, vertexCount);
#endif
    }
}

// 0x4B0C74..0x4B0CE9 and 0x4B1C9C..0x4B1D8B.  PMD morph zero is
// the base table; all following morphs contain offsets indexed through it.
void ApplyPmdVertexMorphs(mdl::PmdVertex* vertices, std::uint32_t vertexCount,
                            const VertexMorphSource& source,
                            const std::atomic<bool>* stopping = nullptr) {
    const auto* base = source.base;
    const auto baseCount = source.baseCount;
    if (vertices == nullptr || base == nullptr)
        return;

    for (std::uint32_t i = 0; i < baseCount; ++i) {
        if (VertexPreparationCancelled(stopping, i)) return;
        const mdl::PmdVertexMorphEntry& entry = base[i];
        // Deliberate hardening: the original writes the restored position
        // through an unbounded index taken from the file (verified at
        // 0x1400C204A and 0x1400C205D). This port drops the entry.
        // Defect MB-05.
        if (entry.vertexIndex >= vertexCount)
            continue;
        if (source.changes) source.changes->Mark(entry.vertexIndex);
        mdl::PmdVertex& vertex = vertices[entry.vertexIndex];
        vertex.position[0] = entry.offset[0];
        vertex.position[1] = entry.offset[1];
        vertex.position[2] = entry.offset[2];
    }

    const auto* morphs = source.morphs;
    const int morphCount = source.morphCount;
    if (morphs == nullptr || morphCount <= 1)
        return;
    for (int i = 1; i < morphCount; ++i) {
        if (VertexPreparationCancelled(stopping, i)) return;
        const auto* morph = &morphs[i];
        const float weight = morph->value;
        if (weight == 0.0f)
            continue;
        auto* entries = morph->vertexEntries;
        const std::uint32_t count = morph->offsetCount;
        if (entries == nullptr)
            continue;
        for (std::uint32_t k = 0; k < count; ++k) {
            if (VertexPreparationCancelled(stopping, k)) return;
            const mdl::PmdVertexMorphEntry& entry = entries[k];
            // Deliberate hardening: the same unbounded file-supplied index as the
            // base table above (verified at 0x1400C204A and 0x1400C205D), reached
            // here through the PMD base-remap table. The port drops the entry.
            // Defect MB-05.
            if (entry.vertexIndex >= vertexCount)
                continue;
            if (source.changes) source.changes->Mark(entry.vertexIndex);
            mdl::PmdVertex& vertex = vertices[entry.vertexIndex];
            vertex.position[0] += entry.offset[0] * weight;
            vertex.position[1] += entry.offset[1] * weight;
            vertex.position[2] += entry.offset[2] * weight;
        }
    }
}

void ApplyPmdVertexMorphs(unsigned char* model, MorphVertexChanges* changes = nullptr) {
    MMD_PERF_SCOPE(Morph);
    const auto& record = *mdl::Mdl(model);
    auto source = LiveVertexMorphs(record, false);
    if (changes) {
        changes->Reset(record.vertexCount, source.baseCount);
        if (changes->Sparse()) source.changes=changes;
    }
    ApplyPmdVertexMorphs(record.rawVertices, record.vertexCount, source);
}

constexpr double kOutlineDistanceUnit = 0.00004500000068219379;
double OutlineFovMultiplier(float fovDegrees) noexcept {
    return static_cast<double>(fovDegrees) * 0.6000000238418579 + 1.0;
}

GpuOutlineView OutlineView(MMDApp& app, bool orthographic) noexcept {
    return {app.ViewOffsetX(), app.ViewOffsetY(), app.CameraDistance(), app.CameraFov(), orthographic};
}

} // namespace

GpuOutlineAnchor GpuOutlineAnchor::Capture(const unsigned char* model) noexcept {
    GpuOutlineAnchor anchor;
    if (!model) return anchor;
    const mdl::ModelRecord& record = *mdl::Mdl(model);
    anchor.edgeScale = record.edgeScale;
    const auto* bones = display_preview::Bones(record);
    if (bones && record.boneCount) {
        const auto& bone = bones[record.boneCount > 1 ? 1 : 0];
        TransformPosition(anchor.point, bone.position, bone.matInit);
    }
    return anchor;
}

float GpuOutlineAnchor::Distance(const float frameWorld[16], const GpuOutlineView& view) const noexcept {
    const double fov = OutlineFovMultiplier(view.fovDegrees);
    if (view.orthographic) {
        const double factor = kOutlineDistanceUnit * fov * static_cast<double>(edgeScale);
        return static_cast<float>(std::fabs(static_cast<double>(view.distance)) * factor);
    }
    float worldPoint[3];
    TransformPosition(worldPoint, point, frameWorld);
    // frameWorld already translates by the orbit target and rotates the scene.
    // Use the eye from SetupFrameWorldTransform's fixed look-at view, in that
    // same space. CameraPosition() is the target before this transformation;
    // subtracting it again makes close-up outlines much too thick.
    // MMD 9.26: 0x14002A213..0x14002A247 passes view X/Y and camera distance
    // to the common PMD/PMX edge worker at 0x1400C1390.
    const double dx = static_cast<double>(worldPoint[0] - view.offsetX);
    const double dy = static_cast<double>(worldPoint[1] - view.offsetY);
    const double dz = static_cast<double>(worldPoint[2] - view.distance);
    const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    return static_cast<float>(distance * kOutlineDistanceUnit * fov * static_cast<double>(edgeScale));
}

namespace {

float OutlineDistanceForVertex(const model_vertex_cache::OutlineCamera& camera,
                               const float position[3]) noexcept {
    if (!camera.perVertexCamera) return camera.fallbackDistance;
    const float dx = position[0] - camera.position[0];
    const float dy = position[1] - camera.position[1];
    const float dz = position[2] - camera.position[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz) * camera.fovFactor;
}

model_vertex_cache::OutlineCamera ResolveOutlineCamera(MMDApp* app, unsigned char* model,
                                                       const float frameWorld[16]) {
    model_vertex_cache::OutlineCamera camera{};
    const auto anchor = GpuOutlineAnchor::Capture(model);
    const auto view = OutlineView(*app, app->CameraPerspective() != 0);
    camera.fovFactor = static_cast<float>(kOutlineDistanceUnit * OutlineFovMultiplier(view.fovDegrees) *
                                         static_cast<double>(anchor.edgeScale));
    camera.fallbackDistance = anchor.Distance(frameWorld, view);
    if (view.orthographic) return camera;
    const bool recording = app->RecordingWindow() != nullptr &&
        (app->FrameStepPlayback() != 0 || app->state.recordPlaybackStartPending != 0);
    const bool cameraView = recording || app->CameraMode() != 0 || app->state.followCameraEnabled != 0;
    const bool relativeEye = cameraView && app->CameraParentModel() >= 0 &&
        app->CameraAttachmentTransformSuppressed() == 0;
    const double eye[3] = {
        static_cast<double>(relativeEye ? app->CameraPositionX() : app->ViewOffsetX()),
        static_cast<double>(relativeEye ? app->CameraPositionY() : app->ViewOffsetY()),
        static_cast<double>(relativeEye ? app->CameraPositionZ() : app->CameraDistance()),
    };
    const double d[3] = {
        eye[0] - static_cast<double>(frameWorld[12]),
        eye[1] - static_cast<double>(frameWorld[13]),
        eye[2] - static_cast<double>(frameWorld[14]),
    };
    const double a[3] = {frameWorld[0], frameWorld[1], frameWorld[2]};
    const double b[3] = {frameWorld[4], frameWorld[5], frameWorld[6]};
    const double c[3] = {frameWorld[8], frameWorld[9], frameWorld[10]};
    const double bc[3] = {b[1] * c[2] - b[2] * c[1], b[2] * c[0] - b[0] * c[2], b[0] * c[1] - b[1] * c[0]};
    const double ca[3] = {c[1] * a[2] - c[2] * a[1], c[2] * a[0] - c[0] * a[2], c[0] * a[1] - c[1] * a[0]};
    const double ab[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    const double det = a[0] * bc[0] + a[1] * bc[1] + a[2] * bc[2];
    const double norm2 = (a[0] * a[0] + a[1] * a[1] + a[2] * a[2]) *
                         (b[0] * b[0] + b[1] * b[1] + b[2] * b[2]) *
                         (c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
    if (det * det > 1e-12 * norm2) {
        camera.position[0] = static_cast<float>((d[0] * bc[0] + d[1] * bc[1] + d[2] * bc[2]) / det);
        camera.position[1] = static_cast<float>((d[0] * ca[0] + d[1] * ca[1] + d[2] * ca[2]) / det);
        camera.position[2] = static_cast<float>((d[0] * ab[0] + d[1] * ab[1] + d[2] * ab[2]) / det);
        camera.perVertexCamera = true;
    }
    return camera;
}

void SkinPmd(unsigned char* model, const mdl::BoneRecord* bones,
             const model_vertex_cache::OutlineCamera& outlineCamera,
             const std::vector<affine::BoneAux>& auxTable,
             mdl::EdgeVertex* edgeVertices,
             mdl::SkinnedVertexBase* mainVertices,
             const mdl::PmdVertex* posed = nullptr,
             const outline_smooth_normals::Table* smooth = nullptr) {
    MMD_PERF_SCOPE(Skin);
    const mdl::ModelRecord& record = *mdl::Mdl(model);
    const std::uint32_t vertexCount = record.vertexCount;
    const auto* vertices = posed ? posed : record.rawVertices;
    const int boneCount = record.boneCount;
    const affine::BoneAux* aux = auxTable.data();
    if (vertices == nullptr || bones == nullptr)
        return;

    // MMD 926's zero-UV worker also parallelizes PMD (0x14011F536).
    // Each worker writes only its vertex; keep small meshes serial to avoid
    // paying a thread-team cost for a few thousand cheap two-bone blends.
#pragma omp parallel for schedule(static) if(vertexCount >= 16384) num_threads(GeometryWorkerCount())
    for (std::int64_t i = 0; i < static_cast<std::int64_t>(vertexCount); ++i) {
        const mdl::PmdVertex& src = vertices[i];
        mdl::SkinnedVertexBase& main = mainVertices[i];
        mdl::EdgeVertex& edge = edgeVertices[i];
        const int bone0 = src.bone[0];
        const int bone1 = src.bone[1];
        const float weight0 = static_cast<float>(
            src.weightPercent) * 0.009999999776482582f;
        affine::Skinned skinned;
        affine::SkinBdef2(PmxSkinBone(bones, aux, boneCount, bone0),
                          PmxSkinBone(bones, aux, boneCount, bone1), weight0,
                          src.position, src.normal, skinned);
        StoreSkinned(main, skinned);
        main.uv[0] = src.uv[0];
        main.uv[1] = src.uv[1];

        float edgeNormal[3] = {main.normal[0], main.normal[1], main.normal[2]};
        if (smooth && src.edgeDisabled == 0 &&
            static_cast<std::size_t>(i) < smooth->hasSmooth.size() &&
            smooth->hasSmooth[static_cast<std::size_t>(i)]) {
            affine::Skinned smoothSkinned;
            affine::SkinBdef2(PmxSkinBone(bones, aux, boneCount, bone0),
                              PmxSkinBone(bones, aux, boneCount, bone1), weight0,
                              src.position, smooth->normals[static_cast<std::size_t>(i)].data(),
                              smoothSkinned);
            std::memcpy(edgeNormal, smoothSkinned.normal, sizeof(edgeNormal));
        }
        const float amount = src.edgeDisabled != 0
            ? -0.004999999888241291f
            : OutlineDistanceForVertex(outlineCamera, main.position);
        edge.position[0] = EdgeComponent(main.position[0], edgeNormal[0], amount);
        edge.position[1] = EdgeComponent(main.position[1], edgeNormal[1], amount);
        edge.position[2] = EdgeComponent(main.position[2], edgeNormal[2], amount);
        // edge.diffuse is the load-time 0xFF000000 and is intentionally retained.
    }
}

// The x64 stride workers share one per-vertex shape: dispatch on the weight
// type (the full profile adds dual-quaternion skinning for QDEF; unknown
// types retain the legacy fallback), then copy UVs, pack the edge color and expand the
// outline. The vertex marker at +172 picks between the material-driven
// expansion normal * frame scale * vertex scale * material size and the
// fixed 0.005 shrink.
template <std::size_t AdditionalUvCount>
void SkinPmx(unsigned char* model, const mdl::BoneRecord* bones,
             const model_vertex_cache::OutlineCamera& outlineCamera, bool opaqueEdge,
             const std::vector<affine::BoneAux>& auxTable,
             mdl::EdgeVertex* edgeVertices,
             mdl::SkinnedVertex<AdditionalUvCount>* mainVertices,
             const mdl::PmxVertex* posed = nullptr,
             const outline_smooth_normals::Table* smooth = nullptr) {
    MMD_PERF_SCOPE(Skin);
    const mdl::ModelRecord& record = *mdl::Mdl(model);
    const std::uint32_t vertexCount = record.vertexCount;
    const mdl::PmxVertex* vertices = posed ? posed : record.pmxVertices;
    const mdl::ModelMaterialRecord* materials = mdl::Materials(model);
    const int boneCount = static_cast<int>(record.boneCount);
    const affine::BoneAux* aux = auxTable.data();
    if (vertices == nullptr || bones == nullptr || materials == nullptr)
        return;

    // Material morphs have already run for this frame. Pack each material's
    // outline colour once, instead of repeating four float conversions for
    // every vertex. Keep the size separate so the expansion's multiply order
    // and the shadow pass's forced alpha stay exactly the same.
    struct EdgeMaterial { std::uint32_t color; float size; };
    thread_local std::vector<EdgeMaterial> edgeMaterials;
    edgeMaterials.resize(record.materialCount);
    for (std::size_t i = 0; i < edgeMaterials.size(); ++i)
        edgeMaterials[i] = {PackPmxEdgeColor(materials[i], opaqueEdge),
                            materials[i].edgeSize};
    const EdgeMaterial* edges = edgeMaterials.data();

    // x64 forks the stride workers through VCOMP90 (_vcomp_for_static_simple_
    // init/end): the per-vertex loop is the original's default-schedule
    // parallel region. MSVC /openmp (OpenMP 2.0) only accepts signed loop
    // indexes, so this is one signed index where the port kept unsigned.
#pragma omp parallel for schedule(static) if(vertexCount >= 16384) num_threads(GeometryWorkerCount())
    for (int i = 0; i < static_cast<int>(vertexCount); ++i) {
        const mdl::PmxVertex& source = vertices[i];
        mdl::SkinnedVertex<AdditionalUvCount>& main = mainVertices[i];
        mdl::EdgeVertex& edge = edgeVertices[i];
        // Compute into stack registers first to avoid reading back from
        // Write-Combined (WC) D3D9 vertex buffer memory when building edge.
        std::decay_t<decltype(main.base)> base{};
        switch (source.weightType) {
        case mdl::PmxWeightType::bdef2:
            SkinPmxBdef2(source, bones, aux, boneCount, base);
            break;
        case mdl::PmxWeightType::bdef1:
            SkinPmxBdef1(source, bones, aux, boneCount, base);
            break;
        case mdl::PmxWeightType::bdef4:
            SkinPmxBdef4(source, bones, aux, boneCount, base);
            break;
        case mdl::PmxWeightType::sdef:
            SkinPmxSdef(source, bones, aux, boneCount, base);
            break;
        case mdl::PmxWeightType::qdef:
            affine::SkinQdef(source.position, source.normal, source.bone, source.weight,
                boneCount, [bones](int b) { return bones[b].matInit; }, aux,
                base.position, base.normal);
            std::memcpy(base.uv, source.uv, sizeof source.uv);
            break;
        default:
            break;
        }
        main.base = base;
        CopyPmxAdditionalUvs(source, main);

        const EdgeMaterial& material = edges[source.materialIndex];
        edge.diffuse = material.color;
        if (source.hasPmxEdgeData == 0) {
            for (int component = 0; component < 3; ++component)
                edge.position[component] =
                    base.position[component] -
                    base.normal[component] * 0.004999999888241291f;
        } else {
            float edgeNormal[3] = {base.normal[0], base.normal[1], base.normal[2]};
            if (smooth && static_cast<std::size_t>(i) < smooth->hasSmooth.size() &&
                smooth->hasSmooth[static_cast<std::size_t>(i)]) {
                mdl::PmxVertex smoothSrc = source;
                std::memcpy(smoothSrc.normal, smooth->normals[static_cast<std::size_t>(i)].data(), 12);
                std::decay_t<decltype(main.base)> smoothBase{};
                switch (smoothSrc.weightType) {
                case mdl::PmxWeightType::bdef2:
                    SkinPmxBdef2(smoothSrc, bones, aux, boneCount, smoothBase);
                    break;
                case mdl::PmxWeightType::bdef1:
                    SkinPmxBdef1(smoothSrc, bones, aux, boneCount, smoothBase);
                    break;
                case mdl::PmxWeightType::bdef4:
                    SkinPmxBdef4(smoothSrc, bones, aux, boneCount, smoothBase);
                    break;
                case mdl::PmxWeightType::sdef:
                    SkinPmxSdef(smoothSrc, bones, aux, boneCount, smoothBase);
                    break;
                case mdl::PmxWeightType::qdef:
                    affine::SkinQdef(smoothSrc.position, smoothSrc.normal, smoothSrc.bone, smoothSrc.weight,
                        boneCount, [bones](int b) { return bones[b].matInit; }, aux,
                        smoothBase.position, smoothBase.normal);
                    break;
                default:
                    std::memcpy(smoothBase.normal, base.normal, sizeof(smoothBase.normal));
                    break;
                }
                std::memcpy(edgeNormal, smoothBase.normal, sizeof(edgeNormal));
            }
            const float vertexEdgeDistance = OutlineDistanceForVertex(outlineCamera, base.position);
            for (int component = 0; component < 3; ++component) {
                float amount = vertexEdgeDistance * edgeNormal[component];
                amount *= source.edgeScale;
                amount *= material.size;
                edge.position[component] =
                    base.position[component] + amount;
            }
        }
    }
}

// x64 0x1400E2A5F..0x1400E2CEC: the PMX branch locks the main buffer with
// 32 + 16 * additionalUvCount bytes per vertex and the edge buffer with 16,
// then dispatches the stride worker selected by the additional-UV count.
// A count above four matches no worker and the original leaves both
// buffers untouched that frame. The frame edge scale is the same
// camera-distance value the PMD path uses (x64 computes it once for both).
bool UpdatePmxModelVertexBuffers(MMDApp* app, unsigned char* model,
                                 const float frameWorld[16]) {
    mdl::ModelRecord& state = *mdl::Mdl(model);
    ApplyPmxVertexMorphs(model);

    const unsigned int additionalUv = state.pmxAdditionalUvCount;
    if (additionalUv > 4)
        return false;
    auto* mainVb = mdl::ResourceAs<IDirect3DVertexBuffer9>(
        state.vertexBuffer);
    auto* edgeVb = mdl::ResourceAs<IDirect3DVertexBuffer9>(
        state.vertexBuffer2);
    if (mainVb == nullptr || edgeVb == nullptr)
        return false;
    d3dx::Api& d3dxApi = d3dx::Get();
    if (!d3dxApi.Load() || d3dxApi.quatFromMatrix == nullptr ||
        d3dxApi.matrixRotationQuaternion == nullptr)
        return false;

    const UINT count = state.vertexCount;
    const UINT stride = 32 + 16 * additionalUv;
    mdl::SkinnedVertexBase* mainVertices = nullptr;
    mdl::EdgeVertex* edgeVertices = nullptr;
    if (FAILED(mainVb->Lock(0, stride * count,
                            reinterpret_cast<void**>(&mainVertices), 0)))
        return false;
    if (FAILED(edgeVb->Lock(0, 16 * count,
                            reinterpret_cast<void**>(&edgeVertices), 0))) {
        mainVb->Unlock();
        return false;
    }

    // One precomputation per bone per frame (polar factors, inverse
    // transpose, rigid test); the per-vertex workers only read it.
    thread_local std::vector<affine::BoneAux> auxTable;
    const auto* bones = display_preview::Bones(state);
    BuildPmxBoneAux(bones, static_cast<int>(state.boneCount), d3dxApi, auxTable);
    const auto outlineCamera = ResolveOutlineCamera(app, model, frameWorld);
    const bool opaqueEdge = app->state.selfShadowEnabled != 0;
    const auto smoothTable = app->antialiasing.silhouetteHullEnabled
        ? outline_smooth_normals::ForModel(state) : std::shared_ptr<const outline_smooth_normals::Table>{};
    const auto* smooth = smoothTable.get();
    switch (additionalUv) {
    case 0:
        SkinPmx<0>(model, bones, outlineCamera, opaqueEdge, auxTable, edgeVertices,
                   reinterpret_cast<mdl::SkinnedVertex<0>*>(mainVertices), nullptr, smooth);
        break;
    case 1:
        SkinPmx<1>(model, bones, outlineCamera, opaqueEdge, auxTable, edgeVertices,
                   reinterpret_cast<mdl::SkinnedVertex<1>*>(mainVertices), nullptr, smooth);
        break;
    case 2:
        SkinPmx<2>(model, bones, outlineCamera, opaqueEdge, auxTable, edgeVertices,
                   reinterpret_cast<mdl::SkinnedVertex<2>*>(mainVertices), nullptr, smooth);
        break;
    case 3:
        SkinPmx<3>(model, bones, outlineCamera, opaqueEdge, auxTable, edgeVertices,
                   reinterpret_cast<mdl::SkinnedVertex<3>*>(mainVertices), nullptr, smooth);
        break;
    default:
        SkinPmx<4>(model, bones, outlineCamera, opaqueEdge, auxTable, edgeVertices,
                   reinterpret_cast<mdl::SkinnedVertex<4>*>(mainVertices), nullptr, smooth);
        break;
    }
    pmx21::WriteSoftVertices(model, mainVertices, stride, edgeVertices, outlineCamera.fallbackDistance);
    DumpModelVertexBuffers(app, model, mainVertices, edgeVertices, count,
                           stride);
    model_vertex_cache::RememberCpuBody(model, mainVertices, count, stride);
    mainVb->Unlock();
    edgeVb->Unlock();
    return true;
}

bool UpdateCachedOutline(MMDApp* app, unsigned char* model, const model_vertex_cache::OutlineCamera& outlineCamera,
                         const model_vertex_cache::OutlineVertex* body, std::size_t count) {
    const auto& state = *mdl::Mdl(model);
    if (count != state.vertexCount || !state.vertexBuffer2) return false;
    const bool pmx = state.physicsMode == 2;
    struct EdgeMaterial { std::uint32_t color; float size; };
    thread_local std::vector<EdgeMaterial> materials;
    if (pmx) {
        if (!state.pmxVertices || !state.materials) return false;
        materials.resize(state.materialCount);
        for (unsigned i = 0; i < state.materialCount; ++i)
            materials[i] = {PackPmxEdgeColor(mdl::Materials(model)[i], app->state.selfShadowEnabled != 0),
                            mdl::Materials(model)[i].edgeSize};
    } else if (!state.rawVertices) return false;
    auto* buffer = static_cast<IDirect3DVertexBuffer9*>(state.vertexBuffer2);
    mdl::EdgeVertex* edges = nullptr;
    if (FAILED(buffer->Lock(0, UINT(count * sizeof(mdl::EdgeVertex)), reinterpret_cast<void**>(&edges), 0)))
        return false;
    // Match the complete CPU worker's operation order. The retained positions
    // and normals were copied before that worker unlocked its output; this
    // path never maps or reads the main D3D9 vertex buffer.
    const EdgeMaterial* materialData = materials.data();
#pragma omp parallel for schedule(static) if(count >= 16384) num_threads(GeometryWorkerCount())
    for (std::int64_t i = 0; i < std::int64_t(count); ++i) {
        const auto& main = body[i]; auto& edge = edges[i];
        const float distance = OutlineDistanceForVertex(outlineCamera, main.position);
        if (pmx) {
            const auto& material = materialData[main.material & 0x7fffffffu];
            edge.diffuse = material.color;
            for (int c = 0; c < 3; ++c) {
                if (main.material & 0x80000000u)
                    edge.position[c] = main.position[c] - main.normal[c] * 0.004999999888241291f;
                else {
                    float amount = distance * main.normal[c];
                    amount *= main.edgeScale; amount *= material.size;
                    edge.position[c] = main.position[c] + amount;
                }
            }
        } else {
            const float amount = main.material & 0x80000000u ? -0.004999999888241291f : distance;
            for (int c = 0; c < 3; ++c)
                edge.position[c] = EdgeComponent(main.position[c], main.normal[c], amount);
        }
    }
    return SUCCEEDED(buffer->Unlock());
}

}  // namespace

static bool SkinModelSample(unsigned char* model, std::vector<mdl::SkinnedVertexBase>& vertices,
                            bool viewport) {
    const auto& record = *mdl::Mdl(model);
    const bool pmx = record.physicsMode == 2;
    auto& math = d3dx::Get();
    const auto* bones = viewport ? display_preview::Bones(record) : mdl::Bones(model);
    if (!bones || !math.Load() || !math.quatFromMatrix || !math.matrixRotationQuaternion ||
        (pmx ? !record.pmxVertices || !record.materials || !record.materialCount : !record.rawVertices)) return false;

    // The CPU PMX worker also derives the edge color by material index.
    // Validate the live stream before indexing that table in a worker.
    if (viewport && pmx) {
        for (uint32_t i = 0; i < record.vertexCount; ++i)
            if (static_cast<uint32_t>(record.pmxVertices[i].materialIndex) >= record.materialCount) return false;
    }

    // A live editor frame may already own the scaled palette, or draw a
    // separate display draft. Only undo transforms installed by this sample.
    const bool applyScale = bones == mdl::Bones(model) && !bone_scale::TransformsApplied(model);
    if (applyScale) bone_scale::ApplyTransforms(model);
    struct Restore {
        unsigned char* model;
        ~Restore() { if (model) bone_scale::RestoreTransforms(model); }
    } restore{applyScale ? model : nullptr};
    std::vector<affine::BoneAux> aux;
    std::vector<mdl::EdgeVertex> edges(record.vertexCount);
    vertices.resize(record.vertexCount);
    // Playback owns its arrays. Picking must not change live vertex data or
    // the source of an in-flight DX12 preparation job.
    if (pmx) {
        std::vector<mdl::PmxVertex> posed;
        if (!viewport) {
            ApplyPmxVertexMorphs(model);
        } else if (record.morphs && record.morph0Count) {
            posed.assign(record.pmxVertices, record.pmxVertices + record.vertexCount);
            ApplyPmxVertexMorphRange(posed.data(), LiveVertexMorphs(record, true), 0, record.vertexCount);
        }
        BuildPmxBoneAux(bones, record.boneCount, math, aux);
        std::vector<mdl::SkinnedVertex<0>> skinned(record.vertexCount);
        SkinPmx<0>(model, bones, model_vertex_cache::OutlineCamera{}, false, aux, edges.data(),
                   skinned.data(), posed.empty() ? nullptr : posed.data());
        pmx21::WriteSoftVertices(model, skinned.data(), sizeof(skinned[0]), edges.data(), 0);
        for (unsigned i = 0; i < record.vertexCount; ++i) vertices[i] = skinned[i].base;
    } else {
        std::vector<mdl::PmdVertex> posed;
        if (!viewport) {
            ApplyPmdVertexMorphs(model);
        } else if (record.morph0Count) {
            posed.assign(record.rawVertices, record.rawVertices + record.vertexCount);
            ApplyPmdVertexMorphs(posed.data(), record.vertexCount, LiveVertexMorphs(record, false));
        }
        BuildPmdBoneAux(bones, record.boneCount, aux);
        SkinPmd(model, bones, model_vertex_cache::OutlineCamera{}, aux, edges.data(),
                vertices.data(), posed.empty() ? nullptr : posed.data());
    }
    return true;
}

bool scene_sampling::SkinPlaybackModel(unsigned char* model, std::vector<mdl::SkinnedVertexBase>& vertices) {
    return SkinModelSample(model, vertices, false);
}

bool scene_sampling::SkinViewportModel(unsigned char* model, std::vector<mdl::SkinnedVertexBase>& vertices) {
    return SkinModelSample(model, vertices, true);
}

void pmx21::RefreshVertexMorphs(unsigned char* model) {
    const auto& record = *mdl::Mdl(model);
    ApplyPmxVertexMorphRange(record.pmxVertices, LiveVertexMorphs(record, true), 0, record.vertexCount);
}

// MMV_HOST_MME_BRIDGE: share the source renderer's outline width calculation.
float ModelOutlineDistance(MMDApp* app, unsigned char* model, const float world[16]) {
    return GpuOutlineAnchor::Capture(model).Distance(world, OutlineView(*app, false));
}

bool UpdateModelVertexBuffersCpu(MMDApp* app, unsigned char* model,
                              const float frameWorld[16]) {
    model_vertex_cache::Invalidate(model);
    if (app == nullptr || model == nullptr || frameWorld == nullptr)
        return false;
    mdl::ModelRecord& state = *mdl::Mdl(model);
    if (!display_preview::Visible(state) || state.vertexCount == 0)
        return false;

    // The PMX twin (x64 0x1400E13C0) runs its own restore+morph pass and
    // dispatches the additional-UV stride workers; PMD uses the two-bone
    // worker below with the same per-vertex arithmetic.
    if (state.physicsMode == 2) {
        return UpdatePmxModelVertexBuffers(app, model, frameWorld);
    }

    ApplyPmdVertexMorphs(model);
    auto* mainVb = mdl::ResourceAs<IDirect3DVertexBuffer9>(
        state.vertexBuffer);
    auto* edgeVb = mdl::ResourceAs<IDirect3DVertexBuffer9>(
        state.vertexBuffer2);
    if (mainVb == nullptr || edgeVb == nullptr)
        return false;

    const UINT count = state.vertexCount;
    mdl::SkinnedVertexBase* mainVertices = nullptr;
    mdl::EdgeVertex* edgeVertices = nullptr;
    if (FAILED(mainVb->Lock(0, 32 * count,
                            reinterpret_cast<void**>(&mainVertices), 0)))
        return false;
    if (FAILED(edgeVb->Lock(0, 16 * count,
                            reinterpret_cast<void**>(&edgeVertices), 0))) {
        mainVb->Unlock();
        return false;
    }

    std::vector<affine::BoneAux> auxTable;
    const auto* bones = display_preview::Bones(state);
    BuildPmdBoneAux(bones, state.boneCount, auxTable);
    const auto smoothTable = app->antialiasing.silhouetteHullEnabled
        ? outline_smooth_normals::ForModel(state) : std::shared_ptr<const outline_smooth_normals::Table>{};
    SkinPmd(model, bones, ResolveOutlineCamera(app, model, frameWorld), auxTable,
            edgeVertices, mainVertices, nullptr, smoothTable.get());
    DumpModelVertexBuffers(app, model, mainVertices, edgeVertices, count, 32);
    model_vertex_cache::RememberCpuBody(model, mainVertices, count, 32);
    mainVb->Unlock();
    edgeVb->Unlock();
    return true;
}

void UpdateModelVertexBuffers(MMDApp* app, unsigned char* model,
                              const float frameWorld[16]) {
    MMD_PERF_SCOPE(VertexUpdate);
    if (!app || !model || !frameWorld) return;
    const auto& state = *mdl::Mdl(model);
    if (!display_preview::Visible(state) || !state.vertexCount) return;
    const auto outlineCamera = ResolveOutlineCamera(app, model, frameWorld);
    if (!pmx21::HasSoftBodies(model) && !app->antialiasing.silhouetteHullEnabled &&
        model_vertex_cache::Reuse(app, model, outlineCamera, UpdateCachedOutline)) return;
    bool updated = skinning::UpdateModel(app, model, frameWorld, UpdateModelVertexBuffersCpu);
    if (!updated) updated = UpdateModelVertexBuffersCpu(app, model, frameWorld);
    if (updated) model_vertex_cache::Remember(app, model, outlineCamera);
}
void CompleteGpuBone(gpu::Bone& b, const float rotation[4]) {
    // Every field of the extended bone record is initialised here: the
    // polar rotation quaternion replaces D3DX's for affine bones, and
    // stretch/normalMatrix/flags carry the affine extension. A rigid bone
    // keeps its D3DX quaternion, an identity stretch, the linear part as
    // its own inverse transpose and flags 0, so it follows the shader's
    // legacy rigid path bit for bit.
    affine::BoneAux aux;
    affine::PrecomputeBone(b.matrix, rotation, aux);
    std::memcpy(b.quaternion, aux.rotation, sizeof(b.quaternion));
    for (unsigned row = 0; row < 3; ++row) {
        std::memcpy(b.stretch[row], &aux.stretch[row * 3], 12);
        std::memcpy(b.normalMatrix[row], &aux.normalMatrix[row * 3], 12);
        b.stretch[row][3] = 0.0f;
        b.normalMatrix[row][3] = 0.0f;
    }
    b.flags = aux.flags;
    b.reserved[0] = b.reserved[1] = b.reserved[2] = 0;
    std::fill_n(b.qdefRotation,4,0.f);
    affine::QdefRotation(b.matrix,aux,b.qdefRotation);
}

namespace {
bool PackGpuVertices(unsigned count, unsigned materialCount, unsigned additionalUv,
                     const mdl::PmdVertex* pmdVertices, const mdl::PmxVertex* pmxVertices,
                     gpu::Vertex* target, const std::atomic<bool>* stopping = nullptr,
                     const outline_smooth_normals::Table* smooth = nullptr) {
    if (!pmdVertices && !pmxVertices) return false;
    std::atomic<bool> failed{false};
    const int n = static_cast<int>(count);
#pragma omp parallel for schedule(static) if(count >= 16384) num_threads(GeometryWorkerCount())
    for (int idx = 0; idx < n; ++idx) {
        if ((idx & 4095) == 0) {
            if (failed.load(std::memory_order_relaxed)) continue;
            if (stopping && stopping->load(std::memory_order_relaxed)) {
                failed.store(true, std::memory_order_relaxed);
                continue;
            }
        }
        if (failed.load(std::memory_order_relaxed)) continue;
        const unsigned i = static_cast<unsigned>(idx);
        auto& v = target[i]; v={};
        if (pmxVertices) {
            const auto& source=pmxVertices[i];
            v.type=static_cast<unsigned>(source.weightType);
            if(v.type>4 || source.materialIndex<0 || unsigned(source.materialIndex)>=materialCount) {
                failed.store(true, std::memory_order_relaxed);
                continue;
            }
            std::memcpy(v.position,source.position,12); std::memcpy(v.normal,source.normal,12);
            std::memcpy(v.uv,source.uv,8);
            // The legacy loader leaves fields unused by this weight type
            // uninitialized. Do not read or upload those inactive lanes.
            const unsigned boneCount=v.type==0?1:(v.type==2||v.type==4)?4:2;
            std::memcpy(v.bones,source.bone,boneCount*sizeof(v.bones[0]));
            if(v.type==0)v.weights[0]=1.f;
            else std::memcpy(v.weights,source.weight,((v.type==2||v.type==4)?4:1)*sizeof(float));
            if(v.type==3){
                std::memcpy(v.center,source.sdef.center,12);std::memcpy(v.r0,source.sdef.r0Offset,12);
                std::memcpy(v.r1,source.sdef.r1Offset,12);
            }
            v.edgeScale=source.edgeScale; v.edgeEnabled=source.hasPmxEdgeData; v.material=source.materialIndex;
            for(unsigned uv=0;uv<additionalUv;++uv)
                for(unsigned c=0;c<4;++c) v.additionalUv[uv][c]=source.additionalUvByComponent[c][uv];
        } else {
            const auto& source=pmdVertices[i];
            v.type=1; v.bones[0]=source.bone[0]; v.bones[1]=source.bone[1];
            v.weights[0]=float(source.weightPercent)*0.009999999776482582f;
            std::memcpy(v.position,source.position,12); std::memcpy(v.normal,source.normal,12);
            std::memcpy(v.uv,source.uv,8); v.edgeEnabled=source.edgeDisabled==0;
        }
        if (smooth && i < smooth->hasSmooth.size() && smooth->hasSmooth[i]) {
            v.type |= 0x200u;
            v.center[3] = smooth->normals[i][0];
            v.r0[3] = smooth->normals[i][1];
            v.r1[3] = smooth->normals[i][2];
        }
    }
    return !failed.load(std::memory_order_relaxed);
}
}

namespace {
template<class Record>
struct FrozenTable {
    std::vector<Record> entries;
    size_t count = 0;
    bool present = false;

    void Capture(const Record* table, size_t size) {
        present = table != nullptr;
        count = size;
        if (!present) return;
        entries.resize((std::max)(size_t{1}, size));
        if (size) std::memcpy(entries.data(), table, size * sizeof(Record));
    }
    Record* Data() { return entries.empty() ? nullptr : entries.data(); }
    bool Matches(const Record* table, size_t size) const {
        return (table != nullptr) == present && size == count &&
            (!present || !size || std::memcmp(entries.data(), table, size * sizeof(Record)) == 0);
    }
};

size_t PositiveCount(int count) { return count > 0 ? static_cast<size_t>(count) : 0; }

struct FrozenVertexMorphs {
    struct Offsets {
        FrozenTable<mdl::PmdVertexMorphEntry> vertices;
        FrozenTable<mdl::PmxUvMorphEntry> uv;
        FrozenTable<mdl::PmxGroupMorphEntry> group;
    };
    FrozenTable<mdl::PmdVertexMorphEntry> base;
    std::array<FrozenTable<mdl::PmxUvMorphEntry>, 5> uv;
    std::vector<mdl::MorphRecord> records;
    std::vector<Offsets> offsets;
    VertexMorphSource source;

    bool Capture(const VertexMorphSource& live, bool pmx) {
        source.morphCount = live.morphCount;
        base.Capture(live.base, live.baseCount);
        source.base = base.Data();
        source.baseCount = live.baseCount;
        if (pmx) {
            for (int family = 0; family < 5; ++family) {
                uv[family].Capture(live.uv.byFamily[family], PositiveCount(live.uvCounts.byFamily[family]));
                source.uv.byFamily[family] = uv[family].Data();
                source.uvCounts.byFamily[family] = live.uvCounts.byFamily[family];
            }
        }
        if (!live.morphs) return true;
        records.resize((std::max)(size_t{1}, PositiveCount(live.morphCount)));
        offsets.resize(PositiveCount(live.morphCount));
        source.morphs = records.data();
        for (int i = 0; i < live.morphCount; ++i) {
            const auto& src = live.morphs[i];
            auto& dst = records[i];
            auto& tables = offsets[i];
            dst.type = src.type;
            std::memcpy(&dst.value, &src.value, sizeof(src.value));
            if ((!pmx && i != 0) || (pmx && src.type == 1)) {
                // The PMD loop uses an unsigned entry count.
                if (!pmx && src.offsetCount < 0) return false;
                if (pmx && src.offsetCount > 0 && !src.vertexEntries) return false;
                tables.vertices.Capture(src.vertexEntries, PositiveCount(src.offsetCount));
                dst.vertexEntries = tables.vertices.Data();
                dst.offsetCount = src.offsetCount;
            } else if (pmx && src.type >= 3 && src.type <= 7) {
                const auto family = src.type - 3;
                if (src.uvCounts[family] > 0 && !src.uvEntries[family]) return false;
                tables.uv.Capture(src.uvEntries[family], PositiveCount(src.uvCounts[family]));
                dst.uvEntries[family] = tables.uv.Data();
                dst.uvCounts[family] = src.uvCounts[family];
            } else if (pmx && (src.type == 0 || src.type == 9)) {
                if (src.type == 0 && src.groupCount > 0 && !src.groupEntries) return false;
                tables.group.Capture(src.groupEntries, PositiveCount(src.groupCount));
                dst.groupEntries = tables.group.Data();
                dst.groupCount = src.groupCount;
            }
        }
        return true;
    }

    bool Matches(const VertexMorphSource& live, bool pmx) const {
        if (live.morphCount != source.morphCount || bool(live.morphs) != bool(source.morphs) ||
            !base.Matches(live.base, live.baseCount)) return false;
        if (pmx) {
            for (int family = 0; family < 5; ++family)
                if (live.uvCounts.byFamily[family] != source.uvCounts.byFamily[family] ||
                    !uv[family].Matches(live.uv.byFamily[family], PositiveCount(live.uvCounts.byFamily[family])))
                    return false;
        }
        for (int i = 0; live.morphs && i < live.morphCount; ++i) {
            const auto& src = live.morphs[i];
            const auto& dst = records[i];
            const auto& tables = offsets[i];
            if (src.type != dst.type || std::memcmp(&src.value, &dst.value, sizeof(src.value)) != 0) return false;
            if ((!pmx && i != 0) || (pmx && src.type == 1)) {
                if (src.offsetCount != dst.offsetCount ||
                    !tables.vertices.Matches(src.vertexEntries, PositiveCount(src.offsetCount))) return false;
            } else if (pmx && src.type >= 3 && src.type <= 7) {
                const auto family = src.type - 3;
                if (src.uvCounts[family] != dst.uvCounts[family] ||
                    !tables.uv.Matches(src.uvEntries[family], PositiveCount(src.uvCounts[family]))) return false;
            } else if (pmx && (src.type == 0 || src.type == 9)) {
                if (src.groupCount != dst.groupCount ||
                    !tables.group.Matches(src.groupEntries, PositiveCount(src.groupCount))) return false;
            }
        }
        return true;
    }
};

template<class Vertex>
void CopyVertexRecords(std::vector<Vertex>& out, const Vertex* in, size_t count) {
    out.resize(count);
    std::memcpy(out.data(), in, count * sizeof(Vertex));
}
}

struct GpuVertexSnapshot::Impl {
    std::uint32_t vertices, bones, materials;
    unsigned additionalUv;
    bool isPmx;
    FrozenVertexMorphs morphs;
    std::vector<pmx21::GpuSoftVertex> softVertices;
    std::vector<mdl::PmdVertex> pmd, posedPmd;
    std::vector<mdl::PmxVertex> pmx, posedPmx;
};

GpuVertexSnapshot::GpuVertexSnapshot(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
GpuVertexSnapshot::~GpuVertexSnapshot() = default;

std::unique_ptr<GpuVertexSnapshot> GpuVertexSnapshot::Capture(const unsigned char* model) {
    if (!model) return {};
    const auto& m = *mdl::Mdl(model);
    if (!display_preview::Visible(m) || !m.vertexCount || !m.boneCount || !m.materialCount ||
        m.morphCount > static_cast<unsigned>((std::numeric_limits<int>::max)())) return {};
    const bool pmx = m.physicsMode == 2;
    if (pmx ? !m.pmxVertices || m.pmxAdditionalUvCount > 4 : !m.rawVertices) return {};
    auto data = std::make_unique<Impl>();
    data->vertices = m.vertexCount;
    data->bones = m.boneCount;
    data->materials = m.materialCount;
    data->additionalUv = m.pmxAdditionalUvCount;
    data->isPmx = pmx;
    if (!data->morphs.Capture(LiveVertexMorphs(m, pmx), pmx)) return {};
    if (pmx) pmx21::CaptureGpuSoftVertices(model, data->softVertices);
    if (pmx) CopyVertexRecords(data->pmx, m.pmxVertices, m.vertexCount);
    else CopyVertexRecords(data->pmd, m.rawVertices, m.vertexCount);
    return std::unique_ptr<GpuVertexSnapshot>(new GpuVertexSnapshot(std::move(data)));
}

void RebaseGpuVertex(gpu::Vertex& vertex, unsigned boneCount, unsigned boneBase, unsigned materialBase) {
    for (auto& bone : vertex.bones)
        bone = bone >= 0 && static_cast<unsigned>(bone) < boneCount ? bone + boneBase : -1;
    vertex.material += materialBase;
}

bool GpuVertexSnapshot::Build(std::vector<gpu::Vertex>& out, unsigned boneBase, unsigned materialBase,
                              const std::atomic<bool>& stopping) {
    auto& data = *impl_;
    const auto& morphs = data.morphs.source;
    if (data.isPmx && morphs.morphs) {
        CopyVertexRecords(data.posedPmx, data.pmx.data(), data.pmx.size());
        ApplyPmxVertexMorphRange(data.posedPmx.data(), morphs, 0, data.vertices, &stopping);
    } else if (!data.isPmx && morphs.base) {
        CopyVertexRecords(data.posedPmd, data.pmd.data(), data.pmd.size());
        ApplyPmdVertexMorphs(data.posedPmd.data(), data.vertices, morphs, &stopping);
    }
    if (stopping.load(std::memory_order_relaxed)) return false;
    const size_t start = out.size();
    out.resize(start + data.vertices);
    auto* vertex = out.data() + start;
    const auto* pmd = data.isPmx ? nullptr : (data.posedPmd.empty() ? data.pmd.data() : data.posedPmd.data());
    const auto* pmx = !data.isPmx ? nullptr : (data.posedPmx.empty() ? data.pmx.data() : data.posedPmx.data());
    const auto smooth = outline_smooth_normals::Build(data.vertices, pmd, pmx);
    if (!PackGpuVertices(data.vertices, data.materials, data.additionalUv, pmd, pmx, vertex, &stopping, smooth.get()))
        return false;
    pmx21::ApplyGpuSoftVertices(data.softVertices, vertex, data.vertices);
    for (unsigned i = 0; i < data.vertices; ++i) {
        if (i % 4096 == 0 && stopping.load(std::memory_order_relaxed)) return false;
        RebaseGpuVertex(vertex[i], data.bones, boneBase, materialBase);
    }
    return true;
}

bool GpuVertexSnapshot::Matches(const unsigned char* model) const {
    if (!model) return false;
    const auto& m = *mdl::Mdl(model);
    const auto& data = *impl_;
    if (!display_preview::Visible(m) || m.vertexCount != data.vertices || m.boneCount != data.bones ||
        m.materialCount != data.materials || (m.physicsMode == 2) != data.isPmx ||
        m.pmxAdditionalUvCount != data.additionalUv || m.morphCount > static_cast<unsigned>((std::numeric_limits<int>::max)()))
        return false;
    const bool verticesMatch = data.isPmx
        ? m.pmxVertices && std::memcmp(data.pmx.data(), m.pmxVertices, sizeof(mdl::PmxVertex) * size_t(data.vertices)) == 0
        : m.rawVertices && std::memcmp(data.pmd.data(), m.rawVertices, sizeof(mdl::PmdVertex) * size_t(data.vertices)) == 0;
    return verticesMatch && data.morphs.Matches(LiveVertexMorphs(m, data.isPmx), data.isPmx) &&
        (!data.isPmx || pmx21::MatchesGpuSoftVertices(model, data.softVertices));
}

void GpuVertexSnapshot::Publish(unsigned char* model) const {
    const auto& data = *impl_;
    auto& m = *mdl::Mdl(model);
    model_vertex_cache::Invalidate(model);
    if (!data.posedPmx.empty())
        std::memcpy(m.pmxVertices, data.posedPmx.data(), data.posedPmx.size() * sizeof(mdl::PmxVertex));
    if (!data.posedPmd.empty())
        std::memcpy(m.rawVertices, data.posedPmd.data(), data.posedPmd.size() * sizeof(mdl::PmdVertex));
}

bool PrepareGpuBindVertices(const unsigned char* model, std::vector<gpu::Vertex>& output) {
    if (!model) return false;
    const auto& m = *mdl::Mdl(model);
    const bool pmx = m.physicsMode == 2;
    if (!display_preview::Visible(m) || !m.vertexCount || !m.boneCount || !m.materialCount ||
        (pmx && m.pmxAdditionalUvCount > 4) || m.vertexCount > unsigned(INT_MAX)) return false;
    std::vector<gpu::Vertex> vertices(m.vertexCount);
    if (!PackGpuVertices(m.vertexCount, m.materialCount, m.pmxAdditionalUvCount,
                         pmx ? nullptr : m.rawVertices, pmx ? m.pmxVertices : nullptr, vertices.data()) ||
        !RestoreBindVertices(m, vertices.data())) return false;
    for (auto& vertex : vertices) RebaseGpuVertex(vertex, m.boneCount, 0, 0);
    output.swap(vertices);
    return true;
}

void RefreshGpuVertexMorphs(unsigned char* model, MorphVertexChanges* changes) {
    model_vertex_cache::Invalidate(model);
    if (mdl::Mdl(model)->physicsMode == 2) ApplyPmxVertexMorphs(model, changes);
    else ApplyPmdVertexMorphs(model, changes);
}

bool PrepareGpuModelInput(MMDApp* app,unsigned char* model,const float world[16],
                          GpuModelInput& out, bool geometry,
                          GpuBoneStream* stream) {
    if(!app || !model || !world) return false;
    const auto& m=*mdl::Mdl(model);
    if(!display_preview::Visible(m) || !m.vertexCount || !m.boneCount || !m.materialCount) return false;
    const bool pmx=m.physicsMode==2;
    if(pmx && m.pmxAdditionalUvCount>4) return false;
    if(geometry) RefreshGpuVertexMorphs(model);
    const auto outlineCamera = ResolveOutlineCamera(app, model, world);
    out.parameters={outlineCamera.fallbackDistance,app->state.selfShadowEnabled!=0,!pmx};
    std::memcpy(out.parameters.cameraPosition, outlineCamera.position, sizeof(out.parameters.cameraPosition));
    out.parameters.edgeFovFactor = outlineCamera.fovFactor;
    out.parameters.perVertexCamera = outlineCamera.perVertexCamera;
    out.parameters.smoothOutline = app->antialiasing.silhouetteHullEnabled;
    auto& api = d3dx::Get();
    if (!api.Load()) return false;
    const std::size_t base = stream ? stream->written : 0;
    auto& bones = stream ? stream->records : out.bones;
    if (!stream || bones.size() < base + m.boneCount) bones.resize(base + m.boneCount);
    std::size_t reusable = 0;
    if (stream && stream->cacheable) {
        // Load refreshes the live import for each model. Never cache an IAT
        // hook's results or bypass its calls, even after a mid-frame change.
        static const auto original = reinterpret_cast<d3dx::FnVecQuat>(
            GetProcAddress(api.module, "D3DXQuaternionRotationMatrix"));
        stream->CheckSource(original && original == api.quatFromMatrix, _mm_getcsr() & ~0x3fu);
        reusable = stream->reusable;
    }
    const auto* palette = display_preview::Bones(m);
    std::size_t reused = 0;
    for (unsigned i = 0; i < m.boneCount; ++i) {
        auto& bone = bones[base + i];
        if (base + i < reusable && !std::memcmp(bone.matrix, palette[i].matInit, sizeof(bone.matrix))) {
            ++reused;
            continue;
        }
        std::memcpy(bone.matrix, palette[i].matInit, sizeof(bone.matrix));
        float rotation[4];
        api.quatFromMatrix(rotation, reinterpret_cast<const d3dx::D3DXMATRIXF*>(bone.matrix));
        CompleteGpuBone(bone, rotation);
    }
    if (stream) {
        stream->written += m.boneCount;
        stream->reused += reused;
    }
    out.materials.resize(m.materialCount);
    for(unsigned i=0;i<m.materialCount;++i) {
        auto& material=out.materials[i]; material={};
        std::memcpy(material.edgeColor,mdl::Materials(model)[i].edgeColor,16);
        material.edgeSize=mdl::Materials(model)[i].edgeSize;
        material.edgeDistance=out.parameters.edgeDistance;
        material.pmd=!pmx;material.opaqueEdge=out.parameters.opaqueEdge;
    }
    if(!geometry)return true;
    out.vertices.resize(m.vertexCount);
    const auto smooth = outline_smooth_normals::ForModel(m);
    if (!PackGpuVertices(m.vertexCount, m.materialCount, m.pmxAdditionalUvCount,
                         pmx ? nullptr : m.rawVertices, pmx ? m.pmxVertices : nullptr,
                         out.vertices.data(), nullptr, smooth.get())) return false;
    pmx21::WriteGpuSoftVertices(model,out.vertices);
    return true;
}

}  // namespace mikumikustudio
