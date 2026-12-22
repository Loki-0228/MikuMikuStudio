// Shared by the original snapshot, the still-leased snapshot after reset,
// and a new snapshot of the reopened PMM.
void CheckMorph21Values(const MmsSceneApiV1& api, MmsHandle handle, MmsObjectRef object) {
    MmsSpan rows{}, bodies{};
    Check(api.readChannel(api.context,handle,object,MMS_CHANNEL_MORPHS,&rows)==MMS_OK &&
          rows.count==10 && rows.stride==sizeof(MmsMorphV1) &&
          api.readChannel(api.context,handle,object,MMS_CHANNEL_RIGIDS,&bodies)==MMS_OK &&
          bodies.count==3 && bodies.stride==sizeof(MmsRigidV1),"read PMX 2.1 typed references from one lease");
    const auto* m=static_cast<const MmsMorphV1*>(rows.data);
    const auto* r=static_cast<const MmsRigidV1*>(bodies.data);
    for (int i=6; i<10; ++i) {
        const bool flip=i%2==0;
        Check(!Empty(m[i].id) && Same(m[i].sourceId,m[i].id) && m[i].value==0 &&
              m[i].kind==(flip?MMS_MORPH_FLIP:MMS_MORPH_IMPULSE) &&
              m[i].elements.stride==(flip?sizeof(MmsMorphFlipElementV1):sizeof(MmsMorphImpulseElementV1)) &&
              m[i].elements.count==(i<8?3:0) && (!m[i].elements.count || m[i].elements.data),
              "populated and empty PMX 2.1 definitions have stable type, stride and identity");
    }
    const auto* choices=static_cast<const MmsMorphFlipElementV1*>(m[6].elements.data);
    Check(Same(choices[0].morph,m[4].id) && Same(choices[1].morph,m[0].id) && Same(choices[2].morph,m[4].id) &&
          choices[0].weight==-.125f && choices[1].weight==1.375f && choices[2].weight==.25f &&
          !choices[0].reserved && !choices[1].reserved && !choices[2].reserved,
          "flip preserves duplicate targets, ordering and replacement weights");
    const auto* kicks=static_cast<const MmsMorphImpulseElementV1*>(m[7].elements.data);
    const float v[3][3]={{1,-2,3.5f},{},{0,.125f,.5f}}, t[3][3]={{-4.25f,5,-6},{},{0,-.5f,.25f}};
    Check(!Empty(r[2].id) && Same(kicks[0].rigid,r[2].id) && Same(kicks[1].rigid,r[1].id) &&
          Empty(kicks[2].rigid),"impulse resolves body IDs and preserves the unbound row");
    for (int i=0;i<3;++i)
        Check(kicks[i].local==unsigned(i==0) && !kicks[i].reserved &&
              !std::memcmp(kicks[i].velocity,v[i],sizeof(v[i])) && !std::memcmp(kicks[i].torque,t[i],sizeof(t[i])),
              "authored impulse vectors, body space and the zero reset are exact");
}

void CheckMorph21Snapshot(const MmsSceneApiV1& api, MmsObjectRef object, mdl::ModelRecord& model,
                          const MmsSnapshotV1& original) {
    auto& flip=model.morphs[6];
    auto& kick=model.morphs[7];
    const auto native=reinterpret_cast<mikumikustudio::pmx21::Impulse*>(kick.impulse2Entries);
    Check(flip.groupCount==3 && flip.groupEntries && kick.offsetCount==3 && native,
          "loader preserved the complete PMX 2.1 input");
    MmsSceneQueryV1 only{Header<MmsSceneQueryV1>(),MMS_STAGE_BIND,MMS_SCENE_CURRENT_TIME,MMS_CHANNEL_MORPHS};
    only.objects={&object,1,sizeof(object),1};
    const auto acquire=[&](MmsSnapshotV1& snap) {
        Check(api.acquire(api.context,&only,&snap)==MMS_OK,"morph-only query needs no rigid or physics channel");
        MmsSpan rows{};
        Check(api.readChannel(api.context,snap.handle,object,MMS_CHANNEL_MORPHS,&rows)==MMS_OK &&
              rows.count==10 && rows.stride==sizeof(MmsMorphV1),"morph-only snapshot contains the requested model");
        return static_cast<const MmsMorphV1*>(rows.data);
    };
    MmsSnapshotV1 saved{}, changed{}, refreshed{};
    const auto* before=acquire(saved);
    const auto dirty=[&] {
        MmsSceneRevisionsV1 stamps{Header<MmsSceneRevisionsV1>()};
        Check(api.queryRevisions(api.context,object,MMS_OBJECT_MODEL,0,&stamps)==MMS_OK,
              "query bind revisions without capturing a new snapshot");
        return stamps.dirtyChannels;
    };
    const auto previousDirty=dirty();
    Check(!(previousDirty&MMS_CHANNEL_MORPHS),"a successful morph capture acknowledges its channel");
    auto* originalTable=model.morphs;
    std::vector<mdl::MorphRecord> moved(originalTable,originalTable+model.morphCount);
    model.morphs=moved.data();
    const auto movedDirty=dirty();
    model.morphs=originalTable;
    Check(movedDirty==(previousDirty|MMS_CHANNEL_MORPHS),"morph table relocation invalidates only observed morphs");
    auto* originalBodies=model.rigidTable;
    std::vector<mdl::RigidRecord> movedBodies(originalBodies,originalBodies+model.rigidCount);
    model.rigidTable=movedBodies.data();
    const auto movedBodyDirty=dirty();
    MmsSnapshotV1 partial{};
    acquire(partial);
    api.release(api.context,partial.handle);
    const auto afterPartial=dirty();
    model.rigidTable=originalBodies;
    constexpr auto physics=MMS_CHANNEL_RIGIDS|MMS_CHANNEL_SHAPES|MMS_CHANNEL_JOINTS;
    Check(movedBodyDirty==(previousDirty|physics|MMS_CHANNEL_MORPHS) &&
          afterPartial==(previousDirty|physics),"refreshing impulse references preserves pending physics changes");
    MmsSceneQueryV1 restore=only;
    restore.channels=physics|MMS_CHANNEL_MORPHS;
    MmsSnapshotV1 all{};
    Check(api.acquire(api.context,&restore,&all)==MMS_OK && dirty()==previousDirty,
          "recapturing the referenced channels clears the pending changes");
    api.release(api.context,all.handle);
    const auto* first=static_cast<const MmsMorphImpulseElementV1*>(before[7].elements.data);
    MmsSpan rigid{};
    Check(api.readChannel(api.context,original.handle,object,MMS_CHANNEL_RIGIDS,&rigid)==MMS_OK &&
          Same(first[0].rigid,static_cast<const MmsRigidV1*>(rigid.data)[2].id),
          "morph-only query resolves the same rigid ID as full geometry");
    native[0].torque[2]=9.25f;
    const auto* after=acquire(changed);
    native[0].torque[2]=-6;
    Check(changed.structureRevision>saved.structureRevision && saved.sceneRevision==changed.sceneRevision &&
          first[0].torque[2]==-6 && static_cast<const MmsMorphImpulseElementV1*>(after[7].elements.data)[0].torque[2]==9.25f,
          "an impulse-only change advances the bind revision and keeps leased elements immutable");
    flip.groupEntries[1].weight=-2.5f;
    // Keep the other payload unchanged relative to 'changed' for this digest check.
    native[0].torque[2]=9.25f;
    const auto* latest=acquire(refreshed);
    flip.groupEntries[1].weight=1.375f;
    native[0].torque[2]=-6;
    Check(refreshed.structureRevision>changed.structureRevision &&
          static_cast<const MmsMorphFlipElementV1*>(latest[6].elements.data)[1].weight==-2.5f &&
          static_cast<const MmsMorphFlipElementV1*>(after[6].elements.data)[1].weight==1.375f,
          "a flip-only change advances the bind revision without rewriting the old choices");
    api.release(api.context,refreshed.handle);
    api.release(api.context,changed.handle);
    api.release(api.context,saved.handle);
    const auto reject=[&](auto& field, auto bad, MmsResult expected) {
        const auto old=field;
        field=bad;
        MmsSnapshotV1 out{};
        out.handle=12345;
        const auto result=api.acquire(api.context,&only,&out);
        field=old;
        Check(result==expected && out.handle==12345,"invalid morph payload leaves the output untouched");
    };
    reject(flip.groupEntries[0].morphIndex,-1,MMS_E_FAILED);
    reject(flip.groupEntries[0].morphIndex,int(model.morphCount),MMS_E_FAILED);
    reject(flip.groupEntries[0].weight,std::numeric_limits<float>::infinity(),MMS_E_FAILED);
    reject(flip.groupEntries,nullptr,MMS_E_FAILED);
    reject(native[0].local,2,MMS_E_FAILED);
    reject(native[0].rigid,-2,MMS_E_FAILED);
    reject(native[0].rigid,int(model.rigidCount),MMS_E_FAILED);
    reject(native[0].velocity[1],std::numeric_limits<float>::quiet_NaN(),MMS_E_FAILED);
    reject(native[0].torque[2],std::numeric_limits<float>::infinity(),MMS_E_FAILED);
    reject(kick.impulse2Entries,nullptr,MMS_E_FAILED);
    reject(kick.offsetCount,-1,MMS_E_FAILED);
    reject(model.rigidTable,nullptr,MMS_E_NOT_READY);
    CheckMorph21Values(api,original.handle,object);
    std::puts("PASS PMX 2.1 typed morph definitions, generation, leases and malformed references");
}
