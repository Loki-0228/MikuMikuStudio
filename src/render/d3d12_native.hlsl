struct Vertex {
    float3 position,normal;float2 uv;float4 additionalUv[4];float3 edgePosition;uint edgeColor;
};
StructuredBuffer<Vertex> vertices : register(t0);
StructuredBuffer<Vertex> previousVertices : register(t4);
Texture2D diffuseMap : register(t1);
Texture2D sphereMap : register(t2);
Texture2D toonMap : register(t3);
SamplerState linearWrap : register(s0);
SamplerState linearClamp : register(s1);
cbuffer Draw : register(b0) {
    row_major float4x4 worldViewProjection,worldView;
    float4 lightDirection,lightColor,materialAmbient,emissive,specular,outlineViewport,flags;
    row_major float4x4 previousWorldViewProjection,motionWorldViewProjection,previousWorldView;
};
struct Interpolated {
    float4 position:SV_Position;
    float3 normal:NORMAL;float3 eye:TEXCOORD2;
    float2 uv:TEXCOORD0;float2 additionalUv:TEXCOORD1;
    float4 edgeColor:COLOR0;
    float4 currentClip:TEXCOORD3,previousClip:TEXCOORD4;
    float2 linearDepth:TEXCOORD5;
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
    // Match the legacy material clamp through the default light level.
    // Apply only the added light above that level before the texture multiply.
    const float defaultLight = 0.602f;
    const float3 baseLight = saturate(materialAmbient.rgb * min(lightColor.rgb, defaultLight) + emissive.rgb);
    const float3 extraLight = materialAmbient.rgb * max(0, lightColor.rgb - defaultLight);
    float3 color = max(0, baseLight + extraLight) * toon * textureColor.rgb;
    if(flags.y!=0) {
        float2 uv=flags.y==3 ? i.additionalUv : float2(normal.x*.5+.5,.5-normal.y*.5);
        float3 sphere=sphereMap.Sample(linearWrap,uv).rgb;
        color=flags.y==2 ? color+sphere : color*sphere;
    }
    color+=specular.rgb*lightColor.rgb*pow(saturate(dot(normal,normalize(-direction+normalize(i.eye)))),max(specular.w,.0001));
    clip(alpha-1./255.); return result(i,float4(color,alpha));
}
