struct Vertex {
    float3 position; float edgeScale;
    float3 normal; uint type;
    float2 uv; uint edgeEnabled; uint material;
    int4 bones;
    float4 weights;
    float4 center, r0, r1;
    float4 additionalUv[4];
};
// Shared with include/mikumikustudio/d3d12_skinning.hpp (gpu::Bone).
// flags bit 0 marks the affine extension (stretch = H of the polar
// decomposition A = H * R, normalMatrix = (linear)^-T) valid. A record with
// flags 0 - the default - keeps the legacy rigid path below untouched, so
// older submissions that fill only transformMatrix and quaternion behave
// exactly as before.
struct Bone {
    row_major float4x4 transformMatrix; float4 quaternion;
    float4 stretch[3]; float4 normalMatrix[3];
    uint flags; uint3 reserved;
    float4 qdefRotation;
};
struct Material { float4 edgeColor; float edgeSize, edgeDistance; uint pmd, opaqueEdge; };
struct Output {
    float3 position, normal; float2 uv;
    float4 additionalUv[4];
    float3 edgePosition; uint edgeColor;
};
StructuredBuffer<Vertex> vertices : register(t0);
StructuredBuffer<Material> materials : register(t2);
RWStructuredBuffer<Output> results : register(u0);
float3 edgePosition(float3 position, float3 normal, uint enabled, float scale,
                    float size, uint isPmd, float distanceToModel) {
    if(enabled==0) return position-normal*.004999999888241291;
    if(isPmd!=0) return position+normal*distanceToModel;
    precise float3 amount=distanceToModel*normal;
    amount*=scale; amount*=size;
    return position+amount;
}
#ifdef MMS_VIEW_EDGES
// The second SRV holds the final post-skin result for this dispatch.
StructuredBuffer<Output> deformed : register(t1);
cbuffer Parameters : register(b0) { uint vertexCount, modelVertexCount, materialCount; };
[numthreads(64,1,1)]
void main(uint3 id:SV_DispatchThreadID) {
    uint i=id.x; if(i>=vertexCount) return;
    Output o=deformed[i];
    if(i<modelVertexCount) {
        Vertex v=vertices[i];
        Material m=materials[min(v.material,materialCount-1)];
        float3 edgeNormal=o.normal;
        if((v.type&0x200)!=0 && v.edgeEnabled!=0) {
            float3 priorOffset=o.edgePosition-o.position;
            float priorLen2=dot(priorOffset,priorOffset);
            if(priorLen2>1e-12) edgeNormal=priorOffset*rsqrt(priorLen2);
        }
        o.edgePosition=edgePosition(o.position,edgeNormal,v.edgeEnabled,v.edgeScale,m.edgeSize,m.pmd,m.edgeDistance);
    }
    results[i]=o;
}
#else
StructuredBuffer<Bone> bones : register(t1);
cbuffer Parameters : register(b0) {
    uint vertexCount, boneCount, materialCount;
    float edgeDistance;
    uint opaqueEdge, pmd, perVertex, perVertexCamera;
    float3 cameraPosition;
    float edgeFovFactor;
    uint omitAdditionalUv;
    uint smoothOutline;
};
bool validBone(int index) { return index>=0 && (uint)index<boneCount; }
bool affineBone(int index) {
    // HLSL boolean operators need not short-circuit. Clamp the address even
    // when the logical result is false: PMD uses 65535 for a missing bone,
    // and root SRVs do not provide descriptor bounds checking.
    uint safeIndex=(uint)clamp(index,0,(int)boneCount-1);
    return validBone(index) && (bones[safeIndex].flags&1)!=0;
}
float3 transform(float3 p, int index, bool position) {
    if (!validBone(index)) return 0;
    row_major float4x4 m=bones[index].transformMatrix;
    precise float3 v=p.x*m[0].xyz;
    v+=p.y*m[1].xyz; v+=p.z*m[2].xyz;
    if(position) v+=m[3].xyz;
    return v;
}
// All BDEF variants need both products. Load the rigid rows and flag
// once per bone, retaining the inverse-transpose path for affine normals.
bool linearPair(int index, float3 p, float3 n, out float3 pos, out float3 normal) {
    pos=normal=0;
    if (!validBone(index)) return false;
    row_major float4x4 m=bones[index].transformMatrix;
    precise float3 v=p.x*m[0].xyz;
    v+=p.y*m[1].xyz; v+=p.z*m[2].xyz; v+=m[3].xyz;
    pos=v;
    bool affine=(bones[index].flags&1)!=0;
    if (affine) {
        m[0]=bones[index].normalMatrix[0];
        m[1]=bones[index].normalMatrix[1];
        m[2]=bones[index].normalMatrix[2];
    }
    precise float3 u=n.x*m[0].xyz;
    u+=n.y*m[1].xyz; u+=n.z*m[2].xyz;
    normal=u;
    return affine;
}
// Stretch of one bone: identity when the record carries no affine data.
float3x3 boneStretch(int index) {
    if (!affineBone(index)) return float3x3(1,0,0, 0,1,0, 0,0,1);
    return float3x3(bones[index].stretch[0].xyz,
                    bones[index].stretch[1].xyz,
                    bones[index].stretch[2].xyz);
}
// v * adj(h) for symmetric h (adj(h) = det(h) * inverse(h)). The SDEF normal
// divides by det(h) implicitly: det(h) > 0 and the result is normalized right
// after, so only the direction matters and no per-vertex inverse is needed.
float3 adjugateMul(float3 v, float3x3 h) {
    float a=h._11, b=h._22, c=h._33, d=h._12, e=h._13, f=h._23;
    float3 adj0=float3(b*c-f*f, e*f-d*c, d*f-e*b);
    float3 adj1=float3(e*f-d*c, a*c-e*e, d*e-a*f);
    float3 adj2=float3(d*f-e*b, d*e-a*f, a*b-d*d);
    precise float3 result=v.x*adj0;
    result+=v.y*adj1; result+=v.z*adj2;
    return result;
}
float3 normalizeSafe(float3 v) {
    precise float len=sqrt(((v.x*v.x)+(v.y*v.y))+(v.z*v.z));
    return len>0 ? v*(1/len) : v;
}
float4 quaternion(int index) {
    // D3DXQuaternionRotationMatrix(zero matrix) selects X as largest diagonal.
    return index>=0 && (uint)index<boneCount ? bones[index].quaternion : float4(.5,0,0,0);
}
float3 rotate(float3 v, float4 q) {
    precise float xx=q.x*q.x, yy=q.y*q.y, zz=q.z*q.z;
    precise float xy=q.x*q.y, xz=q.x*q.z, yz=q.y*q.z;
    precise float wx=q.w*q.x, wy=q.w*q.y, wz=q.w*q.z;
    float3 r0=float3(1-2*(yy+zz),2*(xy+wz),2*(xz-wy));
    float3 r1=float3(2*(xy-wz),1-2*(xx+zz),2*(yz+wx));
    float3 r2=float3(2*(xz+wy),2*(yz-wx),1-2*(xx+yy));
    precise float3 result=v.x*r0; result+=v.y*r1; result+=v.z*r2;
    return result;
}
uint edgeColor(float4 c, uint opaque) {
    uint4 b=uint4(int4(c*255))&255;
    if(opaque!=0) b.w=255;
    return (b.w<<24)|(b.x<<16)|(b.y<<8)|b.z;
}
float4 quaternionProduct(float4 a,float4 b) {
    return float4(a.w*b.xyz+b.w*a.xyz+cross(a.xyz,b.xyz),a.w*b.w-dot(a.xyz,b.xyz));
}
void qdef(Vertex v,out float3 position,out float3 normal) {
    float4 real=0,dual=0,reference=0;
    float3x3 stretch=(float3x3)0;
    float total=0; bool first=true;
    [unroll] for(uint j=0;j<4;++j) {
        int index=v.bones[j]; float weight=v.weights[j];
        if(!validBone(index) || weight==0 || !isfinite(weight)) continue;
        float4 q=bones[index].qdefRotation;
        if(dot(q,q)<1e-12) continue;
        if(first) { reference=q; first=false; }
        float signedWeight=dot(reference,q)<0 ? -weight : weight;
        real+=q*signedWeight;
        dual+=quaternionProduct(float4(bones[index].transformMatrix[3].xyz,0),q)*(.5*signedWeight);
        stretch+=boneStretch(index)*weight; total+=weight;
    }
    float len=dot(real,real);
    if(len<=1e-12 || !isfinite(len) || abs(total)<1e-8) { position=v.position;normal=v.normal;return; }
    real/=sqrt(len);dual/=sqrt(len);stretch/=total;
    float4 translation=quaternionProduct(dual,float4(-real.xyz,real.w));
    position=rotate(mul(v.position,stretch),real)+2*translation.xyz;
    float determinant=dot(stretch[0],cross(stretch[1],stretch[2]));
    normal=abs(determinant)>1e-12 ? adjugateMul(v.normal,stretch)/determinant : v.normal;
    normal=normalizeSafe(rotate(normal,real));
}
[numthreads(64,1,1)]
void main(uint3 id:SV_DispatchThreadID) {
    uint i=id.x; if(i>=vertexCount) return;
    Vertex v=vertices[i]; Output o=(Output)0;
    bool simulatedPosition=(v.type&0x100)!=0;
    bool hasSmoothNormal=(smoothOutline!=0) && !simulatedPosition && ((v.type&0x200)!=0);
    v.type&=0xff;
    float3 smoothIn=hasSmoothNormal ? float3(vertices[i].center.w,vertices[i].r0.w,vertices[i].r1.w) : v.normal;
    float3 edgeNormal=v.normal;
    if(v.type==0) {
        bool affine=linearPair(v.bones.x,v.position,v.normal,o.position,o.normal);
        if(affine) o.normal=normalizeSafe(o.normal);
        if(hasSmoothNormal) {
            float3 sp;
            bool sa=linearPair(v.bones.x,v.position,smoothIn,sp,edgeNormal);
            edgeNormal=sa ? normalizeSafe(edgeNormal) : edgeNormal;
        } else edgeNormal=o.normal;
    } else if(v.type==1) {
        precise float w1=1-v.weights.x;
        float3 px,py,nx,ny;
        bool ay=linearPair(v.bones.y,v.position,v.normal,py,ny);
        bool ax=linearPair(v.bones.x,v.position,v.normal,px,nx);
        o.position=py*w1+px*v.weights.x;
        o.normal=ny*w1+nx*v.weights.x;
        if(ax||ay) o.normal=normalizeSafe(o.normal);
        if(hasSmoothNormal) {
            float3 sp,snx,sny;
            bool say=linearPair(v.bones.y,v.position,smoothIn,sp,sny);
            bool sax=linearPair(v.bones.x,v.position,smoothIn,sp,snx);
            edgeNormal=sny*w1+snx*v.weights.x;
            if(sax||say) edgeNormal=normalizeSafe(edgeNormal);
        } else edgeNormal=o.normal;
    } else if(v.type==2) {
        // Position starts with y, normal with x. Keep the original addition
        // order while consuming each bone's rows once, even at zero weight.
        float3 p,n,ny;
        bool ay=linearPair(v.bones.y,v.position,v.normal,p,ny);
        precise float3 pos=p*v.weights.y;
        bool ax=linearPair(v.bones.x,v.position,v.normal,p,n);
        pos+=p*v.weights.x;
        precise float3 normal=n*v.weights.x;
        normal+=ny*v.weights.y;
        bool az=linearPair(v.bones.z,v.position,v.normal,p,n);
        pos+=p*v.weights.z;
        normal+=n*v.weights.z;
        bool aw=linearPair(v.bones.w,v.position,v.normal,p,n);
        pos+=p*v.weights.w;
        normal+=n*v.weights.w;
        o.position=pos;
        o.normal=normal;
        if(ax||ay||az||aw) o.normal=normalizeSafe(o.normal);
        if(hasSmoothNormal) {
            float3 sp,sn,sny;
            bool say=linearPair(v.bones.y,v.position,smoothIn,sp,sny);
            bool sax=linearPair(v.bones.x,v.position,smoothIn,sp,sn);
            precise float3 smoothSum=sn*v.weights.x+sny*v.weights.y;
            bool saz=linearPair(v.bones.z,v.position,smoothIn,sp,sn);
            smoothSum+=sn*v.weights.z;
            bool saw=linearPair(v.bones.w,v.position,smoothIn,sp,sn);
            smoothSum+=sn*v.weights.w;
            edgeNormal=(sax||say||saz||saw) ? normalizeSafe(smoothSum) : smoothSum;
        } else edgeNormal=o.normal;
    } else if(v.type==3) {
        precise float w1=1-v.weights.x;
        float4 q0=quaternion(v.bones.x),q1=quaternion(v.bones.y);
        precise float signDot=((q1.x*q0.x+q1.w*q0.w)+q1.y*q0.y)+q1.z*q0.z;
        precise float4 q=signDot>=0 ? (q1-q0)*w1+q0 : (q1+q0)*(-w1)+q0;
        precise float len=sqrt(((q.x*q.x+q.y*q.y)+q.z*q.z)+q.w*q.w);
        q=len>0 ? q*(1/len) : float4(0,0,0,1);
        // Keep the 48-byte SDEF payload out of the common BDEF load.
        v.center=vertices[i].center;
        v.r0=vertices[i].r0;
        v.r1=vertices[i].r1;
        precise float3 pc=transform(v.center.xyz,v.bones.x,true)*v.weights.x+transform(v.center.xyz,v.bones.y,true)*w1;
        precise float3 arms=transform(v.r0.xyz,v.bones.x,false)*v.weights.x+transform(v.r1.xyz,v.bones.y,false)*w1;
        precise float3 pivot=((arms+pc)+pc)*.5;
        if(!affineBone(v.bones.x) && !affineBone(v.bones.y)) {
            // Legacy exact path: rotations only, quaternion straight from the
            // matrices, normal without inverse transpose or normalization.
            o.position=rotate(v.position-v.center.xyz,q)+pivot;
            o.normal=rotate(v.normal,q);
            edgeNormal=hasSmoothNormal ? rotate(smoothIn,q) : o.normal;
        } else {
            // Affine path: delta = (position-center) * Hblend * Rblend, and
            // the normal follows the inverse transpose of that composite
            // (Hblend symmetric, so (H*R)^-T = H^-1 * R).
            precise float3x3 h=boneStretch(v.bones.x)*v.weights.x+boneStretch(v.bones.y)*w1;
            precise float3 d=mul(v.position-v.center.xyz,h);
            o.position=rotate(d,q)+pivot;
            o.normal=normalizeSafe(rotate(adjugateMul(v.normal,h),q));
            edgeNormal=hasSmoothNormal ? normalizeSafe(rotate(adjugateMul(smoothIn,h),q)) : o.normal;
        }
    } else if(v.type==4) {
        qdef(v,o.position,o.normal);
        if(hasSmoothNormal) {
            Vertex sv=v; sv.normal=smoothIn;
            float3 sp; qdef(sv,sp,edgeNormal);
        } else edgeNormal=o.normal;
    } else if(v.type==5) {
        o.position=v.position; o.normal=v.normal; edgeNormal=o.normal;
    }
    [branch] if(simulatedPosition)
        o.position=float3(vertices[i].center.w,vertices[i].r0.w,vertices[i].r1.w);
    o.uv=v.uv;
    // Keep all four zero writes when skipping reads. The output slot may
    // contain UVs from a previous model or a post-skin deformer.
    [branch] if (!omitAdditionalUv) {
        [unroll] for(uint j=0;j<4;++j) o.additionalUv[j]=vertices[i].additionalUv[j];
    }
    Material m=materials[min(v.material,materialCount-1)];
    float modelDistance=perVertex!=0 ? m.edgeDistance : edgeDistance;
    if(perVertexCamera!=0) modelDistance=length(o.position-cameraPosition)*edgeFovFactor;
    uint modelPmd=perVertex!=0 ? m.pmd : pmd;
    uint modelOpaque=perVertex!=0 ? m.opaqueEdge : opaqueEdge;
    o.edgeColor=modelPmd!=0 ? 0xff000000 : edgeColor(m.edgeColor,modelOpaque);
    o.edgePosition=edgePosition(o.position,edgeNormal,v.edgeEnabled,v.edgeScale,m.edgeSize,modelPmd,modelDistance);
    results[i]=o;
}
#endif
