// Included in the public SDK-only probe. The host supplies no object or array pointers.
namespace morph21_probe {
bool Same(MmsId a,MmsId b){return a.lo==b.lo&&a.hi==b.hi;}
template<class T> bool IsV1(const T& value){
    return value.h.size==sizeof(T)&&value.h.major==1&&!value.h.minor;
}
template<class T> bool Rows(const MmsSpan& rows,uint64_t count){
    return rows.recordVersion==1&&rows.stride==sizeof(T)&&rows.count==count&&(!count||rows.data);
}
struct Capture {
    MmsSceneApiV1 scene{};
    MmsEvaluationApiV1 eval{};
    MmsSnapshotV1 snapshot{};
    MmsHandle source{};
    ~Capture(){
        if(source)eval.release(eval.context,source);
        if(snapshot.handle)scene.release(scene.context,snapshot.handle);
    }
};
MmsResult Verify(const MmsHostV1& host){
    Capture capture;
    auto& scene=capture.scene;
    auto& eval=capture.eval;
    if(const auto r=host.queryService(host.context,S("mms.scene"),1,0,sizeof(scene),&scene))return r;
    if(const auto r=host.queryService(host.context,S("mms.scene.evaluate"),1,0,sizeof(eval),&eval))return r;
    if(!IsV1(scene)||!IsV1(eval)||!scene.acquire||!scene.objects||!scene.readChannel||!scene.release||
       !eval.createSourceChannels||!eval.describeSourceChannels||!eval.morphAt||!eval.sampleMorph||!eval.release)
        return MMS_E_VERSION;
    MmsSceneQueryV1 query{H<MmsSceneQueryV1>(),MMS_STAGE_BIND,MMS_SCENE_CURRENT_TIME,
                          MMS_CHANNEL_MORPHS|MMS_CHANNEL_RIGIDS};
    if(const auto r=scene.acquire(scene.context,&query,&capture.snapshot))return r;
    const auto handle=capture.snapshot.handle;
    MmsSpan models{},definitions{},bodies{};
    if(!handle||!IsV1(capture.snapshot))return MMS_E_FAILED;
    if(const auto r=scene.objects(scene.context,handle,&models))return r;
    if(!Rows<MmsObjectV1>(models,1))return MMS_E_FAILED;
    const auto& model=*static_cast<const MmsObjectV1*>(models.data);
    const auto object=model.object;
    if(model.kind!=MMS_OBJECT_MODEL||!object.generation||Same(object.id,{}))return MMS_E_FAILED;
    if(const auto r=scene.readChannel(scene.context,handle,object,MMS_CHANNEL_MORPHS,&definitions))return r;
    if(const auto r=scene.readChannel(scene.context,handle,object,MMS_CHANNEL_RIGIDS,&bodies))return r;
    if(!Rows<MmsMorphV1>(definitions,10)||!Rows<MmsRigidV1>(bodies,3))return MMS_E_FAILED;
    const auto* morph=static_cast<const MmsMorphV1*>(definitions.data);
    const auto* rigid=static_cast<const MmsRigidV1*>(bodies.data);
    if(!Rows<MmsMorphFlipElementV1>(morph[6].elements,3)||!Rows<MmsMorphImpulseElementV1>(morph[7].elements,3)||
       !Rows<MmsMorphFlipElementV1>(morph[8].elements,0)||!Rows<MmsMorphImpulseElementV1>(morph[9].elements,0))
        return MMS_E_FAILED;
    const auto* flip=static_cast<const MmsMorphFlipElementV1*>(morph[6].elements.data);
    const auto* impulses=static_cast<const MmsMorphImpulseElementV1*>(morph[7].elements.data);
    const unsigned targets[]={4,0,4};
    const float choices[]={-.125f,1.375f,.25f};
    const MmsId bodyIds[]={rigid[2].id,rigid[1].id,{}};
    if(Same(bodyIds[0],{})||Same(bodyIds[1],{})||Same(bodyIds[0],bodyIds[1]))return MMS_E_FAILED;
    const float velocity[][3]={{1,-2,3.5f},{},{0,.125f,.5f}};
    const float torque[][3]={{-4.25f,5,-6},{},{0,-.5f,.25f}};
    for(unsigned i=0;i<3;++i){
        const auto& e=impulses[i];
        if(!Same(flip[i].morph,morph[targets[i]].id)||flip[i].weight!=choices[i]||flip[i].reserved||
           !Same(e.rigid,bodyIds[i])||e.local!=(i==0?1u:0u)||e.reserved||
           std::memcmp(e.velocity,velocity[i],sizeof(e.velocity))||std::memcmp(e.torque,torque[i],sizeof(e.torque)))
            return MMS_E_FAILED;
    }
    std::puts("Timeline DLL PMX 2.1 definitions PASS: ordered flip, impulses, empty spans");
    const MmsEvaluationSourceQueryV1 request{H<MmsEvaluationSourceQueryV1>(),object};
    const auto mask=MMS_EVALUATION_CAP_MORPH_WEIGHTS;
    if(const auto r=eval.createSourceChannels(eval.context,&request,mask,&capture.source))return r;
    const auto source=capture.source;
    MmsEvaluationSourceInfoV1 info{};
    if(const auto r=eval.describeSourceChannels(eval.context,source,&info))return r;
    if(!IsV1(info)||!Same(object.id,info.object.id)||object.generation!=info.object.generation||
       info.flags!=mask||info.morphCount!=definitions.count||info.boneCount)return MMS_E_FAILED;
    const uint32_t kinds[]={1,3,4,8,2,0,9,10,9,10};
    MmsId ids[10]{};
    for(uint32_t i=0;i<info.morphCount;++i){
        MmsEvaluationMorphV1 actual{};
        if(const auto r=eval.morphAt(eval.context,source,i,&actual))return r;
        if(!IsV1(morph[i])||morph[i].kind!=kinds[i]||morph[i].value!=0||Same(morph[i].id,{})||
           !IsV1(actual)||!Same(actual.id,morph[i].id)||actual.kind!=morph[i].kind||actual.flags!=morph[i].flags)
            return MMS_E_FAILED;
        ids[i]=actual.id;
    }
    scene.release(scene.context,handle);
    capture.snapshot.handle=0;
    MmsSpan retired{};
    if(scene.objects(scene.context,handle,&retired)!=MMS_E_STALE||
       scene.readChannel(scene.context,handle,object,MMS_CHANNEL_MORPHS,&retired)!=MMS_E_STALE)return MMS_E_FAILED;

    // Only copied IDs and an independent evaluation source survive the bind lease.
    for(uint32_t i=6;i<10;++i){
        MmsMorphWeightV1 root{},key{};
        if(const auto r=eval.sampleMorph(eval.context,source,ids[i],{0,1},&root))return r;
        if(const auto r=eval.sampleMorph(eval.context,source,ids[i],{12,30},&key))return r;
        const float expected=i==6?.625f:i==7?.375f:0.f;
        if(!IsV1(root)||!IsV1(key)||root.value!=0||key.value!=expected)return MMS_E_FAILED;
    }
    std::puts("Timeline DLL PMX 2.1 weights PASS: matching IDs, frame 12 flip=0.625 impulse=0.375");
    if(const auto r=eval.release(eval.context,source))return r;
    capture.source=0;
    MmsMorphWeightV1 stale{H<MmsMorphWeightV1>(),-8.f,0};
    if(eval.sampleMorph(eval.context,source,ids[6],{12,30},&stale)!=MMS_E_NOT_FOUND||stale.value!=-8.f)
        return MMS_E_FAILED;
    std::puts("Timeline DLL PMX 2.1 release PASS: expired bind and evaluation handles rejected");
    return MMS_OK;
}
}
extern "C" MmsResult MMS_CALL UiCheckMorph21(){
    if(const auto r=Ready())return r;
    return Guard([]{return morph21_probe::Verify(current->host);});
}
