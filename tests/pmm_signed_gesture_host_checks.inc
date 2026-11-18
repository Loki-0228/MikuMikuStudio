// Real hidden host, production PMM writer/reader, explicitly bound common history.
#if !MMD_ORIGINAL_PROFILE
namespace pmm_signed_gesture_host {
namespace nf = negative_frames;
template<class K> K* At(K* pool, unsigned frame) {
    for (unsigned i=pool[0].next; i; i=pool[i].next)
        if (pool[i].frame==frame) return pool+i;
    return nullptr;
}
template<class K> void Seed(K* pool) {
    pool[0].selected=0; pool[0].next=1;
    pool[1]=pool[0]; pool[1].frame=12; pool[1].previous=0; pool[1].next=2; pool[1].selected=1;
    pool[2]=pool[0]; pool[2].frame=31; pool[2].previous=1; pool[2].next=0; pool[2].selected=0;
}
template<class K> void Same(K* pool, unsigned frame, K expected) {
    auto* key=At(pool,frame);
    Check(key!=nullptr,"PMM retains the moved positive key at the exact frame");
    auto actual=*key; actual.previous=expected.previous=0; actual.next=expected.next=0;
    Check(std::memcmp(&actual,&expected,sizeof(K))==0,"PMM retains the complete positive payload and selection");
}
auto Negative(MMDApp& app) {
    ext::Document document; nf::Capture(app,document);
    const auto* row=ext::Find(document,nf::kPmmKey);
    Check(row!=nullptr,"signed gesture fixture contains negative keys");
    return row->value;
}
void Models(MMDApp& app,const std::filesystem::path& directory) {
    const auto pmx=directory/L"signed-rig.pmx";
    WritePmmNameBoundaryPmx(pmx,{L"Arm",L"Center"},{L"Smile"},L"SignedRig",L"SignedRig",
        std::uint16_t(kPmxRotatableBoneFlag|mdl::kBoneFlagMovable|mdl::kBoneFlagVisible));
    const auto originalPmx=EncodingFileBytes(pmx);
    constexpr float position[]{3.25f,-2.f,7.f};
    for(int playhead:{-5,17}) {
        ResetAppState(&app); LoadModelFile(&app,pmx.c_str(),false);
        auto* model=app.ModelSlot(0);
        Check(model&&app.CameraMode()==0,"load signed rig through the production PMX loader");
        auto* record=mdl::Mdl(model);
        Check(BeginModelFramePasteUndo(model,0,8,false,false),"open positive model fixture registration");
        ResetBoneKeyCursor(model);
        RegisterDuplicateBoneKey(model,0,12,position,kDuplicateSourceInterpolationA,true);
        RegisterDuplicateBoneKey(model,1,31,position,kDuplicateSourceInterpolationB,false);
        Check(RegisterMorphKeyAtIndex(model,0,12,.625f),"register positive morph fixture");
        RegisterDisplayKeyCurrent(model,12);
        record->boneTable[0].trans[0]=8.5f;
        Check(nf::RegisterBone(model,0,-10)&&nf::RegisterMorph(model,0,-10,.875f),"register negative bone and morph fixture");
        record->loadComplete=0;
        Check(nf::RegisterDisplay(model,-10),"register negative hidden model fixture");
        record->loadComplete=1;
        ClearDuplicateKeyMarks(model);
        FindDuplicateBoneKey(model,0,12)->allocated=1;
        FindDuplicateMorphKey(model,0,12)->allocated=1;
        auto* display=At(record->displayKeys,12);
        Check(display!=nullptr,"positive display fixture exists"); display->allocated=1;
        Check(nf::SelectCell(&app,-10,0,false),"select the negative column anchor"); nf::SelectColumns(&app);
        app.CurrentFrame()=playhead; app.TimelineStartFrame()=-20;
        const auto before=Negative(app);
        {
            plugins::StorageStore storage; plugins::SharedHistory history(storage);
            plugins::NativePoseTestBinding binding(app,history);
            nf::BeginDrag(&app); nf::Drag(&app,3);
            Check(nf::NativeDragOffset(&app)==3&&FindDuplicateBoneKey(model,0,12)&&Negative(app)==before,
                  "model signed preview leaves actual serialized keys unchanged");
            nf::EndDrag(&app);
            Check(history.UndoCount()==1&&FindDuplicateBoneKey(model,0,15)&&FindDuplicateMorphKey(model,0,15)&&At(record->displayKeys,15),
                  "model signed release moves all three positive families atomically");
            const auto expected=Negative(app);
            Check(expected!=before&&nf::Earliest(&app)==-7,"signed release moves the negative keys by the same offset");
            Check(history.History(false)==MMS_OK&&Negative(app)==before&&FindDuplicateBoneKey(model,0,12),"model signed undo restores negative and positive keys");
            Check(history.History(true)==MMS_OK&&Negative(app)==expected,"model signed redo restores committed negative payloads");
            const auto project=directory/(L"signed-model-"+std::to_wstring(playhead)+L".pmm");
            Check(SaveSceneCopy(&app,project.c_str()),"save model signed gesture with the real PMM writer");
            Check(history.Reset()==MMS_OK,"release model fixture journal before scene replacement");
            for(unsigned cycle=0;cycle<2;++cycle) {
                const auto path=cycle?directory/(L"signed-model-resaved-"+std::to_wstring(playhead)+L".pmm"):project;
                if(cycle) Check(SaveSceneCopy(&app,path.c_str()),"resave reopened model gesture scene");
                Check(LoadSceneFile(path.c_str()),"reload model gesture scene through the production PMM loader");
                model=app.ModelSlot(0); Check(model!=nullptr,"PMM reopens the original model resource"); record=mdl::Mdl(model);
                Check(Negative(app)==expected,"model PMM preserves moved negative bone morph and display payloads");
                CheckDuplicateBoneKey(model,0,15,position,kDuplicateSourceInterpolationA,true,"moved bone curve and physics survive PMM");
                CheckDuplicateBoneKey(model,1,31,position,kDuplicateSourceInterpolationB,false,"stationary bone curve survives PMM");
                auto* morph=FindDuplicateMorphKey(model,0,15); auto* shown=At(record->displayKeys,15);
                Check(morph&&morph->value==.625f&&morph->allocated&&shown&&shown->visible&&shown->allocated,
                      "PMM preserves moved morph value, display state and marks");
                Check(!FindDuplicateBoneKey(model,0,12)&&!FindDuplicateMorphKey(model,0,12)&&!At(record->displayKeys,12)&&app.CurrentFrame()==playhead,
                      "model PMM has no obsolete positive positions and restores the signed playhead");
            }
        }
        Check(EncodingFileBytes(pmx)==originalPmx,"signed gesture save and reopen never rewrites the source PMX");
        std::printf("PASS real signed gesture PMM roundtrip playhead=%d bone/morph/display\n",playhead);
    }
}
void Run(MMDApp& app,const std::filesystem::path& directory) {
    for(int playhead:{-5,17}) {
        ResetAppState(&app);
        app.CameraMode()=1; app.CurrentFrame()=playhead; app.TimelineStartFrame()=-20;
        app.CameraPositionX()=2.25f; app.CameraDistance()=-42;
        for(auto kind:{nf::Global::Camera,nf::Global::Light,nf::Global::Shadow,nf::Global::Gravity})
            Check(nf::RegisterGlobal(&app,kind,-10),"seed negative global keys in the real host");
        Check(nf::SelectCell(&app,-10,0,false),"select the negative column anchor"); nf::SelectColumns(&app);
        Seed(app.CameraKeys()); Seed(app.LightKeys()); Seed(app.ShadowKeys()); Seed(app.GravityKeys());
        auto& camera=app.CameraKeys()[1]; camera.distance=-67; camera.eye[0]=7.25f; camera.fov=53;
        for(unsigned lane=0;lane<6;++lane) {
            camera.interpolation[0][lane]=std::uint8_t(12+lane);
            camera.interpolation[1][lane]=std::uint8_t(24+lane);
            camera.interpolation[2][lane]=std::uint8_t(91+lane);
            camera.interpolation[3][lane]=std::uint8_t(103+lane);
        }
        app.LightKeys()[1].color[0]=.375f;
        app.ShadowKeys()[1].distance=.125f;
        app.GravityKeys()[1].acceleration=7.75f;
        const auto before=Negative(app);
        {
            plugins::StorageStore storage; plugins::SharedHistory history(storage);
            plugins::NativePoseTestBinding binding(app,history);
            SetWindowPos(app.MainWindow(),nullptr,0,0,1000,900,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
            app.SidebarWidth()=600; app.TimelineStartFrame()=-20; PanelPaint(&app);
            SendMessageW(app.MainWindow(),WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(232,165));
            Check(GetCapture()==app.MainWindow()&&nf::BoundDragActive(&app),"production window owns the signed mouse gesture");
            SendMessageW(app.MainWindow(),WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(271,165));
            Check(nf::NativeDragOffset(&app)==3&&app.CameraKeys()[1].frame==12&&Negative(app)==before,
                  "real host preview leaves both serialized storage halves unchanged");
            SendMessageW(app.MainWindow(),WM_LBUTTONUP,0,MAKELPARAM(271,165));
            Check(history.UndoCount()==1&&app.CameraKeys()[1].frame==15,"release commits one signed history node");
            Check(history.History(false)==MMS_OK&&app.CameraKeys()[1].frame==12&&Negative(app)==before,
                  "undo restores both signed storage halves before saving");
            Check(history.History(true)==MMS_OK&&app.CameraKeys()[1].frame==15,"redo restores the moved signed keys");
            const auto expected=Negative(app);
            Check(expected!=before&&nf::Earliest(&app)==-7,"signed release moves the negative keys by the same offset");
            const auto expectedCamera=app.CameraKeys()[1]; const auto expectedLight=app.LightKeys()[1];
            const auto expectedShadow=app.ShadowKeys()[1]; const auto expectedGravity=app.GravityKeys()[1];
            const auto project=directory/(L"signed-gesture-"+std::to_wstring(playhead)+L".pmm");
            Check(SaveSceneCopy(&app,project.c_str()),"save actual PMM after signed gesture redo");
            const auto saved=Read(project); const auto* savedKeys=ext::Find(saved,nf::kPmmKey);
            Check(savedKeys&&savedKeys->value==expected,"PMM contains the exact committed negative payload");
            Check(history.History(false)==MMS_OK&&Negative(app)==before,"save leaves the committed gesture undoable");
            Check(history.Reset()==MMS_OK,"release fixture history before replacing its scene");
            Check(LoadSceneFile(project.c_str()),"reopen actual signed gesture PMM");
            Check(Negative(app)==expected,"PMM reload restores exact negative frames and payloads");
            Same(app.CameraKeys(),15,expectedCamera); Same(app.LightKeys(),15,expectedLight);
            Same(app.ShadowKeys(),15,expectedShadow); Same(app.GravityKeys(),15,expectedGravity);
            Check(!At(app.CameraKeys(),12)&&At(app.CameraKeys(),31)&&app.CurrentFrame()==playhead,
                  "reopen removes old key position, keeps stationary key and signed cursor");
            const auto second=directory/(L"signed-gesture-resaved-"+std::to_wstring(playhead)+L".pmm");
            Check(SaveSceneCopy(&app,second.c_str())&&LoadSceneFile(second.c_str()),"save and reopen the moved scene a second time");
            Check(Negative(app)==expected,"negative timeline survives a second production PMM cycle");
            Same(app.CameraKeys(),15,expectedCamera);
        }
        std::printf("PASS real signed gesture PMM roundtrip playhead=%d camera/light/shadow/gravity\n",playhead);
    }
    Models(app,directory);
}
}
#endif
