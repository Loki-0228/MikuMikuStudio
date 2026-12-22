// Included by timeline_selection_host.inc. A panel can group several tracks
// in one row and can show the same track in any number of sparse rows.
struct PanelRows {
    MmsTimelineRangeV1 bounds;
    Keys tracks;
    std::vector<std::pair<uint32_t,uint32_t>> rows; // row -> track ordinal

    template<class T>
    static auto Identity(const T& t) noexcept { return std::tie(t.kind,t.ownerSlot,t.index); }
    PanelRows(std::vector<MmsTimelinePanelTrackV1> refs,const MmsTimelineRangeV1& range):bounds(range) {
        std::sort(refs.begin(),refs.end(),[](const auto& a,const auto& b){
            return std::tie(a.kind,a.ownerSlot,a.index,a.row)<std::tie(b.kind,b.ownerSlot,b.index,b.row);
        });
        rows.reserve(refs.size());
        for (const auto& ref:refs) {
            if (tracks.empty() || Identity(tracks.back())!=Identity(ref))
                tracks.push_back({ref.kind,ref.ownerSlot,ref.index,0,0});
            const auto link=std::make_pair(ref.row,uint32_t(tracks.size()-1));
            if (rows.empty() || rows.back()!=link) rows.push_back(link);
        }
        std::sort(rows.begin(),rows.end());
    }
};

struct PanelIndex {
    using Layout=PanelRows;
    const PanelRows* panel=nullptr; // immutable layout owned by the snapshot
    std::vector<std::vector<int32_t>> frames;
    size_t cursor=0;
    std::vector<uint32_t> active;
    std::vector<uint8_t> seen;
    uint32_t firstRow=1,lastRow=0;

    MmsResult Begin(const Image& image,const PanelRows& layout) {
        // The selection image includes owners and track counts even when
        // there are no keys in the panel's visible frame interval.
        auto pool=image.tracks.begin();
        for (const auto& t:layout.tracks) {
            const auto id=std::tie(t.kind,t.ownerSlot);
            while (pool!=image.tracks.end() && std::tie(pool->kind,pool->slot)<id) ++pool;
            if (pool==image.tracks.end() || std::tie(pool->kind,pool->slot)!=id ||
                ((t.kind==MMS_TIMELINE_BONE || t.kind==MMS_TIMELINE_MORPH) && t.index>=pool->heads))
                return MMS_E_NOT_FOUND;
        }
        panel=&layout;
        frames.resize(layout.tracks.size());
        return MMS_OK;
    }
    void Add(const Key& key) {
        if (key.frame<panel->bounds.firstFrame || key.frame>panel->bounds.lastFrame) return;
        const auto& tracks=panel->tracks;
        const auto id=PanelRows::Identity(key);
        size_t pos;
        if (key.frame<0) {
            pos=size_t(std::lower_bound(tracks.begin(),tracks.end(),id,[](const Key& k,const auto& target){
                return PanelRows::Identity(k)<target;
            })-tracks.begin());
        } else {
            while (cursor<tracks.size() && PanelRows::Identity(tracks[cursor])<id) ++cursor;
            pos=cursor;
        }
        if (pos<tracks.size() && PanelRows::Identity(tracks[pos])==id) frames[pos].push_back(key.frame);
    }
    void Finish() {
        for (auto& list:frames) {
            if (!std::is_sorted(list.begin(),list.end())) std::sort(list.begin(),list.end());
            list.erase(std::unique(list.begin(),list.end()),list.end());
        }
    }
    bool Same(const PanelIndex& other) const noexcept { return frames==other.frames; }
    void SelectRows(uint32_t first,uint32_t last) {
        if (firstRow==first && lastRow==last) return;
        if (seen.empty()) {
            active.reserve(frames.size());
            seen.resize(frames.size());
        }
        for (const auto i:active) seen[i]=0;
        active.clear();
        const auto& rows=panel->rows;
        auto it=std::lower_bound(rows.begin(),rows.end(),first,
            [](const auto& entry,uint32_t row){return entry.first<row;});
        for (;it!=rows.end() && it->first<=last;++it) {
            const auto i=it->second;
            if (seen[i]) continue;
            seen[i]=1;
            active.push_back(i);
        }
        // Preserve business identity order regardless of the panel's order.
        if (!std::is_sorted(active.begin(),active.end())) std::sort(active.begin(),active.end());
        firstRow=first;
        lastRow=last;
    }
    MmsResult Collect(const MmsTimelineRangeV1& range,Keys& out) {
        if (range.firstFrame>range.lastFrame || range.firstRow>range.lastRow) return MMS_E_ARGUMENT;
        const auto& b=panel->bounds;
        if (range.firstFrame<b.firstFrame || range.lastFrame>b.lastFrame ||
            range.firstRow<b.firstRow || range.lastRow>b.lastRow) return MMS_E_NOT_FOUND;
        SelectRows(range.firstRow,range.lastRow);
        out.clear();
        for (const auto i:active) {
            const auto& list=frames[i];
            auto key=panel->tracks[i];
            auto it=std::lower_bound(list.begin(),list.end(),range.firstFrame);
            for (;it!=list.end() && *it<=range.lastFrame;++it) {
                key.frame=*it;
                out.push_back(key);
            }
        }
        return MMS_OK;
    }
};
