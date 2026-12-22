R"hlsl(
// Attenuate nearly edge-on fitted triangles using the projected surface
// facing, independent of the mesh's shading normals.
float shellCoverage(float3 view, bool perspective) {
    float3 n = cross(ddx(view),ddy(view));
    float3 ray = perspective ? view : float3(0,0,1);
    float facing = abs(dot(n,ray))*rsqrt(max(1e-26,dot(n,n)*dot(ray,ray)));
    return dot(view,view)>0 ? smoothstep(.001,.014,facing) : 1;
}
)hlsl"
