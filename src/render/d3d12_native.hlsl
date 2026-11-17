struct Vertex {
    float3 position,normal;float2 uv;float4 additionalUv[4];float3 edgePosition;uint edgeColor;
};
StructuredBuffer<Vertex> vertices : register(t0);
StructuredBuffer<Vertex> previousVertices : register(t4);
Texture2D diffuseMap : register(t1);
Texture2D sphereMap : register(t2);
Texture2D toonMap : register(t3);
Texture2D<float> shadowMap : register(t5);
StructuredBuffer<uint> shadowBounds : register(t6);
SamplerState linearWrap : register(s0);
SamplerState linearClamp : register(s1);
cbuffer Draw : register(b0) {
    row_major float4x4 worldViewProjection,worldView;
    float4 lightDirection,lightColor,materialAmbient,emissive,specular,outlineViewport,flags;
    row_major float4x4 previousWorldViewProjection,motionWorldViewProjection,previousWorldView;
    row_major float4x4 shadowProjection,shadowToNative;
    float4 toonColor,lightSpecular,lighting;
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
float4 shadowVS(uint id:SV_VertexID):SV_Position {
    return float4(fittedShadow(mul(float4(vertices[id].position,1),boundsProjection).xyz),1);
}
float shadowVisibility(float3 base) {
    float3 p=fittedShadow(base);
    bool outside=any(abs(p.xy)>1) || p.z<0 || p.z>1;
    float depth=shadowMap.SampleLevel(linearClamp,p.xy*float2(.5,-.5)+.5,0);
    float3 centre=0,extent=1;shadowBox(centre,extent);
    float baseDepth=(depth-.5)*2*extent.z+centre.z;
    // Use the same depth ramp as the DX9 built-in effect, after undoing the fit.
    float4 receiver=mul(float4(base,1),shadowToNative);
    float4 caster=mul(float4(base.xy,baseDepth,1),shadowToNative);
    float difference=max(receiver.z/receiver.w-caster.z/caster.w,0);
    float strength=lighting.z!=0?8000*(1-receiver.y/receiver.w)*.5:1500;
    return outside?1:1-saturate(difference*strength-.3);
}
struct Interpolated {
    float4 position:SV_Position;
    float3 normal:NORMAL;float3 eye:TEXCOORD2;
    float2 uv:TEXCOORD0;float2 additionalUv:TEXCOORD1;
    float4 edgeColor:COLOR0;
    float4 currentClip:TEXCOORD3,previousClip:TEXCOORD4;
    float2 linearDepth:TEXCOORD5;
    float3 shadowPosition:TEXCOORD6;
};
Interpolated vs(uint index:SV_VertexID) {
    Vertex v=vertices[index];Interpolated o;
    float3 p=flags.x!=0 ? v.edgePosition : v.position;
    o.position=mul(float4(p,1),worldViewProjection);
    o.currentClip=mul(float4(p,1),motionWorldViewProjection);
    Vertex old=previousVertices[index];
    float3 oldPosition=flags.x!=0?old.edgePosition:old.position;
    o.previousClip=mul(float4(oldPosition,1),previousWorldViewProjection);
    o.linearDepth=float2(mul(float4(p,1),worldView).z,mul(float4(oldPosition,1),previousWorldView).z);
    o.normal=mul(float4(v.normal,0),worldView).xyz;
    o.eye=-mul(float4(p,1),worldView).xyz;
    o.shadowPosition=mul(float4(v.position,1),shadowProjection).xyz;
    o.uv=v.uv;o.additionalUv=v.additionalUv[0].xy;
    o.edgeColor=float4((v.edgeColor>>16)&255,(v.edgeColor>>8)&255,v.edgeColor&255,v.edgeColor>>24)/255.;
    if (flags.x != 0 && flags.w != 0) {
        const float4 body = mul(float4(v.position, 1), worldViewProjection);
        if (body.w > 1e-5 && o.position.w > 1e-5 && dot(v.edgePosition - v.position, v.normal) > 0) {
            const float2 delta = o.position.xy / o.position.w - body.xy / body.w;
            const float width = length(delta * outlineViewport.xy);
            // Match the DX9 outline shader's subpixel coverage before spatial AA.
            if (width > 1e-5 && width < 1) {
                o.position.xy += delta * (1 / width - 1) * o.position.w;
                o.edgeColor.a *= width;
            }
        }
    }
    return o;
}
struct Pixel {float4 color:SV_Target0;float4 motion:SV_Target1;float4 outline:SV_Target2;};
Pixel result(Interpolated i,float4 color) {
    Pixel o;o.color=color;o.motion=float4(0,0,max(i.linearDepth.x,1e-6),0);
    o.outline = flags.x != 0 ? float4(1, 0, 0, color.a) : 0;
    if(flags.z!=0&&i.currentClip.w>0&&i.previousClip.w>0) {
        float3 current=i.currentClip.xyz/i.currentClip.w,previous=i.previousClip.xyz/i.previousClip.w;
        o.motion=float4((previous.xy-current.xy)*float2(.5,-.5),max(i.linearDepth.x,1e-6),max(i.linearDepth.y,1e-6));
    }
    return o;
}
Pixel ps(Interpolated i) {
    if(flags.x!=0) {clip(i.edgeColor.a-1./255.);return result(i,i.edgeColor);}
    float3 normal=normalize(i.normal);
    float3 direction=normalize(mul(float4(lightDirection.xyz,0),worldView).xyz);
    float amount=dot(normal,-direction)*.5+.5;
    float3 toon=toonMap.Sample(linearClamp,float2(.5,1-saturate(amount))).rgb;
    const float4 textureColor = diffuseMap.Sample(linearWrap, i.uv);
    const float alpha = textureColor.a * materialAmbient.a;
    // DX9 clamps material ambient + emissive before texture modulation in both paths.
    float3 color = saturate(materialAmbient.rgb * lightColor.rgb + emissive.rgb) * textureColor.rgb;
    float visibility=1;
    if(lighting.x!=0) {
        visibility=min(saturate(dot(normal,-direction)*3),lighting.y!=0?shadowVisibility(i.shadowPosition):1);
    } else color*=toon;
    if(flags.y!=0) {
        float2 uv=flags.y==3 ? i.additionalUv : float2(normal.x*.5+.5,.5-normal.y*.5);
        float3 sphere=sphereMap.Sample(linearWrap,uv).rgb;
        color=flags.y==2 ? color+sphere : color*sphere;
    }
    float power=specular.w==0?.1:specular.w;
    float3 highlight=saturate(specular.rgb*lightSpecular.rgb*pow(saturate(dot(normal,normalize(-direction+normalize(i.eye)))),power));
    if(lighting.x!=0) color=color*lerp(toonColor.rgb,1,visibility)+highlight*visibility;
    else color+=highlight;
    clip(alpha-1./255.); return result(i,float4(color,alpha));
}
