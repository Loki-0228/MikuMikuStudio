StructuredBuffer<MmsDx12GeometryVertex> vertices : register(t0);
StructuredBuffer<MmsDx12GeometryVertex> previousVertices : register(t4);
Texture2D diffuseMap : register(t1);
Texture2D sphereMap : register(t2);
Texture2D toonMap : register(t3);
Texture2D<float> shadowMap : register(t5);
StructuredBuffer<uint> shadowBounds : register(t6);
Texture2D<float> shadowFilterSrc : register(t7);
RWTexture2D<float> shadowFilterDst : register(u1);
SamplerState linearWrap : register(s0);
SamplerState linearClamp : register(s1);
cbuffer Draw : register(b0) {
    row_major float4x4 worldViewProjection : packoffset(c0);
    row_major float4x4 worldView : packoffset(c4);
    float4 lightDirection : packoffset(c8);
    float4 lightColor : packoffset(c9);
    float4 materialAmbient : packoffset(c10);
    float4 emissive : packoffset(c11);
    float4 specular : packoffset(c12);
    float4 outlineViewport : packoffset(c13);
    float4 flags : packoffset(c14);
    row_major float4x4 previousWorldViewProjection : packoffset(c15);
    row_major float4x4 motionWorldViewProjection : packoffset(c19);
    row_major float4x4 previousWorldView : packoffset(c23);
    row_major float4x4 shadowProjection : packoffset(c27);
    row_major float4x4 shadowToNative : packoffset(c31);
    float4 toonColor : packoffset(c35);
    float4 lightSpecular : packoffset(c36);
    float4 lighting : packoffset(c37);
    uint halfTransparentModel : packoffset(c42.w);
    float isAccessory : packoffset(c48.w);
    float4 sphereMultiply : packoffset(c62);
    float4 sphereAdd : packoffset(c63);
};
// Ordered float keys allow min/max reduction of the current skinned vertices.
uint orderedFloat(float v) { uint b=asuint(v);return (b&0x80000000)?~b:(b^0x80000000); }
float unorderedFloat(uint b) { return asfloat((b&0x80000000)?(b^0x80000000):~b); }
void shadowBox(out float3 centre,out float3 extent) {
    float3 lo=float3(unorderedFloat(shadowBounds[0]),unorderedFloat(shadowBounds[1]),unorderedFloat(shadowBounds[2]));
    float3 hi=float3(unorderedFloat(shadowBounds[3]),unorderedFloat(shadowBounds[4]),unorderedFloat(shadowBounds[5]));
    centre=(lo+hi)*.5;
    extent=max((hi-lo)*.525,float3(.01,.01,.01));
    extent.xy=max(max(extent.x,extent.y),1.0);
    extent.z=max(extent.z,.5);
}
float3 fittedShadow(float3 p) {
    float3 centre=0,extent=1;shadowBox(centre,extent);
    return (p-centre)/extent*float3(1,1,.5)+float3(0,0,.5);
}
cbuffer ShadowPass : register(b1) {
    row_major float4x4 boundsProjection;
    uint boundsVertexCount;float3 boundsPadding;
};
cbuffer ShadowFilterPass : register(b2) {
    uint2 shadowFilterSize;
    int2 shadowFilterAxis;
    float shadowFilterSide;
    float3 shadowFilterPad;
};
RWStructuredBuffer<uint> boundsOutput : register(u0);
[numthreads(128,1,1)]
void shadowBoundsCS(uint id:SV_DispatchThreadID) {
    if(id>=boundsVertexCount)return;
    float3 p=mul(float4(vertices[id].position,1),boundsProjection).xyz;
    if(!all(isfinite(p)))return;
    for(uint axis=0;axis<3;++axis) {
        InterlockedMin(boundsOutput[axis],orderedFloat(p[axis]));
        InterlockedMax(boundsOutput[axis+3],orderedFloat(p[axis]));
    }
}
[numthreads(8,8,1)]
void shadowPrefilterCS(uint3 id:SV_DispatchThreadID) {
    if(id.x>=shadowFilterSize.x || id.y>=shadowFilterSize.y)return;
    int2 p=int2(id.xy);
    int2 hi=int2(shadowFilterSize)-1;
    int2 a=clamp(p-shadowFilterAxis,int2(0,0),hi);
    int2 b=clamp(p+shadowFilterAxis,int2(0,0),hi);
    float v=shadowFilterSide*(shadowFilterSrc.Load(int3(a,0))+shadowFilterSrc.Load(int3(b,0)))+
            (1.0-2.0*shadowFilterSide)*shadowFilterSrc.Load(int3(p,0));
    shadowFilterDst[p]=v;
}
float4 shadowVS(uint id:SV_VertexID):SV_Position {
    return float4(fittedShadow(mul(float4(vertices[id].position,1),boundsProjection).xyz),1);
}
float shadowVisibility(float3 base) {
    float3 p=fittedShadow(base);
    bool outside=any(abs(p.xy)>1) || p.z<0 || p.z>1;
    if(outside) return 1;
    float2 uv=p.xy*float2(.5,-.5)+.5;
    float3 centre=0,extent=1;shadowBox(centre,extent);
    // Use the same depth ramp as the DX9 built-in effect, after undoing the fit.
    float4 receiver=mul(float4(base,1),shadowToNative);
    float receiverDepth=receiver.z/receiver.w;
    float strength=lighting.z!=0?8000*(1-receiver.y/receiver.w)*.5:1500;
    if(lighting.w==0) {
        float depth=shadowMap.SampleLevel(linearClamp,uv,0);
        float baseDepth=(depth-.5)*2*extent.z+centre.z;
        float4 caster=mul(float4(base.xy,baseDepth,1),shadowToNative);
        float difference=max(receiverDepth-caster.z/caster.w,0);
        return 1-saturate(difference*strength-.3);
    }
    uint mapW=1,mapH=1;
    shadowMap.GetDimensions(mapW,mapH);
    float2 texel=1.0/float2(max(mapW,1u),max(mapH,1u));
    float sum=0;
    [unroll] for(int y=-1;y<=1;++y) {
        [unroll] for(int x=-1;x<=1;++x) {
            float depth=shadowMap.SampleLevel(linearClamp,uv+float2(x,y)*texel,0);
            float baseDepth=(depth-.5)*2*extent.z+centre.z;
            float4 caster=mul(float4(base.xy,baseDepth,1),shadowToNative);
            float difference=max(receiverDepth-caster.z/caster.w,0);
            sum+=1-saturate(difference*strength-.3);
        }
    }
    return sum/9.0;
}
MmsDx12GeometryVaryings vs(uint index:SV_VertexID) {
    return MmsDx12ProjectGeometryVertex(vertices[index], previousVertices[index], worldViewProjection, worldView,
        motionWorldViewProjection, previousWorldViewProjection, previousWorldView, shadowProjection, flags, outlineViewport);
}

MmsDx12GeometryVaryings zplotVS(uint index : SV_VertexID) {
    MmsDx12GeometryVaryings o = vs(index);
    o.position = float4(fittedShadow(o.shadowPosition), 1);
    return o;
}

float zplotPS(MmsDx12GeometryVaryings input) : SV_Target0 { return input.position.z; }

struct Pixel {float4 color:SV_Target0;float4 motion:SV_Target1;float4 outline:SV_Target2;};
Pixel result(MmsDx12GeometryVaryings i,float4 color) {
    Pixel o;o.color=color;o.motion=float4(0,0,max(i.linearDepth.x,1e-6),0);
    o.outline = flags.x == 1 ? float4(1, 0, 0, color.a) : 0;
    if(flags.z!=0&&i.currentClip.w>0&&i.previousClip.w>0) {
        float3 current=i.currentClip.xyz/i.currentClip.w,previous=i.previousClip.xyz/i.previousClip.w;
        o.motion=float4((previous.xy-current.xy)*float2(.5,-.5),max(i.linearDepth.x,1e-6),max(i.linearDepth.y,1e-6));
    }
    return o;
}
Pixel ps(MmsDx12GeometryVaryings i) {
    if (flags.x >= 2) {
        // The model edge stream supplies diffuse alpha; its white PNG 114
        // texture modulates that alpha. Accessories use the material directly.
        float alpha = flags.x == 2 ? i.edgeColor.a * (166.0 / 255.0) : materialAmbient.a;
        clip(alpha - 1.0 / 255.0);
        return result(i, float4(saturate(materialAmbient.rgb * lightColor.rgb), alpha));
    }
    if (flags.x == 1) {clip(i.edgeColor.a-1./255.);return result(i,i.edgeColor);}
    float3 normal=normalize(i.normal);
    float3 direction=normalize(mul(float4(lightDirection.xyz,0),worldView).xyz);
    const float4 textureColor = diffuseMap.Sample(linearWrap, i.uv);
    float alpha = textureColor.a * materialAmbient.a;
    // DX9 clamps material ambient + emissive before texture modulation in both paths.
    float3 color = saturate(materialAmbient.rgb * lightColor.rgb + emissive.rgb) * textureColor.rgb;
    float visibility=1;
    if(lighting.x!=0) {
        visibility=min(saturate(dot(normal,-direction)*3),lighting.y!=0?shadowVisibility(i.shadowPosition):1);
    } else {
        float3 towardLight = -direction;
        float2 toonUv = float2(.5, .5 - .5 * dot(normal, towardLight));
        if (!isAccessory) {
            // DX9 transforms the camera-space vertex normal into both toon coordinates.
            // Its affine transform commutes with interpolation, normalizing again does not.
            float3 up = any(towardLight.xz != 0) ? float3(0, 1, 0) : float3(0, 0, -1);
            float3 horizontal = normalize(cross(up, towardLight));
            toonUv = .5 + .5 * float2(dot(i.normal, horizontal), -dot(i.normal, towardLight));
        }
        color *= toonMap.Sample(linearClamp, toonUv).rgb;
    }
    if(flags.y!=0) {
        // DX9 generates model sphere coordinates per vertex, before interpolation.
        float2 sphereNormal = isAccessory ? normal.xy : i.normal.xy;
        float2 uv = flags.y == 3 ? i.additionalUv.xy : sphereNormal * float2(.5, -.5) + .5;
        float4 sphere = sphereMap.Sample(linearWrap, uv);
        float weight = sphereMultiply.a + sphereAdd.a;
        float3 tinted = sphere.rgb * sphereMultiply.rgb + sphereAdd.rgb;
        color = flags.y == 2 ? color + tinted * weight : color * lerp(1, tinted, weight);
        // Both the additive and multiplicative model stages modulate coverage.
        if (!isAccessory) alpha *= sphere.a;
    }
    if (halfTransparentModel) alpha = .5;
    float power=specular.w==0?.1:specular.w;
    float3 highlight=saturate(specular.rgb*lightSpecular.rgb*pow(saturate(dot(normal,normalize(-direction+normalize(i.eye)))),power));
    if(lighting.x!=0) color=color*lerp(toonColor.rgb,1,visibility)+highlight*visibility;
    else color+=highlight;
    clip(alpha-1./255.); return result(i,float4(color,alpha));
}

float4 psColor(MmsDx12GeometryVaryings input) : SV_Target0 { return ps(input).color; }
