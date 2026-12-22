// Included in scene_host.cpp after the model layout and timeline capture.
// Text and per-reference marks can change while the geometry stays fixed.
namespace {
MmsResult AppendTrackText(std::string& text, const char* narrow, size_t limit,
                          const wchar_t* wide, bool stored, uint32_t& bytes) {
    const auto size = strnlen_s(narrow, limit);
    if (stored) {
        if (size > UINT32_MAX - text.size()) return MMS_E_MEMORY;
        text.append(narrow, size);
        bytes = static_cast<uint32_t>(size);
        return MMS_OK;
    }
    wchar_t decoded[50];
    int count = 0;
    if (wide) {
        const auto length = wcsnlen_s(wide, MMS_SCENE_NAME_MAX_UTF8_BYTES + 1);
        if (length > MMS_SCENE_NAME_MAX_UTF8_BYTES) return MMS_E_MEMORY;
        count = static_cast<int>(length);
    } else if (size) {
        count = MultiByteToWideChar(932, MB_ERR_INVALID_CHARS, narrow, int(size), decoded, int(std::size(decoded)));
        if (!count) return MMS_E_FAILED;
        wide = decoded;
    }
    if (!count) { bytes = 0; return MMS_OK; }
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, count, nullptr, 0, nullptr, nullptr);
    if (!n) return MMS_E_FAILED;
    if (uint32_t(n) > MMS_SCENE_NAME_MAX_UTF8_BYTES || size_t(n) > UINT32_MAX - text.size()) return MMS_E_MEMORY;
    const auto pos = text.size();
    text.resize(pos + n);
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, count, text.data() + pos,
                            n, nullptr, nullptr) != n) return MMS_E_FAILED;
    bytes = uint32_t(n);
    return MMS_OK;
}

MmsResult CaptureModelTrackLabels(MMDApp* app, const mdl::ModelRecord& model,
                                  const MmsModelTrackLabelsV1& query, uint32_t& groups,
                                  std::vector<MmsModelTrackLabelV1>& labels, std::string& text) {
    const auto* view = timeline_rows::Current(app);
    if (query.rowsRevision != (view ? view->revision : 0)) return MMS_E_STALE;
    const auto layout = view ? timeline_rows::detail::published.layout :
        timeline_rows::detail::ModelTrackLayout::Capture(model);
    if (!layout || (view && !layout->Matches(model))) return MMS_E_STALE;
    const auto* names = static_cast<const mdl::DisplayGroup*>(model.groupNames);
    const auto* bones = static_cast<const mdl::FrameGroup*>(model.rbGroups);
    const bool stored = query.format == MMS_TIMELINE_TEXT_STORED;
    const auto origins = mdl::DisplayOrigins(model);
    const bool dedicated = layout->groups > 2 && (layout->tracks[2].flags & MMS_TIMELINE_TRACK_FACIAL);
    groups = layout->groups;
    labels.reserve(layout->tracks.size());
    text.reserve(layout->tracks.size() * 24);
    text_encoding::DisplayGroupTextState groupText;
    for (size_t i = 0; i < layout->tracks.size(); ++i) {
        const auto& item = layout->tracks[i];
        MmsModelTrackLabelV1 value{item.kind, item.index, item.group, 0, uint32_t(text.size())};
        if (origins) {
            if (item.kind == MMS_TIMELINE_BONE)
                value.fallbackOrdinal = mdl::DisplayNameOrigins::At(origins->bones, item.index);
            else if (item.kind == MMS_TIMELINE_MORPH)
                value.fallbackOrdinal = mdl::DisplayNameOrigins::At(origins->morphs, item.index);
            else if (item.kind == MMS_TIMELINE_GROUP && !(item.flags & MMS_TIMELINE_TRACK_FACIAL))
                value.fallbackOrdinal = mdl::DisplayNameOrigins::At(origins->frames, item.group - unsigned(dedicated));
        }
        if (item.kind == MMS_TIMELINE_BONE && model.boneSelection && model.boneSelection[item.index])
            value.flags |= MMS_TIMELINE_LABEL_SELECTED;
        const auto append = [&](const auto& record, const wchar_t* primary, const wchar_t* alternate) {
            // A rename can change just the extended Unicode value. An
            // undo restoring the original fallback also restores its ID.
            if (value.fallbackOrdinal && (std::strncmp(record.name, record.nameEn, sizeof(record.name)) ||
                ((primary || alternate) && (!primary || !alternate || std::wcscmp(primary, alternate)))))
                value.fallbackOrdinal = 0;
            if (auto r = AppendTrackText(text, record.name, sizeof(record.name), primary, stored, value.primaryBytes))
                return r;
            return AppendTrackText(text, record.nameEn, sizeof(record.nameEn), alternate, stored, value.alternateBytes);
        };
        if (i < groups) {
            const auto& group = names[i];
            if (group.flags) value.flags |= MMS_TIMELINE_LABEL_EXPANDED;
            const bool needNames = !stored || value.fallbackOrdinal;
            if (needNames && !text_encoding::CaptureDisplayGroupText(model, group, groupText)) return MMS_E_STALE;
            // In-place edits invalidate only the affected language mirror.
            const auto slot = [&](unsigned index, const char* narrow) -> const wchar_t* {
                if (!needNames || !groupText.present) return nullptr;
                const auto& saved = groupText.legacy[index];
                if (saved.size() != strnlen_s(narrow, sizeof(group.name)) ||
                    std::memcmp(narrow, saved.data(), saved.size())) return nullptr;
                return groupText.names[index].c_str();
            };
            if (auto r = append(group, slot(0, group.name), slot(1, group.nameEn))) return r;
        } else {
            const bool morph = item.kind == MMS_TIMELINE_MORPH;
            const auto& row = morph ? model.displayFrames[i - groups] : bones[i - groups - layout->faces];
            if (row.selected) value.flags |= MMS_TIMELINE_LABEL_MARKED | (morph ? MMS_TIMELINE_LABEL_SELECTED : 0u);
            const wchar_t* primary = nullptr;
            const wchar_t* alternate = nullptr;
            if (morph && model.morphs) {
                primary = model.morphs[item.index].jpText;
                alternate = model.morphs[item.index].enText;
            } else if (!morph && model.boneTable) {
                primary = model.boneTable[item.index].jpText;
                alternate = model.boneTable[item.index].enText;
            }
            if (auto r = append(row, primary, alternate)) return r;
        }
        labels.push_back(value);
    }
    return MMS_OK;
}
} // namespace
