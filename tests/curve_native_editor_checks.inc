// Native precision is checked by the real host tests; this fixture checks
// the shared editor's subdivision callback and authoritative bake sampling.
namespace {
void DoubleClickCurve(HWND window, int frame) {
    const HWND canvas = GetDlgItem(window, kIdCanvas);
    const auto point = AskPoint(window, kHookPointForFrame, frame);
    const LPARAM pos = MAKELPARAM(point.x, point.y);
    SendMessageW(canvas, WM_LBUTTONDOWN, MK_LBUTTON, pos);
    SendMessageW(canvas, WM_LBUTTONUP, 0, pos);
    SendMessageW(canvas, WM_LBUTTONDBLCLK, MK_LBUTTON, pos);
    SendMessageW(canvas, WM_LBUTTONUP, 0, pos);
}

LPARAM EmptyCanvasPoint(HWND window, int frame) {
    CurveEditorAxisState axis{};
    Check(SendMessageW(window, WM_APP+394, 0, reinterpret_cast<LPARAM>(&axis)) != 0,
          "read visible plot for a time-only insertion");
    const POINT line = AskPoint(window, kHookPointForFrame, frame);
    const POINT previous = AskPoint(window, kHookPointForFrame, frame - 1);
    // Click slightly before the desired frame to distinguish nearest from floor.
    const POINT offCurve{line.x - (line.x - previous.x) / 4,
        line.y < (axis.plot.top + axis.plot.bottom) / 2 ? axis.plot.bottom - 5 : axis.plot.top + 5};
    Check(PtInRect(&axis.plot, offCurve) && std::abs(line.y - offCurve.y) > 20,
          "time-only insertion lands inside the plot and away from the active curve");
    return MAKELPARAM(offCurve.x, offCurve.y);
}

void RightClickAtTime(HWND window, int frame) {
    const HWND canvas = GetDlgItem(window, kIdCanvas);
    const LPARAM pos = EmptyCanvasPoint(window, frame);
    SendMessageW(canvas, WM_RBUTTONDOWN, MK_RBUTTON, pos);
    SendMessageW(canvas, WM_RBUTTONUP, 0, pos);
}

void ScalarInsertionGestures() {
    HostSource host;
    host.data.push_back(MakeChannel("other", L"Other", {MakeKey(0, 1), MakeKey(20, 1)}));
    host.data.push_back(MakeChannel("active", L"Active", {MakeKey(0, 0), MakeKey(20, 10)}));
    auto& track = host.data[1].track;
    track.keys[0].tangent = track.keys[1].tangent = ac::Tangent::Free;
    track.keys[0].outWeight = .18;
    track.keys[1].inWeight = .4;
    track.keys[0].outSlope = 1.2;
    track.keys[1].inSlope = -.15;
    const auto before = track;
    int playhead = 3, seeks = 0;
    auto session = MakeSession(host);
    session.currentFrame = [&] { return double(playhead); };
    session.seek = [&](int frame) { playhead = frame; ++seeks; };
    const HWND window = static_cast<HWND>(ce::Open(nullptr, std::move(session), false));
    const HWND canvas = GetDlgItem(window, kIdCanvas);
    DoubleClickChannel(window, 1);
    Check(ActiveChannelIndex(window) == 1, "activate the second scalar curve");
    const LPARAM empty = EmptyCanvasPoint(window, 8);
    SendMessageW(canvas, WM_LBUTTONDOWN, MK_LBUTTON, empty);
    SendMessageW(canvas, WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, empty);
    SendMessageW(canvas, WM_RBUTTONUP, MK_LBUTTON, empty);
    SendMessageW(canvas, WM_LBUTTONUP, 0, empty);
    Check(!host.applyCalls && !seeks, "right click during box selection neither writes nor seeks");

    RightClickAtTime(window, 8);
    Check(host.applyCalls == 1 && host.data[0].track.keys.size() == 2 && host.data[1].track.keys.size() == 3 &&
          host.data[1].track.keys[1].frame == 8 && GetText(window, kIdFrameEdit) == L"8",
          "right click inserts and selects the nearest frame on the active lane only");
    for (int i = 0; i <= 80; ++i) {
        const auto a = ac::Evaluate(before, i * .25);
        const auto b = ac::Evaluate(host.data[1].track, i * .25);
        Check(std::abs(a.value - b.value) < 1e-8 && std::abs(a.derivative - b.derivative) < 1e-8,
              "right click preserves the weighted curve and its velocity independently of pointer height");
    }
    RightClickAtTime(window, 8);
    Check(host.applyCalls == 1 && GetText(window, kIdFrameEdit) == L"8",
          "a second right click at the same time selects without a second write");
    Click(window, kIdUndo);
    Check(host.data[1].track.keys.size() == 2, "one undo removes the time-only key");
    host.failApply = true;
    const int writes = host.applyCalls;
    RightClickAtTime(window, 11);
    Check(host.applyCalls == writes + 1 && KeyCount(window) == 2 && host.data[1].track.keys.size() == 2,
          "a refused right click leaves the active scalar track intact");
    host.failApply = false;
    Click(window, kIdRedo);
    Check(host.data[1].track.keys.size() == 3 && host.data[1].track.keys[1].frame == 8,
          "a refused right click preserves the previous redo");
    DoubleClickCurve(window, 14);
    Check(host.data[1].track.keys.size() == 4 && host.data[1].track.keys[2].frame == 14 &&
          !seeks && playhead == 3, "insertion gestures preserve the playhead across the full mouse sequence");
    ClickKey(window, 1);
    Check(seeks == 1 && playhead == 8, "explicitly clicking a key still seeks to it");
    ce::CloseOwned(nullptr);

    HostSource dense;
    dense.data.push_back(MakeChannel("dense", L"Dense",
        {MakeKey(0,0), MakeKey(400,1), MakeKey(401,1), MakeKey(1000,2)}));
    const auto graph = static_cast<HWND>(ce::Open(nullptr, MakeSession(dense), false));
    const auto first = AskPoint(graph, kHookPointForKey, 1);
    const auto second = AskPoint(graph, kHookPointForKey, 2);
    Check(second.x >= first.x && second.x - first.x < 6 && first.y == second.y,
          "two visible keys lie within a single hit radius");
    DoubleClickCurve(graph, 401);
    Check(GetText(graph,kIdFrameEdit) == L"401" && !dense.applyCalls,
          "double click keeps the nearest key instead of the first one inside the radius");
    RightClickAtTime(graph, 403);
    Check(dense.applyCalls == 1 && FindKey(dense.data,0,403),
          "time-only insertion never snaps to an adjacent marker");
    ce::CloseOwned(nullptr);
}
}

void NativeSubdivisionRoute() {
    KeyboardModifiers modifiers;
    modifiers.Set();
    ScalarInsertionGestures();
    HostSource host;
    host.data.push_back(MakeChannel("native",L"Native",{MakeKey(0,0),MakeKey(20,20)}));
    host.data[0].sample=[](const ce::Channel&,double f){return ac::Sample{f*f/20.0,f/10.0};};
    host.data[0].nativeControls.resize(2);
    auto session=MakeSession(host);int calls=0;bool refuse=false;
    int playhead=2,seeks=0;
    session.currentFrame=[&]{return double(playhead);};
    session.seek=[&](int frame){playhead=frame;++seeks;};
    session.sources[0].subdivide=[&](auto& channels,std::size_t c,int frame,std::size_t& index,std::wstring& error){
        ++calls;if(refuse){error=L"native subdivision refused";return false;}
        std::string detail;
        if(ac::InsertPreservingShape(channels[c].track,frame,index,detail)!=ac::InsertResult::Inserted)return false;
        channels[c].track.keys[index].value=channels[c].sample(channels[c],frame).value;return true;
    };
    auto window=static_cast<HWND>(ce::Open(nullptr,session,false));
    DoubleClickCurve(window,10);
    Check(calls==1&&host.applyCalls==1&&host.data[0].track.keys.size()==3,"native double click uses source subdivision and one publication");
    Check(host.data[0].track.keys[1].frame==10&&host.data[0].track.keys[1].value==5,"native subdivision keeps source value rather than scalar proxy");
    Click(window,kIdUndo);Check(host.data[0].track.keys.size()==2,"native subdivision participates in editor undo");
    refuse=true;const auto applied=host.applyCalls;
    DoubleClickCurve(window,10);
    Check(calls==2&&host.applyCalls==applied&&host.data[0].track.keys.size()==2,"refused subdivision leaves source intact");
    RightClickAtTime(window,15);
    Check(calls==3&&host.applyCalls==applied&&host.data[0].track.keys.size()==2,"right click respects native subdivision refusal");
    Click(window,kIdRedo);Check(host.data[0].track.keys.size()==3,"refused subdivision preserves redo");
    refuse=false;
    const int writes=host.applyCalls;
    RightClickAtTime(window,15);
    Check(calls==4&&host.applyCalls==writes+1&&host.data[0].track.keys.size()==4&&
          host.data[0].track.keys[2].frame==15&&host.data[0].track.keys[2].value==11.25,
          "right click takes the value from the native sampler at the requested time");
    RightClickAtTime(window,10);
    Check(calls==4&&host.applyCalls==writes+1&&GetText(window,kIdFrameEdit)==L"10",
          "right click on an existing native frame only changes selection");
    Check(!seeks&&playhead==2,"neither native insertion gesture seeks the timeline");
    ce::CloseOwned(nullptr);
}
void NativeSampleBake() {
    HostSource host;
    host.data.push_back(MakeChannel("native",L"Native",{MakeKey(0,0),MakeKey(20,20)}));
    host.data[0].sample=[](const ce::Channel&,double f){return ac::Sample{f*f/20.0,f/10.0};};
    host.data[0].nativeControls.resize(2);
    auto window=static_cast<HWND>(ce::Open(nullptr,MakeSession(host),false));
    SetText(window,kIdBakeFirstEdit,L"0");SetText(window,kIdBakeLastEdit,L"20");SetText(window,kIdBakeStepEdit,L"5");
    Click(window,kIdBakeRun);
    Check(host.applyCalls==1&&host.data[0].track.keys.size()==5,"native baking publishes source samples once");
    for(const auto& key:host.data[0].track.keys)Check(key.value==double(key.frame)*key.frame/20,"native baking reads authoritative sampler");
    Check(!host.data[0].sample&&host.data[0].nativeControls.empty()&&host.data[0].preservedCameraIntervals.empty(),"baked scalar data releases native sampling metadata");
    Check(host.data[0].track.keys[1].outSlope==0.75,"baked slopes follow sampled values");
    Click(window,kIdUndo);Check(host.data[0].sample&&host.data[0].nativeControls.size()==2,"bake undo restores native evaluation");
    Click(window,kIdRedo);Check(!host.data[0].sample&&host.data[0].track.keys[2].value==5,"bake redo restores sampled values");
    ce::CloseOwned(nullptr);
}
