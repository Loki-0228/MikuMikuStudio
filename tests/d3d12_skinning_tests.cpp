// MAINTENANCE: hardware-manual; purpose and cleanup conditions in tests/README.md.
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/gpu_model.hpp"
#include "../src/render/d3d12_viewport_bones.hpp"
#include "mikumikustudio/skinning_backend.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include <d3d12.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <memory>
#include <chrono>
#include <cstdlib>
#include <stdexcept>
using namespace mikumikustudio;
namespace {
void ViewEdgeChecks(gpu::Skinning& skin) {
    using Microsoft::WRL::ComPtr;
    const auto check=[](bool ok,const char* message) {
        if (!ok) throw std::runtime_error(message);
    };
    auto* device=skin.Device();
    const auto buffer=[&](std::size_t bytes,D3D12_HEAP_TYPE heap,const void* data=nullptr) {
        D3D12_HEAP_PROPERTIES properties{};
        properties.Type=heap;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width=bytes;
        desc.Height=desc.DepthOrArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (heap==D3D12_HEAP_TYPE_DEFAULT) desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        const auto state=heap==D3D12_HEAP_TYPE_DEFAULT ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS :
            heap==D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST;
        ComPtr<ID3D12Resource> resource;
        check(SUCCEEDED(device->CreateCommittedResource(&properties,D3D12_HEAP_FLAG_NONE,&desc,state,
            nullptr,IID_PPV_ARGS(&resource))),"create view edge buffer");
        if (data) {
            void* mapped=nullptr;
            D3D12_RANGE noRead{};
            check(SUCCEEDED(resource->Map(0,&noRead,&mapped)),"map view upload");
            std::memcpy(mapped,data,bytes);
            resource->Unmap(0,nullptr);
        }
        return resource;
    };
    constexpr unsigned models=65, count=models+1, materialCount=3;
    constexpr auto bytes=count*sizeof(gpu::Output);
    std::vector<gpu::Vertex> vertices(count);
    for (unsigned i=0;i<count;++i) {
        auto& v=vertices[i];
        v.type=5;
        v.material=i<models ? i%2 : 2;
        v.position[0]=float(i);
        v.normal[1]=1.f;
        v.uv[0]=.25f;
        v.additionalUv[3][2]=float(i+1);
        v.edgeEnabled=i!=2;
        v.edgeScale=.5f;
    }
    std::vector<gpu::Material> materials(materialCount);
    for (auto& m:materials) {
        m.edgeColor[2]=.5f;
        m.edgeColor[3]=1.f;
        m.edgeSize=3.f;
        m.edgeDistance=1.f;
    }
    materials[1].pmd=1;
    gpu::Parameters parameters{};
    parameters.perVertex=true;
    parameters.geometryRevision=1;
    std::vector<gpu::Bone> bones(1);
    std::vector<gpu::Output> expected;
    gpu::Ticket ticket,next;
    check(skin.SubmitAndReadback(vertices,bones,materials,parameters,expected,&ticket),"submit edge fixture");
    check(expected[0].edgePosition[1]==1.5f && expected[1].edgePosition[1]==1.f &&
          expected[2].edgePosition[1]==-.005f,"original PMX, PMD and disabled outlines");
    materials.emplace_back();
    check(skin.Submit(vertices,bones,materials,parameters,next) &&
          skin.InputResource(next)==skin.InputResource(ticket),"share vertices with a different material count");
    materials.pop_back();

    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    check(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator))) &&
          SUCCEEDED(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,
              IID_PPV_ARGS(&list))),"create view commands");
    const auto transition=[&](ID3D12Resource* resource,D3D12_RESOURCE_STATES from,D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,from,to};
        list->ResourceBarrier(1,&barrier);
    };
    // Simulate a post-skin writer that moves the first vertex and rotates
    // its normal. Its previous edge position must survive on the shared copy.
    expected[0].position[0]=20.f;
    expected[0].normal[0]=-1.f;
    expected[0].normal[1]=0.f;
    expected[0].edgeColor=0x10203040;
    auto patch=buffer(sizeof(gpu::Output),D3D12_HEAP_TYPE_UPLOAD,expected.data());
    auto* source=skin.OutputResource(ticket);
    transition(source,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyBufferRegion(source,0,patch.Get(),0,sizeof(gpu::Output));
    transition(source,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

    constexpr auto tableBytes=materialCount*sizeof(gpu::Material);
    auto shortTable=buffer(tableBytes-1,D3D12_HEAP_TYPE_UPLOAD);
    auto shortOutput=buffer(bytes-1,D3D12_HEAP_TYPE_DEFAULT);
    auto readback=buffer(2*bytes,D3D12_HEAP_TYPE_READBACK);
    ComPtr<ID3D12Resource> tables[2],outputs[2];
    constexpr float distances[2][3]={{2.f,5.f,8.f},{6.f,3.f,4.f}};
    for (unsigned view=0;view<2;++view) {
        for (unsigned m=0;m<materialCount;++m) materials[m].edgeDistance=distances[view][m];
        tables[view]=buffer(tableBytes,D3D12_HEAP_TYPE_UPLOAD,materials.data());
        outputs[view]=buffer(bytes,D3D12_HEAP_TYPE_DEFAULT);
    }
    auto* table=tables[0].Get();
    auto* output=outputs[0].Get();
    auto stale=ticket;
    ++stale.fence;
    const auto record=[&](gpu::Ticket t, ID3D12Resource* m, unsigned n, unsigned prefix, ID3D12Resource* out) {
        return skin.RecordViewEdges(t,list.Get(),m,n,prefix,out);
    };
    check(!record(stale,table,materialCount,models,output) &&
          !record(ticket,table,materialCount,count+1,output) &&
          !record(ticket,table,materialCount-1,models,output) &&
          !record(ticket,shortTable.Get(),materialCount,models,output) &&
          !record(ticket,table,materialCount,models,shortOutput.Get()) &&
          !record(ticket,table,materialCount,models,source) &&
          !record(ticket,table,materialCount,models,skin.OutputResource(next)) &&
          !record(ticket,table,materialCount,models,skin.InputResource(ticket)) &&
          !record(ticket,table,materialCount,models,readback.Get()) &&
          !record(ticket,nullptr,materialCount,models,output) &&
          !skin.RecordViewEdges(ticket,nullptr,table,materialCount,models,output),"reject invalid view arguments");
    for (unsigned view=0;view<2;++view) {
        auto* target=outputs[view].Get();
        check(record(ticket,tables[view].Get(),materialCount,models,target),"record view edges");
        transition(target,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyBufferRegion(readback.Get(),view*bytes,target,0,bytes);
    }
    check(SUCCEEDED(list->Close()),"close view commands");
    ID3D12CommandList* batch[]={list.Get()};
    skin.Queue()->ExecuteCommandLists(1,batch);
    std::vector<gpu::Output> actual;
    check(skin.RetainForQueuedGraphics(ticket,gpu::Skinning::InputUse::Final) &&
          skin.Readback(ticket,actual) && actual.size()==count &&
          !std::memcmp(actual.data(),expected.data(),bytes),"preserve shared post-skin results");
    std::vector<gpu::Output> views(2*count);
    void* mapped=nullptr;
    D3D12_RANGE range{0,2*bytes};
    check(SUCCEEDED(readback->Map(0,&range,&mapped)),"map view results");
    std::memcpy(views.data(),mapped,2*bytes);
    D3D12_RANGE noWrite{};
    readback->Unmap(0,&noWrite);
    for (unsigned view=0;view<2;++view) {
        for (unsigned i=0;i<count;++i) {
            auto reference=expected[i];
            const auto& v=vertices[i];
            if (i<models) {
                const float amount=!v.edgeEnabled ? -.005f :
                    distances[view][v.material]*(v.material==1 ? 1.f : 1.5f);
                for (unsigned axis=0;axis<3;++axis)
                    reference.edgePosition[axis]=reference.position[axis]+reference.normal[axis]*amount;
            }
            check(!std::memcmp(&reference,&views[view*count+i],sizeof(reference)),"view vertex mismatch");
        }
    }
    check(SUCCEEDED(allocator->Reset()) && SUCCEEDED(list->Reset(allocator.Get(),nullptr)) &&
          !record(ticket,table,materialCount,models,output),"reject a returned input");
    check(skin.ReleaseWorkingBuffers() && !record(next,table,materialCount,models,output) &&
          SUCCEEDED(list->Close()),"reject an expired ticket");
    std::puts("PASS two GPU view outlines, final positions and normals, untouched source and accessory, ticket lifetime");
}

bool TicketLifetimeChecks(gpu::Skinning& skin, const GpuModelInput& input) {
    const auto submit = [&](gpu::Ticket& ticket) {
        return skin.Submit(input.vertices, input.bones, input.materials, input.parameters, ticket);
    };
    const auto live = [&](gpu::Ticket ticket) {
        return skin.InputResource(ticket) && skin.BoneResource(ticket) && skin.OutputResource(ticket);
    };
    const auto expired = [&](gpu::Ticket ticket) {
        return !skin.InputResource(ticket) && !skin.BoneResource(ticket) && !skin.OutputResource(ticket);
    };
    // Motion vectors retain both the current and previous submissions. A
    // fence-based slot cursor would overwrite B with C in this sequence.
    gpu::Ticket a, b, c, d, e;
    if (!submit(a) || !skin.RetainForQueuedGraphics(a) ||
        !submit(b) || !skin.RetainForQueuedGraphics(b) || !skin.RetainForQueuedGraphics(a)) return false;
    auto* priorBones = skin.BoneResource(b);
    if (!submit(c) || !live(a) || !live(b) || !live(c) ||
        a.slot == b.slot || a.slot == c.slot || b.slot == c.slot ||
        skin.BoneResource(b) != priorBones || skin.BoneResource(c) == priorBones) return false;

    std::vector<gpu::Output> output;
    auto malformed = a;
    ++malformed.count;
    if (!expired(malformed) || skin.Readback(malformed, output) || !output.empty()) return false;
    if (!skin.Readback(b, output) || output.size() != b.count || !live(b)) return false;

    // Input rejection must neither evict A nor advance the ring. A readback
    // of B has also signaled the queue without consuming a submission slot.
    std::vector<gpu::Vertex> invalid(1);
    invalid.front().type = 6;
    auto rejected = a;
    if (skin.Submit(invalid, input.bones, input.materials, {}, rejected) ||
        rejected.fence || !expired(rejected) || !live(a)) return false;
    if (!skin.SubmitAndReadback(input.vertices, input.bones, input.materials, input.parameters, output, &d) ||
        d.slot != a.slot || !live(d) || !expired(a) || skin.RetainForQueuedGraphics(a) ||
        !live(b) || !live(c)) return false;

    std::vector<unsigned char> compact;
    if (skin.SubmitAndReadbackCompact(input.vertices, input.bones, input.materials, input.parameters, 5, compact) ||
        !live(b) || !skin.SubmitAndReadbackCompact(input.vertices, input.bones, input.materials, input.parameters, 0, compact) ||
        !expired(b) || !live(c) || !live(d)) return false;
    if (!submit(e) || e.slot != c.slot || !expired(c) || !live(d) || !live(e) ||
        !skin.RetainForQueuedGraphics(e) || !skin.ReleaseWorkingBuffers() || !expired(d) || !expired(e)) return false;
    // Keep the initial stream alive while all three slots rotate, then
    // replace it twice without overwriting either surviving input.
    if (!submit(a) || !a.uploadedVertices || !submit(b) || b.uploadedVertices ||
        !submit(c) || c.uploadedVertices || !submit(d) || d.uploadedVertices ||
        !expired(a) || skin.InputResource(b) != skin.InputResource(d)) return false;
    auto changed = input.parameters;
    ++changed.geometryRevision;
    if (!skin.Submit(input.vertices, input.bones, input.materials, changed, e) ||
        !e.uploadedVertices || !expired(b) || !live(c) || !live(d) ||
        skin.InputResource(e) == skin.InputResource(d)) return false;
    changed.geometryRevision = 0;
    if (!skin.Submit(input.vertices, input.bones, input.materials, changed, a) ||
        !a.uploadedVertices || !expired(c) || !live(d) || !live(e) ||
        skin.InputResource(a) == skin.InputResource(d) || skin.InputResource(a) == skin.InputResource(e) ||
        !skin.Submit(input.vertices, input.bones, input.materials, changed, b) || !b.uploadedVertices ||
        !skin.ReleaseWorkingBuffers()) return false;
    // A smaller per-frame material table must still cover the shared vertices.
    auto remapped = input.vertices;
    auto materials = input.materials;
    remapped.front().material = static_cast<unsigned>(materials.size());
    materials.push_back({});
    if (!skin.Submit(remapped, input.bones, materials, input.parameters, a) ||
        skin.Submit(remapped, input.bones, input.materials, input.parameters, rejected) ||
        rejected.fence || !live(a) ||
        !skin.Submit(remapped, input.bones, materials, input.parameters, b) ||
        b.uploadedVertices || skin.InputResource(b) != skin.InputResource(a) ||
        !skin.ReleaseWorkingBuffers()) return false;
    std::puts("PASS shared vertex stream across ring wrap, reduced material table and unconditional uploads");
    std::puts("PASS skinning ticket ring, retained bone buffers, rejected submissions and readback");
    return true;
}

bool VertexBlockChecks(gpu::Skinning& skin) {
    constexpr unsigned block = gpu::kVertexBlockSize, tail = 13, count = 10 * block + tail;
    std::vector<gpu::Vertex> vertices(count);
    std::vector<gpu::Output> expected(count), actual;
    std::vector<std::uint64_t> revisions(11);
    const std::vector<gpu::Bone> bones(1);
    const std::vector<gpu::Material> materials(1);
    const auto change = [&](unsigned index, unsigned version) {
        revisions[index] = version;
        for (unsigned i = index * block; i < (std::min)(count, (index + 1) * block); ++i) {
            auto& v = vertices[i];
            auto& out = expected[i];
            // Simulated vertices bypass bone transforms. Only the last UV
            // changes in the short final block, including the very last byte.
            v.type = 5;
            v.edgeEnabled = 1;
            v.position[0] = out.position[0] = out.edgePosition[0] = float(i + 1);
            v.position[1] = out.position[1] = out.edgePosition[1] = index == 10 ? 1.f : float(version);
            v.normal[1] = out.normal[1] = 1.f;
            v.additionalUv[3][3] = out.additionalUv[3][3] = float(version);
        }
    };
    for (unsigned i = 0; i < revisions.size(); ++i) change(i, 1);

    gpu::Parameters params{};
    gpu::Ticket previous{};
    const auto check = [&](unsigned revision, unsigned uploaded, unsigned copies) {
        params.geometryRevision = revision;
        gpu::Ticket ticket;
        if (!skin.Submit(vertices, bones, materials, params, ticket, nullptr, 0, &revisions) ||
            ticket.uploadedVertices != uploaded || ticket.vertexCopies != copies ||
            !skin.Readback(ticket, actual) || actual.size() != count ||
            std::memcmp(actual.data(), expected.data(), count * sizeof(gpu::Output))) {
            std::printf("Block upload revision=%u slot=%u vertices=%u/%u copies=%u/%u error=%s\n",
                        revision, ticket.slot, ticket.uploadedVertices, uploaded, ticket.vertexCopies, copies, skin.Error());
            return false;
        }
        previous = ticket;
        return true;
    };
    if (!skin.ReleaseWorkingBuffers() || !check(1, count, 1)) return false;
    const auto first = previous;
    const auto allocation = skin.OutputAllocation(first);
    if (!allocation) return false;
    change(1, 2);
    if (!check(2, count, 1)) return false;
    change(2, 3);
    if (!check(3, count, 1)) return false;

    change(10, 4);
    params.geometryRevision = 4;
    gpu::Ticket rejected;
    vertices.back().type = 6;
    if (skin.Submit(vertices, bones, materials, params, rejected, nullptr, 0, &revisions) ||
        rejected.fence || !skin.InputResource(first)) return false;
    vertices.back().type = 5;
    vertices.back().material = 1;
    if (skin.Submit(vertices, bones, materials, params, rejected, nullptr, 0, &revisions) ||
        rejected.fence || !skin.InputResource(first)) return false;
    vertices.back().material = 0;

    // Slot 0 missed two adjacent edits plus the separate tail. Slot 1
    // already has block 2's original bytes when the edit is reverted.
    if (!check(4, 2 * block + tail, 2) || previous.slot != first.slot || skin.InputResource(first) ||
        skin.OutputAllocation(first) || skin.OutputAllocation(previous) != allocation) return false;
    change(2, 1);
    if (!check(5, tail, 1)) return false;
    change(6, 6);
    if (!check(6, 2 * block + tail, 3) || !check(6, 0, 0)) return false;

    // Invalid metadata must force an upload even with the same vector
    // and geometry revision. A bad table must never become reusable.
    revisions.pop_back();
    if (!check(6, count, 1)) return false;
    revisions.push_back(0);
    if (!check(6, count, 1) || !check(6, count, 1)) return false;
    revisions.back() = 4;
    if (!check(0, count, 1) || !check(9, count, 1)) return false;
    if (!skin.ReleaseWorkingBuffers() || skin.InputResource(previous) || skin.OutputAllocation(previous) ||
        !check(9, count, 1) || previous.slot != first.slot || !skin.OutputAllocation(previous) ||
        skin.OutputAllocation(previous) == allocation || !skin.ReleaseWorkingBuffers()) return false;
    std::puts("PASS partial vertex uploads, stale slots, merged ranges, UV tail and full-upload fallback");
    return true;
}

bool ColdVertexStreamChecks(gpu::Skinning& skin) {
    // Keep the same input byte count and dense edit fraction for every block size.
    constexpr unsigned block = gpu::kVertexBlockSize, tail = 13, count = 16384 + tail;
    constexpr unsigned fullBlocks = (count - tail) / block;
    constexpr unsigned fullBytes = count * sizeof(gpu::Vertex);
    std::vector<gpu::Vertex> vertices(count);
    std::vector<gpu::Output> expected(count), actual;
    std::vector<std::uint64_t> revisions(fullBlocks + 1, 1);
    const std::vector<gpu::Bone> bones(1);
    std::vector<gpu::Material> materials(2);
    for (unsigned i = 0; i < count; ++i) {
        auto& v = vertices[i];
        v.type = 5;
        v.edgeEnabled = 1;
        v.normal[1] = expected[i].normal[1] = 1.f;
        v.position[0] = expected[i].position[0] = expected[i].edgePosition[0] = float(i + 1);
    }
    vertices[block].material = 1;
    gpu::Parameters params{};
    params.geometryRevision = params.positionBase = 1;
    const auto submit = [&](gpu::Ticket& t, unsigned uploaded, unsigned copies, unsigned seedBytes,
                            unsigned scatteredBlocks = 0) {
        const auto bytes = scatteredBlocks ? uploaded * sizeof(gpu::Vertex::position) +
            scatteredBlocks * sizeof(std::uint32_t) : uploaded * sizeof(gpu::Vertex);
        if (!skin.Submit(vertices, bones, materials, params, t, nullptr, 0, &revisions) ||
            t.vertexSeedBytes != seedBytes || t.vertexUploadBytes != bytes || t.uploadedVertices != uploaded ||
            t.vertexCopies != copies || t.positionDispatches != unsigned(scatteredBlocks != 0)) {
            std::printf("Cold stream slot=%u seed=%u/%u upload=%u/%zu copies=%u/%u dispatches=%u error=%s\n",
                        t.slot, t.vertexSeedBytes, seedBytes, t.vertexUploadBytes, bytes,
                        t.vertexCopies, copies, t.positionDispatches, skin.Error());
            return false;
        }
        return true;
    };
    const auto matches = [&](gpu::Ticket t, const std::vector<gpu::Output>& reference) {
        return skin.Readback(t, actual) && actual.size() == count &&
            !std::memcmp(actual.data(), reference.data(), count * sizeof(gpu::Output));
    };
    gpu::Ticket initial, shared, uv, moved, rejected;
    if (!skin.ReleaseWorkingBuffers() || !submit(initial, count, 1, 0) || !submit(shared, 0, 0, 0)) return false;
    auto* source = skin.InputResource(initial);
    if (!source || skin.InputResource(shared) != source) return false;
    const auto original = expected;
    revisions[4] = params.geometryRevision = params.positionBase = 2;
    for (unsigned i = 4 * block; i < 5 * block; ++i)
        vertices[i].additionalUv[3][3] = expected[i].additionalUv[3][3] = float(i);
    if (!submit(uv, block, 1, fullBytes)) return false;
    const auto patched = expected;
    params.geometryRevision = 3;
    for (unsigned index : {0u, 2u, 6u, fullBlocks}) {
        revisions[index] = 3;
        for (unsigned i = index * block; i < (std::min)(count, (index + 1) * block); ++i)
            vertices[i].position[2] = expected[i].position[2] = expected[i].edgePosition[2] = float(i + 3);
    }
    // A clean block inherited from the GPU still references material 1.
    materials.resize(1);
    if (skin.Submit(vertices, bones, materials, params, rejected, nullptr, 0, &revisions) ||
        rejected.fence || skin.InputResource(initial) != source) return false;
    materials.resize(2);
    // Submit both changes before any readback. The second must inherit the
    // first change while the two older tickets keep distinct inputs.
    if (!submit(moved, 3 * block + tail, 0, fullBytes, 4) || moved.slot != initial.slot || skin.InputResource(initial) ||
        skin.InputResource(shared) != source || !skin.InputResource(uv) || !skin.InputResource(moved) ||
        skin.InputResource(uv) == source || skin.InputResource(moved) == source ||
        skin.InputResource(uv) == skin.InputResource(moved) ||
        !matches(moved, expected) || !matches(shared, original) || !matches(uv, patched)) return false;

    if (!skin.ReleaseWorkingBuffers() || skin.InputResource(shared) || skin.InputResource(uv) ||
        skin.InputResource(moved) || !submit(initial, count, 1, 0)) return false;
    params.geometryRevision = params.positionBase = 4;
    std::fill_n(revisions.begin(), fullBlocks / 2, 4);
    for (unsigned i = 0; i < fullBlocks / 2 * block; ++i) vertices[i].uv[0] = expected[i].uv[0] = 1.f;
    if (!submit(uv, count, 1, 0) || !matches(uv, expected)) return false;
    ++params.geometryRevision;
    revisions.back() = 0;
    vertices.back().position[1] = expected.back().position[1] = expected.back().edgePosition[1] = 9.f;
    if (!submit(moved, count, 1, 0) || !matches(moved, expected) || !skin.ReleaseWorkingBuffers()) return false;
    std::puts("PASS cold vertex streams, independent tickets, UV copies, position scatter and full-upload fallback");

    // A completed native submission gives back its input, but history
    // and readback can still use the output through two more submissions.
    revisions.back() = params.geometryRevision;
    if (!submit(initial, count, 1, 0)) return false;
    source = skin.InputResource(initial);
    if (!source) return false;
    auto last = initial;
    for (unsigned pass = 0; pass < 9; ++pass) {
        if (!skin.RetainForQueuedGraphics(last, gpu::Skinning::InputUse::Final) ||
            skin.InputResource(last) || !matches(last, expected)) return false;
        const auto old = expected;
        gpu::Ticket next;
        if (pass % 3 == 0) {
            ++params.geometryRevision;
            for (unsigned b : {0u, 2u, 6u, fullBlocks}) {
                revisions[b] = params.geometryRevision;
                const unsigned i = b * block;
                vertices[i].position[1] = expected[i].position[1] = expected[i].edgePosition[1] = float(pass + 1);
            }
            if (!submit(next, 3 * block + tail, 0, 0, 4)) return false;
        } else if (pass % 3 == 1) {
            revisions[4] = params.positionBase = ++params.geometryRevision;
            vertices[4 * block].uv[0] = expected[4 * block].uv[0] = float(pass + 2);
            if (!submit(next, block, 1, 0)) return false;
        } else if (!submit(next, 0, 0, 0)) return false;
        if (skin.InputResource(next) != source || !matches(next, expected) ||
            !skin.BoneResource(last) || !matches(last, old)) return false;
        last = next;
    }
    if (!skin.ReleaseWorkingBuffers() || skin.OutputResource(last)) return false;
    std::puts("PASS returned input across slot wraps, old outputs, UV and position patches");
    return true;
}

bool MaterialShrinkChecks(gpu::Skinning& skin) {
    constexpr unsigned prefix = 2 * gpu::kVertexBlockSize, count = prefix + 3;
    std::vector<gpu::Vertex> vertices(count);
    for (auto& v : vertices) v.type = 5;
    vertices[0].material = 1;
    const std::vector<gpu::Bone> bones(1);
    std::vector<gpu::Material> materials(2);
    std::vector<std::uint64_t> blocks(3, 1);
    gpu::Parameters params{};
    params.positionPrefix = prefix;
    params.positionBase = 1;
    gpu::Ticket current{};
    const auto submit = [&](gpu::Ticket& t) {
        ++params.geometryRevision;
        return skin.Submit(vertices, bones, materials, params, t, nullptr, 0, &blocks);
    };
    const auto rejected = [&] {
        gpu::Ticket t;
        return !submit(t) && !t.fence && skin.InputResource(current) && skin.OutputResource(current);
    };
    // Exercise all three streams. The prefix has already been validated with
    // two materials. A third material is then referenced by the tail alone.
    const auto rotate = [&](unsigned index) {
        vertices.back().material = index;
        for (unsigned i = 0; i < 3; ++i) {
            vertices.back().position[0] = float(++blocks.back());
            std::vector<gpu::Output> out;
            if (!submit(current) || !skin.Readback(current, out) || out.size() != count ||
                out.back().position[0] != vertices.back().position[0]) return false;
        }
        return true;
    };
    if (!skin.ReleaseWorkingBuffers() || !rotate(0)) return false;
    materials.resize(3);
    if (!rotate(2)) return false;
    materials.resize(2);
    if (!rejected()) return false; // unchanged tail still references material 2
    if (!rotate(0)) return false;  // removing that reference makes the shrink legal
    materials.resize(1);
    if (!rejected()) return false; // unchanged prefix still references material 1
    materials.resize(2);
    if (!submit(current) || current.uploadedVertices) return false;
    // The previous two-material bound cannot survive a new model material index.
    materials.resize(3);
    ++params.positionBase;
    ++blocks.front();
    vertices.front().material = 2;
    if (!submit(current)) return false;
    materials.resize(2);
    if (!rejected() || !skin.ReleaseWorkingBuffers()) return false;
    std::puts("PASS position-only prefix and clean tail validation on material shrink, rejection and retry");
    return true;
}

bool VertexResizeChecks(gpu::Skinning& skin) {
    if (!MaterialShrinkChecks(skin)) return false;
    constexpr unsigned block = gpu::kVertexBlockSize, prefix = 2 * block;
    constexpr unsigned beyondPage = 65536 / sizeof(gpu::Vertex) + 1;
    const std::vector<gpu::Bone> bones(1);
    const std::vector<gpu::Material> materials(1);
    gpu::Parameters params{};
    params.positionBase = 1;
    gpu::Ticket first{};
    unsigned next = 0;
    const auto check = [&](unsigned count, unsigned even, unsigned last, unsigned uploaded,
                           unsigned copies, bool rejectFirst = false, unsigned scatteredBlocks = 0) {
        std::vector<std::uint64_t> revisions((count + block - 1) / block, 1);
        for (unsigned i = 0; i + 1 < revisions.size(); i += 2) revisions[i] = even;
        revisions.back() = last;
        std::vector<gpu::Vertex> vertices(count);
        std::vector<gpu::Output> expected(count), actual;
        for (unsigned i = 0; i < count; ++i) {
            auto& v = vertices[i];
            auto& out = expected[i];
            v.type = 5;
            v.edgeEnabled = 1;
            v.position[0] = out.position[0] = out.edgePosition[0] = float(i + 1);
            v.position[1] = out.position[1] = out.edgePosition[1] = float(revisions[i / block]);
            v.normal[1] = out.normal[1] = 1.f;
            const bool accessory = params.positionPrefix && i >= params.positionPrefix;
            const auto tail = params.tailRevision ? params.tailRevision : last;
            if (accessory) v.position[1] = out.position[1] = out.edgePosition[1] = float(tail);
            v.additionalUv[3][3] = out.additionalUv[3][3] = float(i + 7 + (accessory ? tail : 0));
            if (i == 0) v.uv[0] = out.uv[0] = float(params.positionBase);
        }
        ++params.geometryRevision;
        gpu::Ticket t;
        if (rejectFirst) {
            // The appended vertices must be validated even when the tail revision matches.
            vertices.back().material = 1;
            if (skin.Submit(vertices, bones, materials, params, t, nullptr, 0, &revisions) ||
                t.fence || !skin.InputResource(first) || !skin.OutputResource(first)) return false;
            vertices.back().material = 0;
            if (scatteredBlocks) {
                // The invalid vertex is in a position block, not the copied tail.
                auto& point = vertices[(2 * scatteredBlocks - 1) * block - 1];
                point.type = 0x105;
                if (skin.Submit(vertices, bones, materials, params, t, nullptr, 0, &revisions) ||
                    t.fence || !skin.InputResource(first) || !skin.OutputResource(first)) return false;
                point.type = 5;
            }
        }
        const auto bytes = (uploaded - scatteredBlocks * block) * sizeof(gpu::Vertex) +
            scatteredBlocks * (block * sizeof(gpu::Vertex::position) + sizeof(std::uint32_t));
        if (!skin.Submit(vertices, bones, materials, params, t, nullptr, 0, &revisions) ||
            t.slot != next || t.uploadedVertices != uploaded || t.vertexCopies != copies ||
            t.positionDispatches != unsigned(scatteredBlocks != 0) || t.vertexUploadBytes != bytes ||
            !skin.Readback(t, actual) || actual.size() != count ||
            std::memcmp(actual.data(), expected.data(), count * sizeof(gpu::Output))) {
            std::printf("Resize count=%u slot=%u/%u vertices=%u/%u copies=%u/%u dispatches=%u bytes=%u/%zu error=%s\n",
                        count, t.slot, next, t.uploadedVertices, uploaded, t.vertexCopies, copies,
                        t.positionDispatches, t.vertexUploadBytes, bytes, skin.Error());
            return false;
        }
        if (next == 0) first = t;
        next = (next + 1) % 3;
        return true;
    };
    const auto seed = [&](unsigned count) {
        if (!skin.ReleaseWorkingBuffers()) return false;
        next = 0;
        // Distinct tails force three independent destinations.
        for (unsigned i = 1; i <= 3; ++i) if (!check(count, 1, i, count, 1)) return false;
        return true;
    };
    // A short accessory fits in two input pages but crosses an output page.
    // Hold the old allocation alive so a new resource cannot reuse its address.
    constexpr unsigned before = 65536 / sizeof(gpu::Output), after = before + 60;
    static_assert(after * sizeof(gpu::Vertex) <= 2 * 65536 && after * sizeof(gpu::Output) > 65536);
    params.positionPrefix = prefix;
    if (!seed(before)) return false;
    const auto serial = skin.OutputAllocation(first);
    const auto expired = first;
    Microsoft::WRL::ComPtr<ID3D12Resource> original = skin.OutputResource(first);
    if (!original || !check(after, 1, 1, after - before / block * block, 1, true) ||
        skin.OutputResource(expired) || skin.OutputResource(first) != original.Get() ||
        !serial || skin.OutputAllocation(expired) || skin.OutputAllocation(first) != serial ||
        original->GetDesc().Width != 2 * 65536) return false;
    original.Reset();
    params.positionPrefix = 0;
    std::puts("PASS accessory growth across an output page preserves the allocation and expires the old ticket");

    if (!seed(block)) return false;
    const auto initialSerial = skin.OutputAllocation(first);
    constexpr unsigned grownCount = 3 * before;
    if (!initialSerial || !check(grownCount, 1, 1, grownCount, 1) || !skin.OutputAllocation(first) ||
        skin.OutputAllocation(first) == initialSerial) return false;

    constexpr unsigned grownTail = block - 1;
    if (!seed(prefix + 5) || !check(prefix + grownTail, 1, 1, grownTail, 1, true) ||
        !check(prefix + 3, 1, 2, 3, 1) || !check(prefix, 1, 1, 0, 0)) return false;
    // A short block becomes full again on the next wrap. B also changes a
    // disjoint prefix block. C grows from a clean block boundary.
    if (!check(block + 5, 1, 1, 5, 1) || !check(prefix + 15, 4, 2, block + 15, 2) ||
        !check(prefix + grownTail, 1, 3, grownTail, 1) || !check(prefix + 15, 1, 1, block + 15, 1) ||
        !check(beyondPage, 4, 2, beyondPage, 1)) return false;
    // Five runs would otherwise qualify for position scatter, but the new
    // tail needs every field, including the last additional UV.
    if (!seed(8 * block + 5) || !check(8 * block + grownTail, 4, 1, 4 * block + grownTail, 5)) return false;
    std::puts("PASS resized vertex streams, partial tails, clean shrink, capacity fallback and scatter exclusion");

    // Block 6 adjoins the mixed model/accessory block 7. Split that run at
    // the block boundary, copying the entire tail including the changed UV.
    // Slots 1 and 2 missed the same four model edits when slot 0 grew.
    constexpr unsigned boundary = 7 * block, positions = 4 * block;
    params.positionPrefix = boundary + 9;
    if (!seed(boundary + 29) ||
        !check(boundary + grownTail, 4, 4, positions + grownTail, 1, true, 4) ||
        !check(boundary + 15, 4, 5, positions + 15, 1, false, 4) ||
        !check(boundary + 29, 4, 6, positions + 29, 1, false, 4)) return false;
    // Neither a moved boundary within the same block nor a model UV edit
    // can reuse the position-only promise from the target slot.
    ++params.positionPrefix;
    if (!check(boundary + grownTail, 7, 7, positions + grownTail, 4)) return false;
    --params.positionPrefix;
    ++params.positionBase;
    if (!check(boundary + 15, 8, 8, positions + 15, 4) || !skin.ReleaseWorkingBuffers()) return false;
    // A morph changes the model part of the boundary block, leaving the
    // accessory bytes intact. The next two slots miss a same-size UV edit.
    params.tailRevision = 11;
    if (!seed(boundary + block) ||
        !check(boundary + block, 4, 4, positions + block, 0, false, 5)) return false;
    ++params.tailRevision;
    if (!check(boundary + block, 4, 5, positions + block, 1, false, 4) ||
        !check(boundary + block, 5, 6, positions + block, 1, false, 4) ||
        !skin.ReleaseWorkingBuffers()) return false;
    std::puts("PASS mixed position scatter and accessory copies, stale slots, prefix and UV invalidation");
    return true;
}

bool LinearBoneChecks(gpu::Skinning& skin) {
    std::vector<gpu::Bone> bones(2);
    for (auto& b : bones) b.matrix[0]=b.matrix[5]=b.matrix[10]=b.matrix[15]=1.f;
    bones[0].matrix[12]=4.f;
    bones[1].matrix[0]=2.f;
    bones[1].matrix[12]=-2.f;
    bones[1].flags=1;
    bones[1].normalMatrix[0][0]=.5f;
    bones[1].normalMatrix[1][1]=bones[1].normalMatrix[2][2]=1.f;

    std::vector<gpu::Vertex> vertices(9);
    for (auto& v : vertices) {
        v.position[0]=2.f;
        v.position[1]=3.f;
        v.normal[0]=v.normal[1]=1.f;
        v.weights[0]=.5f;
    }
    vertices[1].bones[0]=1;
    vertices[2].bones[0]=-1;
    vertices[3].type=vertices[4].type=vertices[5].type=1;
    vertices[3].bones[1]=vertices[4].bones[0]=1;
    vertices[5].bones[1]=65535; // PMD missing bone
    for (unsigned i=6; i<9; ++i) {
        vertices[i].type=2;
        for (auto& weight : vertices[i].weights) weight=.25f;
    }
    vertices[6].bones[2]=vertices[6].bones[3]=1;
    vertices[7].bones[1]=1;
    vertices[7].bones[2]=-1;
    vertices[7].bones[3]=65535;
    // A zero-weight affine lane still selects normalization of the blend.
    vertices[8].bones[3]=1;
    vertices[8].weights[2]=.5f;
    vertices[8].weights[3]=0.f;

    std::vector<gpu::Output> out;
    if (!skin.SubmitAndReadback(vertices,bones,std::vector<gpu::Material>(1),{},out) ||
        out.size()!=vertices.size()) return false;
    const auto matches=[&](unsigned i, float x, float y, float nx, float ny) {
        const auto& v=out[i];
        return v.position[0]==x && v.position[1]==y && v.position[2]==0.f &&
               std::abs(v.normal[0]-nx)<1.e-6f && std::abs(v.normal[1]-ny)<1.e-6f && v.normal[2]==0.f;
    };
    // Only affine blends normalize. Translation must never affect a normal.
    const float inv=1.f/std::sqrt(5.f);
    if (!matches(0,6,3,1,1) || !matches(1,2,3,inv,2*inv) || !matches(2,0,0,0,0) ||
        !matches(3,4,3,.6f,.8f) || !matches(4,4,3,.6f,.8f) || !matches(5,3,1.5f,.5f,.5f))
        return false;
    const float unit=1.f/std::sqrt(2.f);
    if (!matches(6,4,3,.6f,.8f) || !matches(7,2,1.5f,.6f,.8f) || !matches(8,6,3,unit,unit))
        return false;
    std::puts("PASS BDEF1/2/4 rigid, affine, zero-weight and missing bone indices");
    return true;
}

bool AdditionalUvChecks(gpu::Skinning& skin) {
    // Prime all three output slots with data that must not survive a
    // zero-UV scene, including vertices using simulated position overrides.
    std::vector<gpu::Vertex> vertices(131);
    std::vector<gpu::Bone> bones(1);
    bones[0].matrix[0]=bones[0].matrix[5]=bones[0].matrix[10]=bones[0].matrix[15]=1.f;
    bones[0].quaternion[3]=bones[0].qdefRotation[3]=1.f;
    const std::vector<gpu::Material> materials(1);
    for (unsigned i=0; i<vertices.size(); ++i) {
        auto& v=vertices[i];
        v.type=i%11<6 ? i%11 : (0x100u | (i%11-6));
        v.position[0]=float(i);
        v.normal[1]=v.weights[0]=1.f;
        v.center[0]=2.f; v.r0[0]=3.f;
        v.center[3]=-float(i+1); v.r0[3]=1.f; v.r1[3]=2.f;
        v.uv[1]=float(i+1);
        for (auto& channel : v.additionalUv) channel[3]=float(i+2);
    }
    std::vector<gpu::Output> expected,actual;
    gpu::Parameters params{};
    if (!skin.ReleaseWorkingBuffers()) return false;
    for (unsigned i=0;i<3;++i)
        if (!skin.SubmitAndReadback(vertices,bones,materials,params,actual)) return false;
    const auto full=actual;
    auto zero=vertices;
    for (auto& v : zero) std::memset(v.additionalUv,0,sizeof(v.additionalUv));
    if (!skin.SubmitAndReadback(zero,bones,materials,params,expected)) return false;
    params.omitAdditionalUv=true;
    for (unsigned i=0;i<3;++i) {
        if (!skin.SubmitAndReadback(zero,bones,materials,params,actual) ||
            actual.size()!=expected.size() || std::memcmp(actual.data(),expected.data(),actual.size()*sizeof(actual[0]))) return false;
        for (unsigned j=0;j<actual.size();++j)
            if ((vertices[j].type & 0x100u) && actual[j].position[0]!=vertices[j].center[3]) return false;
    }
    params.omitAdditionalUv=false;
    if (!skin.SubmitAndReadback(vertices,bones,materials,params,actual) || actual.size()!=full.size() ||
        std::memcmp(actual.data(),full.data(),full.size()*sizeof(full[0])) || actual.back().additionalUv[3][3]!=132.f ||
        !skin.ReleaseWorkingBuffers()) return false;
    std::puts("PASS zero additional UVs, reused output slots, SDEF and simulated positions");
    return true;
}

bool PositionBlockChecks(gpu::Skinning& skin) {
    constexpr unsigned block = gpu::kVertexBlockSize, tail = 13, count = 9 * block + tail;
    constexpr unsigned sparse = 4 * block + tail;
    std::vector<gpu::Vertex> vertices(count);
    std::vector<std::uint64_t> revisions(10, 1);
    const std::vector<gpu::Bone> bones(1);
    std::vector<gpu::Material> materials(1);
    materials[0].edgeSize = .5f;
    for (unsigned i = 0; i < count; ++i) {
        auto& v = vertices[i];
        v.type = 5;
        v.edgeEnabled = 1;
        v.edgeScale = float(i + 1);
        v.normal[1] = 1.f;
        v.uv[0] = float(i);
        v.additionalUv[3][3] = float(i + 2);
    }
    const auto moveBlock = [&](unsigned index, unsigned revision) {
        revisions[index] = revision;
        for (unsigned i = index * block; i < (std::min)(count, (index + 1) * block); ++i) {
            vertices[i].position[0] = float(i + revision);
            vertices[i].position[1] = -float(revision);
            vertices[i].position[2] = float(i * revision);
        }
    };
    struct Sample {
        std::vector<gpu::Vertex> input;
        std::vector<gpu::Output> output;
    };
    std::vector<Sample> samples;
    gpu::Parameters params{};
    params.edgeDistance = .25f;
    params.positionBase = 1;
    gpu::Ticket last{};
    const auto check = [&](unsigned revision, unsigned uploaded, unsigned copies, unsigned dispatches) {
        params.geometryRevision = revision;
        gpu::Ticket t;
        samples.push_back({vertices, {}});
        const auto bytes = dispatches ? uploaded * sizeof(gpu::Vertex::position) +
                                       ((uploaded + block - 1) / block) * sizeof(std::uint32_t)
                                     : uploaded * sizeof(gpu::Vertex);
        if (!skin.Submit(vertices, bones, materials, params, t, nullptr, 0, &revisions) ||
            t.uploadedVertices != uploaded || t.vertexCopies != copies || t.positionDispatches != dispatches ||
            t.vertexUploadBytes != bytes ||
            !skin.Readback(t, samples.back().output) || samples.back().output.size() != count) {
            std::printf("Position revision=%u slot=%u vertices=%u/%u copies=%u/%u dispatches=%u/%u bytes=%u error=%s\n",
                        revision, t.slot, t.uploadedVertices, uploaded, t.vertexCopies, copies,
                        t.positionDispatches, dispatches, t.vertexUploadBytes, skin.Error());
            return false;
        }
        last = t;
        return true;
    };
    // Seed all three destinations with ordinary, non-UAV uploads first.
    if (!skin.ReleaseWorkingBuffers()) return false;
    for (unsigned i = 0; i < 3; ++i) {
        gpu::Ticket ordinary;
        if (!skin.Submit(vertices, bones, materials, {}, ordinary) ||
            ordinary.uploadedVertices != count || ordinary.positionDispatches) return false;
    }
    if (!check(1, count, 1, 0)) return false;
    const auto first = last;
    moveBlock(0, 2);
    if (!check(2, count, 1, 0)) return false;
    moveBlock(2, 3);
    if (!check(3, count, 1, 0)) return false;

    // Slot 0 missed both earlier edits. The last span covers a full block
    // plus the short tail. Reject malformed input before displacing a ticket.
    moveBlock(4, 4);
    moveBlock(8, 4);
    moveBlock(9, 4);
    params.geometryRevision = 4;
    gpu::Ticket rejected;
    auto* originalInput = skin.InputResource(first);
    vertices.back().type = 6;
    if (!originalInput || skin.Submit(vertices, bones, materials, params, rejected, nullptr, 0, &revisions) ||
        rejected.fence || skin.InputResource(first) != originalInput) return false;
    vertices.back().type = 5;
    // Reject a bad material in the middle of a scatter without consuming
    // the destination slot. A retry uses exactly the same revisions.
    auto& bad = vertices[4 * block + 5];
    bad.material = unsigned(materials.size());
    std::vector<gpu::Output> retained;
    if (skin.Submit(vertices, bones, materials, params, rejected, nullptr, 0, &revisions) ||
        rejected.fence || skin.InputResource(first) != originalInput || !skin.Readback(first, retained) ||
        retained.size() != count ||
        std::memcmp(retained.data(), samples.front().output.data(), count * sizeof(gpu::Output))) return false;
    bad.material = 0;
    if (!check(4, sparse, 0, 1) || last.slot != first.slot || skin.InputResource(first)) return false;

    // A single UV edit invalidates the position-only promise on all three
    // destinations until each has received the changed vertex record.
    ++params.positionBase;
    vertices[6 * block].uv[1] = .625f;
    revisions[6] = 5;
    for (unsigned revision = 5; revision <= 11; ++revision) {
        moveBlock(4, revision);
        if (revision <= 8) {
            moveBlock(0, revision);
            moveBlock(2, revision);
            moveBlock(8, revision);
            moveBlock(9, revision);
        }
        if (revision <= 7) {
            if (!check(revision, sparse + block, 5, 0)) return false;
        } else if (revision <= 10) {
            if (!check(revision, sparse, 0, 1)) return false;
        } else if (!check(revision, block, 1, 0)) return false;
    }
    const auto shared = last;
    if (!check(11, 0, 0, 0) || skin.InputResource(shared) != skin.InputResource(last)) return false;

    // Replay after all ring checks so the reference dispatches cannot evict
    // a tested input. Compare every output byte, including clean gaps and UVs.
    if (!skin.ReleaseWorkingBuffers()) return false;
    params.geometryRevision = params.positionBase = 0;
    std::vector<gpu::Output> full;
    for (unsigned i = 0; i < samples.size(); ++i) {
        const auto& sample = samples[i];
        if (!skin.SubmitAndReadback(sample.input, bones, materials, params, full, &last) ||
            last.uploadedVertices != count || last.positionDispatches || full.size() != count ||
            std::memcmp(full.data(), sample.output.data(), count * sizeof(gpu::Output))) {
            std::printf("Position full-upload comparison failed at sample %u\n", i + 1);
            return false;
        }
    }
    if (!skin.ReleaseWorkingBuffers()) return false;
    std::puts("PASS position scatter, stale slots, UV fallback and full-upload output parity");
    return true;
}
}

int wmain(int argc,wchar_t** argv) {
    if(argc!=2) return 2;
    std::setvbuf(stdout,nullptr,_IONBF,0);
    if (!std::wcscmp(argv[1],L"--view-edges")) {
        gpu::Skinning skin;
        if (!skin.Initialize(true) && !skin.Initialize(false)) {
            std::printf("initialization failed: %s\n",skin.Error());
            return 5;
        }
        std::printf("adapter=%ls\n",skin.AdapterName());
        try {
            ViewEdgeChecks(skin);
            return 0;
        } catch (const std::exception& error) {
            std::printf("view edges failed: %s (%s)\n",error.what(),skin.Error());
            return 6;
        }
    }
    skinning::SetPreference({skinning::Mode::Cpu});
    auto app=std::make_unique<MMDApp>(); g_Block=app.get();
    app->state=MMDAppState{};app->InitDefaults();
    if(!InitMainWindowAndD3D(app.get(),GetModuleHandleW(nullptr),SW_HIDE)) return 3;
    ShowWindow(app->MainWindow(),SW_HIDE);
    LoadModelFile(app.get(),argv[1],false);
    auto* model=app->ModelSlot(0); if(!model) return 4;
    auto& m=*mdl::Mdl(model);
    float world[16]{}; world[0]=world[5]=world[10]=world[15]=1;
    gpu::Skinning gpu;
    if(!gpu.Initialize(true)) {
        std::printf("debug initialization: %s\n",gpu.Error()); return 5;
    }
    std::printf("adapter=%ls vertices=%u bones=%u\n",gpu.AdapterName(),m.vertexCount,m.boneCount);
    std::vector<gpu::Bone> modelBones;
    ViewportBonePreparation bonePreparation(modelBones);
    for(unsigned pose=0;pose<5;++pose) {
        bone_scale::RestoreTransforms(model);
        for(unsigned i=1;i<m.morphCount;++i)if(m.physicsMode!=2||mdl::Morphs(model)[i].type==1){
            mdl::Morphs(model)[i].value=float(pose)*.25f;break;
        }
        if(pose) for(unsigned i=0;i<m.boneCount;++i) {
            auto* mat=mdl::Bones(model)[i].matInit;
            const float a=float((i+pose)%17)*.03125f;
            std::memcpy(mat,world,64); mat[0]=std::cos(a);mat[1]=std::sin(a);mat[4]=-mat[1];mat[5]=mat[0];
            mat[12]=float(i%7)*.125f;mat[13]=float(i%5)*-.25f;
        }
        if(pose>=3 && m.boneCount) {
            bone_scale::SetPose(model,0,{{1.7f,.2f,0,0,.65f,.15f,0,0,1.2f}});
            if(pose==4 && m.boneCount>1)
                bone_scale::SetPose(model,1,{{.8f,0,.1f,.15f,1.6f,0,0,.2f,1.1f}});
            bone_scale::ApplyTransforms(model);
        }
        skinning::SetPreference({skinning::Mode::Cpu});
        UpdateModelVertexBuffers(app.get(),model,world);
        GpuModelInput input;
        if(!PrepareGpuModelInput(app.get(),model,world,input)) return 6;
        GpuModelInput streamed;
        for (unsigned repeat = 0; repeat < 2; ++repeat) {
            auto& stream = bonePreparation.Begin(true);
            if (!PrepareGpuModelInput(app.get(), model, world, streamed, false, &stream)) return 6;
            bonePreparation.Finish();
            if (modelBones.size() != input.bones.size() || (repeat && stream.reused != modelBones.size()) ||
                std::memcmp(modelBones.data(), input.bones.data(), modelBones.size() * sizeof(gpu::Bone))) {
                std::printf("bone mismatch pose=%u repeat=%u reused=%zu\n", pose, repeat, stream.reused);
                return 6;
            }
            std::printf("BONE_PARITY pose=%u repeat=%u reused=%zu bones=%zu exact=1\n",
                        pose, repeat, stream.reused, modelBones.size());
        }
        input.parameters.perVertex = pose != 0;
        input.parameters.geometryRevision = pose + 1;
        unsigned types[6]{};for(auto& v:input.vertices) ++types[v.type&0xff];
        gpu::Ticket ticket;
        if(!gpu.Submit(input.vertices,modelBones,input.materials,input.parameters,ticket)) {
            std::puts(gpu.Error());return 7;
        }
        std::vector<gpu::Output> actual;
        if(!gpu.Readback(ticket,actual)) { std::puts(gpu.Error());return 8; }
        for(unsigned uv=0;uv<=4;++uv) {
            std::vector<unsigned char> compact;
            if(!gpu.SubmitAndReadbackCompact(input.vertices,input.bones,input.materials,
                    input.parameters,uv,compact)) {std::puts(gpu.Error());return 20;}
            const unsigned body=32+16*uv,packedStride=body+16;
            if(compact.size()!=actual.size()*packedStride)return 21;
            for(std::size_t i=0;i<actual.size();++i) {
                if(std::memcmp(compact.data()+packedStride*i,&actual[i],body) ||
                   std::memcmp(compact.data()+packedStride*i+body,actual[i].edgePosition,16))return 22;
            }
            std::printf("PACKED_PARITY pose=%u uv=%u vertices=%zu bytes=%zu exact=1\n",pose,uv,actual.size(),compact.size());
        }
        if(pose==0 && std::getenv("MMS_PACKED_READBACK_BENCHMARK")) {
            input.parameters.geometryRevision=0; // production D3D9 upload policy
            const unsigned body=32+16*m.pmxAdditionalUvCount;
            std::vector<unsigned char> compact,bodyCopy(actual.size()*body),edgeCopy(actual.size()*16);
            for(unsigned block=0;block<4;++block) {
                const bool packed=block==1 || block==2;
                const auto run=[&] {
                    if(packed) {
                        if(!gpu.SubmitAndReadbackCompact(input.vertices,input.bones,input.materials,input.parameters,m.pmxAdditionalUvCount,compact))return false;
                    } else if(!gpu.SubmitAndReadback(input.vertices,input.bones,input.materials,input.parameters,actual))return false;
                    for(std::size_t i=0;i<actual.size();++i) {
                        const auto* src=packed ? compact.data()+i*(body+16) : reinterpret_cast<const unsigned char*>(&actual[i]);
                        std::memcpy(bodyCopy.data()+i*body,src,body);
                        std::memcpy(edgeCopy.data()+i*16,src+(packed ? body : 96),16);
                    }
                    return true;
                };
                for(unsigned warm=0;warm<8;++warm)if(!run())return 23;
                const auto start=std::chrono::steady_clock::now();unsigned frames=0;double elapsed=0;
                do {
                    if(!run())return 24;++frames;
                    elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
                }while(elapsed<2);
                std::printf("PACKED_PERF block=%u compact=%u frames=%u milliseconds=%.6f readback_bytes=%zu\n",
                    block,unsigned(packed),frames,elapsed*1000/frames,actual.size()*(packed ? body+16 : 112));
            }
            input.parameters.geometryRevision=pose+1;
        }
        auto* main=mdl::ResourceAs<IDirect3DVertexBuffer9>(m.vertexBuffer);
        auto* edge=mdl::ResourceAs<IDirect3DVertexBuffer9>(m.vertexBuffer2);
        void* mainData=nullptr;void* edgeData=nullptr;
        if(FAILED(main->Lock(0,0,&mainData,0))) return 9;
        if(FAILED(edge->Lock(0,0,&edgeData,0))) {main->Unlock();return 9;}
        const unsigned stride=m.physicsMode==2 ? 32+16*m.pmxAdditionalUvCount : 32;
        double maximum=0;unsigned errors=0;
        for(unsigned i=0;i<m.vertexCount;++i) {
            const auto* expected=reinterpret_cast<const float*>(static_cast<const char*>(mainData)+stride*i);
            const auto& expectedEdge=static_cast<const mdl::EdgeVertex*>(edgeData)[i];
            const auto* got=reinterpret_cast<const float*>(&actual[i]);
            for(unsigned c=0;c<stride/4;++c) {
                const double delta=std::abs(double(got[c])-expected[c]); maximum=std::max(maximum,delta);
                if(!std::isfinite(got[c]) || delta>2e-5*std::max(1.,std::abs(double(expected[c])))) {
                    if(errors<4) std::printf("vertex=%u component=%u cpu=%.9g gpu=%.9g\n",i,c,expected[c],got[c]);
                    ++errors;
                }
            }
            for(unsigned c=0;c<3;++c) {
                const double delta=std::abs(double(actual[i].edgePosition[c])-expectedEdge.position[c]);maximum=std::max(maximum,delta);
                if(!std::isfinite(actual[i].edgePosition[c]) || delta>2e-5*std::max(1.,std::abs(double(expectedEdge.position[c])))) ++errors;
            }
            if(actual[i].edgeColor!=expectedEdge.diffuse) ++errors;
        }
        std::vector<unsigned char> referenceMain(stride * m.vertexCount);
        std::vector<mdl::EdgeVertex> referenceEdge(m.vertexCount);
        std::memcpy(referenceMain.data(), mainData, referenceMain.size());
        std::memcpy(referenceEdge.data(), edgeData, referenceEdge.size() * sizeof(mdl::EdgeVertex));
        edge->Unlock();main->Unlock();
        // Exercise the production D3D9/MME bridge, not only the compute kernel.
        for (const auto& adapter : skinning::AvailableAdapters()) {
            skinning::SetPreference({skinning::Mode::Adapter, adapter.id, adapter.name});
            UpdateModelVertexBuffers(app.get(), model, world);
            if (skinning::GetStatus().result != skinning::Result::Gpu ||
                skinning::GetStatus().gpuUpdates != 1 ||
                skinning::GetStatus().adapterName != adapter.name) return 14;
            if (mdl::ResourceAs<IDirect3DVertexBuffer9>(m.vertexBuffer) != main ||
                mdl::ResourceAs<IDirect3DVertexBuffer9>(m.vertexBuffer2) != edge) return 15;
            if (FAILED(main->Lock(0, 0, &mainData, 0))) return 16;
            if (FAILED(edge->Lock(0, 0, &edgeData, 0))) { main->Unlock(); return 16; }
            unsigned bridgeErrors = 0;
            for (unsigned v = 0; v < m.vertexCount; ++v) {
                const auto* expected = reinterpret_cast<const float*>(referenceMain.data() + stride * v);
                const auto* got = reinterpret_cast<const float*>(static_cast<const char*>(mainData) + stride * v);
                for (unsigned c = 0; c < stride / 4; ++c)
                    if (!std::isfinite(got[c]) || std::abs(double(got[c]) - expected[c]) >
                        2e-5 * std::max(1., std::abs(double(expected[c])))) {
                        if (bridgeErrors < 4) std::printf("bridge vertex=%u component=%u cpu=%.9g gpu=%.9g\n", v, c, expected[c], got[c]);
                        ++bridgeErrors;
                    }
                const auto& e = static_cast<const mdl::EdgeVertex*>(edgeData)[v];
                for (unsigned c = 0; c < 3; ++c)
                    if (!std::isfinite(e.position[c]) || std::abs(double(e.position[c]) - referenceEdge[v].position[c]) >
                        2e-5 * std::max(1., std::abs(double(referenceEdge[v].position[c])))) {
                        if (bridgeErrors < 4) std::printf("bridge edge=%u component=%u cpu=%.9g gpu=%.9g kernel=%.9g\n",
                            v, c, referenceEdge[v].position[c], e.position[c], actual[v].edgePosition[c]);
                        ++bridgeErrors;
                    }
                if (e.diffuse != referenceEdge[v].diffuse) {
                    if (bridgeErrors < 4) std::printf("bridge edge=%u cpu=%08x gpu=%08x kernel=%08x\n",
                        v, referenceEdge[v].diffuse, e.diffuse, actual[v].edgeColor);
                    ++bridgeErrors;
                }
            }
            edge->Unlock(); main->Unlock();
            std::printf("bridge pose=%u adapter=%ls errors=%u buffer_identity=preserved\n",
                        pose, adapter.name.c_str(), bridgeErrors);
            if (bridgeErrors) return 17;
        }
        std::printf("pose=%u types=%u,%u,%u,%u,%u,%u max_abs_error=%.9g errors=%u\n",pose,types[0],types[1],types[2],types[3],types[4],types[5],maximum,errors);
        if(errors) return 10;
        if (pose == 0 && !TicketLifetimeChecks(gpu, input)) return 25;
        if (pose == 0 && !VertexBlockChecks(gpu)) return 26;
        if (pose == 0) {
            if (!VertexResizeChecks(gpu) || !LinearBoneChecks(gpu) || !AdditionalUvChecks(gpu)) return 29;
            if (!PositionBlockChecks(gpu) || !ColdVertexStreamChecks(gpu)) return 27;
            for (const auto& adapter : gpu::EnumerateAdapters()) {
                if (adapter.name == gpu.AdapterName()) continue;
                gpu::Skinning other;
                std::printf("position update adapter=%ls\n",adapter.name.c_str());
                if (!other.Initialize(true,adapter.id) || !VertexResizeChecks(other) || !LinearBoneChecks(other) || !AdditionalUvChecks(other) ||
                    !PositionBlockChecks(other) || !ColdVertexStreamChecks(other)) return 28;
            }
        }
        // Recycle all three slots repeatedly.
        for(unsigned i=0;i<7;++i)
            if(!gpu.Submit(input.vertices,input.bones,input.materials,input.parameters,ticket)) return 11;
        if(!gpu.Wait(ticket)) return 12;
        std::vector<gpu::Output> reused;
        if(!gpu.Readback(ticket,reused)||reused.size()!=actual.size()||
           std::memcmp(reused.data(),actual.data(),actual.size()*sizeof(gpu::Output))!=0) return 13;
        const auto retired=ticket;
        auto* initializedDevice=gpu.Device();
        if(!gpu.ReleaseWorkingBuffers() || gpu.OutputResource(retired) || gpu.InputResource(retired) || gpu.BoneResource(retired) ||
           gpu.Device()!=initializedDevice) return 18;
        if(!gpu.SubmitAndReadback(input.vertices,input.bones,input.materials,input.parameters,reused,&ticket) ||
           ticket.fence==retired.fence || gpu.OutputResource(retired) || gpu.BoneResource(retired) ||
           !gpu.BoneResource(ticket) || reused.size()!=actual.size() ||
           std::memcmp(reused.data(),actual.data(),actual.size()*sizeof(gpu::Output))!=0) return 19;
    }
    ResetAppState(app.get());ShutdownCleanup(app.get());g_Block=nullptr;
    std::puts("PASS D3D12 skinning, outline, UV and submission reuse");
}
