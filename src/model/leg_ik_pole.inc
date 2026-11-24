#if !MMD_ORIGINAL_PROFILE
// Each FK-driven link turns its solved subchain about the line to the effector.
static void ApplyLinkPole(D3& d3, mdl::BoneRecord* bones, const std::vector<int>& path, size_t index, bool pmx2) {
    auto& effector = bones[path.front()];
    auto& pivot = bones[path[index-1]];
    auto& driver = bones[path[index]];
    if (driver.slotIndex >= 0 || driver.twistEnable ||
        (driver.flags & mdl::kBoneFlagFixedAxis) || (!pmx2 && IsKnee(driver))) return;
    const float* q = driver.physicsQuat;
    if (q[0]*q[0] + q[1]*q[1] + q[2]*q[2] < 1e-12f) return;
    const auto normalize = [](float v[3]) {
        const float n = std::sqrt(Dot3X87(v,v));
        if (!std::isfinite(n) || n < 1e-6f) return false;
        for (int i=0;i<3;++i) v[i] /= n;
        return true;
    };
    const auto rejectAxis = [](float v[3], const float axis[3]) {
        const float along = Dot3X87(v,axis);
        for (int i=0;i<3;++i) v[i] -= along*axis[i];
    };
    float origin[3], pivotPoint[3], endPoint[3], axis[3], bend[3], restAxis[3], pole[3];
    WorldPos(origin,driver); WorldPos(pivotPoint,pivot); WorldPos(endPoint,effector);
    for (int i=0;i<3;++i) {
        axis[i]=endPoint[i]-origin[i]; bend[i]=pivotPoint[i]-origin[i];
        restAxis[i]=effector.position[i]-driver.position[i];
        pole[i]=pivot.position[i]-driver.position[i];
    }
    if (!normalize(axis) || !normalize(restAxis)) return;
    rejectAxis(bend,axis); if (!normalize(bend)) return;
    rejectAxis(pole,restAxis);
    if (!normalize(pole)) {
        // Collinear rest chains follow the forward direction in MMD model space.
        pole[0]=0; pole[1]=0; pole[2]=-1;
        rejectAxis(pole,restAxis);
        if (!normalize(pole)) {
            pole[0]=1; pole[1]=pole[2]=0;
            rejectAxis(pole,restAxis);
            if (!normalize(pole)) return;
        }
    }

    // Interpret the virtual pole in the authored FK frame, carried by
    // its parent. A scaled/sheared parent cannot use a transpose as inverse.
    const float* parent = driver.matWorld;
    for (int i=0;i<3;++i) for (int j=i;j<3;++j)
        if (std::abs(Dot3X87(parent+i*4,parent+j*4) - (i==j ? 1.f : 0.f)) > 1e-4f) return;
    float cross[3];
    Cross3X87(cross,parent,parent+4);
    if (Dot3X87(cross,parent+8) < 0.f) return;
    D3DXMATRIXF authored, worldPole;
    MatRotQuat(d3,&authored,q);
    d3.mul(&worldPole,&authored,reinterpret_cast<const D3DXMATRIXF*>(parent));
    float desired[3];
    for (int i=0;i<3;++i)
        desired[i]=pole[0]*worldPole.m[0][i]+pole[1]*worldPole.m[1][i]+pole[2]*worldPole.m[2][i];
    rejectAxis(desired,axis); if (!normalize(desired)) return;
    Cross3X87(cross,bend,desired);
    const float angle = std::atan2(Dot3X87(axis,cross),Dot3X87(bend,desired));
    if (!std::isfinite(angle) || std::abs(angle)<1e-6f) return;

    const float sine = std::sin(angle*.5f);
    const float turn[4]={Dot3X87(parent,axis)*sine,Dot3X87(parent+4,axis)*sine,
                         Dot3X87(parent+8,axis)*sine,std::cos(angle*.5f)};
    D3DXMATRIXF rotation, before, after;
    MatRotQuat(d3,&rotation,turn);
    std::memcpy(&before,driver.matLocal,sizeof(before));
    d3.mul(&after,&before,&rotation);
    for (int i=0;i<3;++i) {
        after.m[3][i]=before.m[3][i];
        for (int j=0;j<3;++j) after.m[3][i]+=driver.position[j]*(before.m[j][i]-after.m[j][i]);
    }
    std::memcpy(driver.matLocal,&after,sizeof(after));
    d3.quatFromMatrix(driver.rotQuat2,&after);
    // Rotate the actual solved world transforms. CCD may omit intermediary
    // bones, so rebuilding those cached transforms from local FK could move
    // the effector before applying the requested rotation.
    const float worldTurn[4]={axis[0]*sine,axis[1]*sine,axis[2]*sine,turn[3]};
    D3DXMATRIXF worldRotation;
    MatRotQuat(d3,&worldRotation,worldTurn);
    for (size_t n=index+1; n-- > 0;) {
        auto& joint=bones[path[n]];
        std::memcpy(&before,joint.matInit,sizeof(before));
        d3.mul(&after,&before,&worldRotation);
        for (int i=0;i<3;++i) {
            after.m[3][i]=origin[i];
            for (int j=0;j<3;++j) after.m[3][i]+=(before.m[3][j]-origin[j])*worldRotation.m[j][i];
        }
        std::memcpy(joint.matInit,&after,sizeof(after));
        std::memcpy(joint.matExtra,&after,sizeof(after));
        if (n!=index) {
            std::memcpy(joint.matWorld,bones[path[n+1]].matInit,sizeof(joint.matWorld));
            joint.matWorld[12]=joint.matWorld[13]=joint.matWorld[14]=0;
        }
    }
}
void ApplyIkPoles(D3& d3, const mdl::IkChain& ik, mdl::BoneRecord* bones, int count, int physicsMode, bool pmx2) {
    if (!ik.links || ik.linkCount < 1 || !ik.iterations || !(ik.maxAngle > 0) ||
        !ValidBoneIndex(ik.targetBone,count)) return;
    bool hasFkInput=false;
    for (unsigned i=0;i<ik.linkCount;++i) {
        if (ik.links[i]>=count) return;
        const auto* q=bones[ik.links[i]].physicsQuat;
        hasFkInput |= q[0]*q[0]+q[1]*q[1]+q[2]*q[2]>1e-12f;
    }
    if (!hasFkInput) return;
    const int root=ik.links[ik.linkCount-1];
    if (bones[root].parent >= count) return;
    // PMX may omit intermediary bones from the CCD link table. Preserve their
    // local transforms and carry them through the same rigid rotation.
    std::vector<int> path;
    int joint=ik.targetBone;
    for (;;) {
        if (!ValidBoneIndex(joint,count) || path.size() >= static_cast<size_t>(count) ||
            !CopyGate(bones[joint],physicsMode) || bones[joint].slotIndex >= 0) return;
        path.push_back(joint);
        if (joint==root) break;
        joint=bones[joint].parent;
    }
    size_t cursor=1;
    for (unsigned i=0;i<ik.linkCount;++i) {
        while (cursor<path.size() && path[cursor]!=ik.links[i]) ++cursor;
        if (cursor==path.size()) return;
        ++cursor;
    }
    cursor=path.size();
    for (int i=ik.linkCount-1;i>=0;--i) {
        while (path[--cursor]!=ik.links[i]) {}
        if (cursor>=2) ApplyLinkPole(d3,bones,path,cursor,pmx2);
    }
}
#endif
