// Drive only the real workspace child. The DLL has no native row numbers,
// host key pointers or grid lease. Compare the actual preview pixels to the
// ABI candidates and re-read the committed marks after dispatch.
void CheckPanelMarquee(MMDApp& app,const PointerFixture& f,HWND child,MmsHandle region,uint32_t bone=UINT32_MAX){
    const auto& probe=f.probe;
    MarqueeGesture m{app,f,region};
    const bool model=bone!=UINT32_MAX;
    const double scale=f.grid.targetDpi/96.;
    const auto at=[&](int frame,unsigned row){
        const double x=model?16.+4.*(frame+10.):12.+8.*frame;
        return POINT{std::lround(x*scale),std::lround((10.+16.*row)*scale)};
    };
    const auto key=[&](unsigned kind,int frame){
        return MmsSelectionKeyV1{kind,model?uint32_t(app.SelectedModelSlot()):UINT32_MAX,bone,frame,0};
    };
    const auto cam=key(MMS_TIMELINE_CAMERA,4),tail=key(MMS_TIMELINE_CAMERA,6);
    const auto light=key(MMS_TIMELINE_LIGHT,4),shadow=key(MMS_TIMELINE_SHADOW,4);
    const auto a=key(MMS_TIMELINE_BONE,-10),b=key(MMS_TIMELINE_BONE,-6);
    const auto zero=key(MMS_TIMELINE_BONE,0),last=key(MMS_TIMELINE_BONE,12);
    const SelectedTimelineKeys markers=model?SelectedTimelineKeys{a,b,zero,last}:SelectedTimelineKeys{cam,tail,light,shadow};
    const SelectedTimelineKeys roots{key(MMS_TIMELINE_CAMERA,0),key(MMS_TIMELINE_LIGHT,0),
                                     key(MMS_TIMELINE_SHADOW,0),key(MMS_TIMELINE_GRAVITY,0)};
    bool folded=false;
    const auto mask=[&](const SelectedTimelineKeys& keys){
        unsigned bits=0;
        const auto& reference=folded?roots:markers;
        for(unsigned i=0;i<reference.size();++i)for(const auto& k:keys)
            if(!std::memcmp(&reference[i],&k,sizeof(k)))bits|=1u<<i;
        return bits;
    };
    const auto painted=[&](int step,const SelectedTimelineKeys& wanted){
        RECT bounds{};
        Require(GetClientRect(child,&bounds),"read the workspace panel print size");
        const auto dc=GetDC(child);
        const auto copy=CreateCompatibleDC(dc);
        const auto image=CreateCompatibleBitmap(dc,bounds.right,bounds.bottom);
        Require(dc&&copy&&image,"prepare the local rectangle drawing check");
        const auto old=SelectObject(copy,image);
        SendMessageW(child,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(copy),PRF_CLIENT);
        unsigned bits=0;
        for(unsigned i=0;i<(folded?3:markers.size());++i){
            const auto p=folded?at(0,i):at(markers[i].frame,model?1:markers[i].kind);
            Require(PtInRect(&bounds,p),"all reference markers are within the child");
            if(GetPixel(copy,p.x,p.y)==RGB(219,61,130))bits|=1u<<i;
        }
        SelectObject(copy,old);DeleteObject(image);DeleteDC(copy);ReleaseDC(child,dc);
        const auto expected=folded?(wanted.empty()?0u:5u):mask(wanted);
        Require(bits==expected,"paint exactly the visible candidates and remove old marks");
        if(step){
            MmsTimelineRangeV1 box{};
            SelectedTimelineKeys actual(8);
            uint32_t count=0;
            Require(!probe.marqueeRead(m.token,&box,actual.data(),uint32_t(actual.size()),&count)&&
                    count==wanted.size(),"sample the complete visible set for the reference");
            actual.resize(count);
            std::printf("Panel box step=%d preview=%u pixels=%u\n",step,mask(actual),bits);
        }
    };
    stage=model?"panel-marquee-bone":"panel-marquee-global";
    if(!model)ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_CLEAR,{});
    SelectionNotifications events{app,probe};
    events.Start();
    const auto press=[&](int frame,unsigned row,uint32_t op,DraftPlan plan=DraftPlan::Submit){
        m.source=ReadTimelineSelection(app,probe,&m.original);
        Require(!probe.panelMarqueePlan(region,op,plan,bone,folded),"arm the DLL's local marquee");
        probe.Plan(region,true);
        app.MessageSeen()=0;
        const auto p=at(frame,row);
        SendMessageW(child,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(p.x,p.y));
        m.events=1;
        const auto trace=probe.Trace(1);
        f.CheckPoint(trace.events[0],region,MMS_UI_POINTER_DOWN,p.x,p.y);
        m.token=probe.marqueeId();
        MmsResult outcome=91;
        Require(m.token&&trace.capture==MMS_OK&&GetCapture()==f.window&&plugins::UiPointerActive(&app)&&
                !app.SelectionBoxDragging()&&!negative_frames::BoundDragActive(&app)&&
                probe.marqueeResult(m.token,&outcome)==MMS_E_BUSY&&outcome==91,
                "a local press starts a private marquee without a native drag");
        m.CheckMatches({frame,frame,row,row},{},true);
        m.Unchanged();
    };
    const auto complete=[&](int step,const SelectedTimelineKeys& expected){
        SelectedTimelineKeys actual;
        ReadTimelineSelection(app,probe,&actual);
        Require(mask(actual)==mask(expected)&&actual.size()==expected.size(),"published panel marks read back exactly");
        if(step)std::printf("Panel box step=%d committed=%u\n",step,mask(actual));
        painted(0,{});
        events.Changed();
    };
    if(model){
        press(-9,1,MMS_SELECTION_REPLACE);
        m.Move(at(11,1),{-9,11,1,1},{b,zero});
        painted(0,{b,zero});
        events.Silent(false);
        m.Finish(at(12,1),MMS_OK,0,{b,zero,last});
        complete(0,{b,zero,last});
        press(14,1,MMS_SELECTION_REMOVE);
        m.Move(at(-10,1),{-10,14,1,1},markers);
        painted(0,markers);
        m.Finish(at(-5,1),MMS_OK,0,{b});
        complete(0,{b});
    }else{
        // The first row folds all global families. The second is empty.
        // A second reference to the camera occupies the third row.
        folded=true;
        press(1,2,MMS_SELECTION_REPLACE);
        m.Move(at(0,0),{0,1,0,2},roots);
        painted(4,roots);
        m.Move(at(1,2),{1,1,2,2},{});
        painted(5,{});
        m.Move(at(0,0),{0,1,0,2},roots);
        painted(6,roots);
        m.Finish(at(0,0),MMS_OK,0,roots);
        complete(7,roots);
        folded=false;
        press(3,2,MMS_SELECTION_REPLACE);
        m.Measure(at(4,2),at(6,0),{3,6,0,2},markers,"panel");
        const auto sample=[&](int step,int frame,unsigned row,const SelectedTimelineKeys& expected){
            m.Move(at(frame,row),{3,frame,row,2},expected);
            painted(step,expected);
        };
        sample(9,4,0,{cam,light,shadow});
        sample(13,4,1,{light,shadow});
        sample(15,4,2,{shadow});
        sample(17,3,2,{});
        sample(18,4,0,{cam,light,shadow});
        sample(19,6,0,markers);
        events.Silent(false);
        m.Finish(at(6,0),MMS_OK,0,markers);
        complete(20,markers);
        press(7,0,MMS_SELECTION_REPLACE);
        painted(21,{});
        m.Move(at(6,0),{6,7,0,0},{tail});
        painted(22,{tail});
        m.Move(at(4,0),{4,7,0,0},{cam,tail});
        painted(23,{cam,tail});
        m.Finish(at(4,0),MMS_OK,0,{cam,tail});
        complete(44,{cam,tail});
        for(auto plan:{DraftPlan::Submit,DraftPlan::MissingFinal,DraftPlan::Omit,DraftPlan::FailAfterSubmit}){
            press(3,2,MMS_SELECTION_REPLACE,plan);
            m.Move(at(4,2),{3,4,2,2},{shadow});
            const auto reason=plan==DraftPlan::Submit?MMS_UI_CANCEL_ESCAPE:
                              plan==DraftPlan::FailAfterSubmit?MMS_UI_CANCEL_ERROR:0u;
            m.Finish(at(4,2),MMS_E_CANCELLED,reason,{cam,tail});
            events.Silent();
            painted(0,{});
        }
        press(3,2,MMS_SELECTION_ADD);
        m.Finish(at(4,1),MMS_OK,0,markers);
        complete(0,markers);
        press(3,0,MMS_SELECTION_REPLACE);
        m.Finish(at(3,2),MMS_OK,0,{});
        complete(0,{});
    }
    m.Disarm();
    events.Stop();
    std::printf("Timeline DLL panel marquee %s PASS: candidates, pixels, release, notifications, unchanged history\n",
                model?"bone":"global");
}
