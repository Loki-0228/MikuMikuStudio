// Keep the DX12 compare, tie break, depth calculation and index gather intact.
// SPIR-V places SRVs and UAVs in a single binding namespace.
#define register(slot) MMS_BIND_##slot
#define MMS_BIND_t0 register(t0)
#define MMS_BIND_t1 register(t1)
#define MMS_BIND_u0 register(u2)
#define MMS_BIND_u1 register(u3)
#define MMS_BIND_b0 CONSTANTS
#define cbuffer [[vk::push_constant]] cbuffer
#define main sortPass
#include "../render/d3d12_sort.hlsl"
#undef main

[numthreads(64, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    // Even finite coordinates can overflow the depth transform. Never gather
    // an out-of-range padding key if a NaN broke the comparison order.
    if (mode == 2 && tid.x < triangleCount) {
        uint2 key = keys[tid.x];
        if (key.y >= triangleCount || !isfinite(asfloat(key.x))) {
            sortedIndices[3 * tid.x] = 0xffffffffu;
            return;
        }
    }
    sortPass(tid);
}
