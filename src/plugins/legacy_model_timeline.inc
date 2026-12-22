// Included in legacy_timeline_projection.inc's private namespace. The legacy
// display list uses one dedicated facial group, even for PMX references
// stored in another group. The modern editor retains the original grouping.
struct LegacyModelRows {
    struct Group {
        uint32_t next = 0;
        int32_t line = 0;
        bool folded = false;
    };
    std::vector<Group> groups;
    uint32_t facial = UINT32_MAX;

    uint32_t Parent(const MmsModelTrackV1& item) const {
        return item.kind == MMS_TIMELINE_MORPH && facial != UINT32_MAX ? facial : item.group;
    }
    void Build(mdl::ModelRecord& model, const MmsModelTracksV1& sample, const MmsModelTrackV1* items) {
        Require(sample.boneCount == model.boneCount && sample.morphCount == model.morphCount &&
                sample.groupCount <= sample.count && sample.count <= kItemLimit &&
                sample.view.listScroll >= 0 && sample.object.generation &&
                (sample.object.id.lo || sample.object.id.hi), "legacy timeline: invalid model source");
        const auto headers = sample.groupCount;
        model.boneListPos = sample.view.listScroll;
        if (!headers) {
            Require(!sample.count, "legacy timeline: model members without a parent");
            return;
        }
        Require(items[0].kind == MMS_TIMELINE_BONE && items[0].index < model.boneCount &&
                !items[0].group && !items[0].flags && !items[0].row, "legacy timeline: invalid pinned track");
        model.displayRootBone = items[0].index;
        model.boneListRowRecord[0] = int32_t(model.displayRootBone);
        groups.resize(headers);
        for (uint32_t i = 1; i < headers; ++i) {
            const auto& item = items[i];
            Require(item.group == i && (i == 1 ?
                    item.kind == MMS_TIMELINE_DISPLAY && item.index == UINT32_MAX && !item.flags :
                    item.kind == MMS_TIMELINE_GROUP && item.index == i &&
                    !(item.flags & ~(MMS_TIMELINE_COLLAPSED | MMS_TIMELINE_TRACK_FACIAL))),
                    "legacy timeline: invalid group header");
            if (item.flags & MMS_TIMELINE_TRACK_FACIAL) {
                Require(facial == UINT32_MAX, "legacy timeline: ambiguous facial group");
                facial = i;
            }
            groups[i].folded = (item.flags & MMS_TIMELINE_COLLAPSED) != 0;
        }
        for (uint32_t i = headers; i < sample.count; ++i) {
            const auto& item = items[i];
            Require(item.group >= 2 && item.group < headers &&
                    ((item.kind == MMS_TIMELINE_BONE && item.index < model.boneCount) ||
                     (item.kind == MMS_TIMELINE_MORPH && item.index < model.morphCount)) &&
                    item.flags == (groups[item.group].folded ? MMS_TIMELINE_COLLAPSED : 0u),
                    "legacy timeline: invalid group member");
            auto& parent = groups[Parent(item)];
            if (!parent.folded) ++parent.next;
        }
        // Row zero is pinned. A row exactly at the scroll offset has
        // disappeared, even if it is the last occurrence of its track.
        const auto visible = [&](uint32_t absolute) -> int32_t {
            const auto line = int32_t(absolute) - model.boneListPos;
            return line > 0 && line < int32_t(kHitExtent) ? line : 0;
        };
        uint32_t total = 1;
        for (uint32_t i = 1; i < headers; ++i) {
            auto& group = groups[i];
            group.line = visible(total++);
            if (group.line) {
                Require(i <= UINT8_MAX, "legacy timeline: unrepresentable group number");
                model.boneListRowType[group.line] = uint8_t(i);
                if (i == 1) model.boneListSelLine = group.line;
            }
            const auto size = group.next;
            group.next = total;
            total += size;
        }
        model.boneListRows = int32_t(total);
        for (uint32_t i = headers; i < sample.count; ++i) {
            const auto& item = items[i];
            auto& group = groups[Parent(item)];
            const auto link = group.folded ? -group.line : visible(group.next++);
            if (!link) continue;
            const bool bone = item.kind == MMS_TIMELINE_BONE;
            if (link > 0) model.boneListRowRecord[link] = bone ? int32_t(item.index) : -1 - int32_t(item.index);
            auto& current = (bone ? model.boneKeyIndices : model.morphKeyIndices)[item.index];
            // PMD member records may be interleaved. Choose the last
            // visible occurrence in display order, not in storage order.
            if (std::abs(link) > std::abs(int32_t(current))) current = uint32_t(link);
        }
    }
    int32_t Link(const mdl::ModelRecord& model, const MmsModelTimelineKeyV1& key) const {
        if (key.kind == MMS_TIMELINE_DISPLAY && key.index == UINT32_MAX) return model.boneListSelLine;
        if (key.kind == MMS_TIMELINE_BONE && key.index < model.boneCount)
            return int32_t(model.boneKeyIndices[key.index]);
        if (key.kind == MMS_TIMELINE_MORPH && key.index < model.morphCount)
            return int32_t(model.morphKeyIndices[key.index]);
        throw std::runtime_error("legacy timeline: invalid model key owner");
    }
};

struct ModelTimelineCapture {
    template<class T, size_t Size> struct Buffer {
        T local[Size];
        std::unique_ptr<T[]> storage;
        uint32_t capacity = Size;
        T* data() { return storage ? storage.get() : local; }
        void Grow(uint32_t count) {
            if (count <= capacity) return;
            Require(count <= kItemLimit, "legacy timeline: model sample too large");
            storage.reset(new T[count]);
            capacity = count;
        }
    };
    Buffer<MmsModelTrackV1, 128> tracks;
    Buffer<MmsModelTimelineKeyV1, 128> keys;
    MmsModelTracksV1 sample{};
    template<class AllocateRows>
    void ReadLabels(const MmsTimelineApiV1& api, const LegacyModelRows& layout, mdl::ModelRecord& model,
                    AllocateRows allocate) {
        const auto count = sample.count, groups = sample.groupCount;
        if (!groups) return;
        const auto* items = tracks.data();
        uint32_t faces = 0;
        while (groups + faces < count && items[groups + faces].kind == MMS_TIMELINE_MORPH) ++faces;
        const uint32_t bones = count - groups - faces;
        Require(groups <= UINT8_MAX && faces <= UINT8_MAX && bones <= INT32_MAX,
                "legacy timeline: unrepresentable display counts");
        Buffer<MmsModelTrackLabelV1, 128> labels;
        if (count > labels.capacity) labels.Grow(count);
        // The stored slots have a known maximum size. No second allocation
        // or sizing call is necessary for typical models.
        constexpr uint32_t localBytes = 4096;
        char local[localBytes];
        const auto maxBytes = groups * 100u + (count - groups) * 40u;
        std::unique_ptr<char[]> storage(maxBytes > localBytes ? new char[maxBytes] : nullptr);
        auto* text = storage ? storage.get() : local;
        MmsModelTrackLabelsV1 query{{sizeof(query), 1, 0}, sample.object, sample.rowsRevision,
                                    MMS_TIMELINE_TEXT_STORED};
        Require(api.readModelTrackLabels(api.context, &query, labels.data(), count, text, maxBytes) == MMS_OK &&
                query.h.size == sizeof(query) && query.h.major == 1 && !query.h.minor &&
                query.object.id.lo == sample.object.id.lo && query.object.id.hi == sample.object.id.hi &&
                query.object.generation == sample.object.generation && query.rowsRevision == sample.rowsRevision &&
                query.format == MMS_TIMELINE_TEXT_STORED && query.count == count && query.groupCount == groups &&
                query.byteCount <= maxBytes, "legacy timeline: stale or invalid label sample");
        allocate(groups, faces, bones);
        uint32_t next = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const auto& label = labels.data()[i];
            const auto& item = items[i];
            Require(label.kind == item.kind && label.index == item.index && label.group == item.group &&
                    label.offset == next && label.primaryBytes <= query.byteCount - next &&
                    label.alternateBytes <= query.byteCount - next - label.primaryBytes,
                    "legacy timeline: mismatched display record");
            const auto copy = [&](auto& record) {
                Require(label.primaryBytes <= sizeof(record.name) && label.alternateBytes <= sizeof(record.nameEn) &&
                        !std::memchr(text + next, 0, label.primaryBytes + label.alternateBytes),
                        "legacy timeline: invalid stored label");
                std::memcpy(record.name, text + next, label.primaryBytes);
                next += label.primaryBytes;
                if (label.fallbackOrdinal) {
                    // PMX keeps the Unicode fallback in MMS. Only the
                    // legacy view uses 9.32's generated sequence.
                    sprintf_s(record.nameEn, sizeof(record.nameEn), "Null_%02u", label.fallbackOrdinal - 1);
                } else std::memcpy(record.nameEn, text + next, label.alternateBytes);
                next += label.alternateBytes;
            };
            if (i < groups) {
                const bool expanded = (label.flags & MMS_TIMELINE_LABEL_EXPANDED) != 0;
                Require(!(label.flags & ~(MMS_TIMELINE_LABEL_EXPANDED | (i ? 0u : MMS_TIMELINE_LABEL_SELECTED))) &&
                        (i < 2 || expanded != layout.groups[i].folded), "legacy timeline: inconsistent group state");
                auto& record = static_cast<mdl::DisplayGroup*>(model.groupNames)[i];
                copy(record);
                record.flags = uint8_t(expanded);
            } else {
                const bool morph = i < groups + faces;
                Require(item.kind == (morph ? MMS_TIMELINE_MORPH : MMS_TIMELINE_BONE) &&
                        item.index <= UINT16_MAX && !(label.flags & ~(MMS_TIMELINE_LABEL_MARKED |
                        MMS_TIMELINE_LABEL_SELECTED)), "legacy timeline: invalid display member");
                auto& record = morph ? model.displayFrames[i - groups] :
                    static_cast<mdl::FrameGroup*>(model.rbGroups)[i - groups - faces];
                copy(record);
                record.groupIndex = uint16_t(layout.Parent(item) - uint32_t(morph));
                record.targetIndex = uint16_t(item.index);
                record.selected = uint8_t((label.flags & MMS_TIMELINE_LABEL_MARKED) != 0);
            }
        }
        Require(next == query.byteCount, "legacy timeline: unclaimed label bytes");
        model.groupCount = uint8_t(groups);
        model.facialFrameCount = uint8_t(faces);
        model.rigidBodyCount = bones;
    }
    void Read(const MmsTimelineApiV1& api) {
        for (unsigned attempt = 0; ; ++attempt) {
            sample = {{sizeof(sample),1,0}};
            const auto result = api.readModelTracks(api.context, &sample, tracks.data(), tracks.capacity,
                                                    keys.data(), keys.capacity);
            if (result == MMS_OK) {
                Require(sample.h.size == sizeof(sample) && sample.h.major == 1 && !sample.h.minor &&
                        sample.count <= tracks.capacity && sample.view.keyCount <= keys.capacity,
                        "legacy timeline: invalid model sample");
                return;
            }
            Require(result == MMS_E_MEMORY && attempt < 2 &&
                    (sample.count > tracks.capacity || sample.view.keyCount > keys.capacity),
                    "legacy timeline: model sample unavailable");
            tracks.Grow(sample.count);
            keys.Grow(sample.view.keyCount);
        }
    }
};
