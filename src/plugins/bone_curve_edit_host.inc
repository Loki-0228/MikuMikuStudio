// Only the commit path consults the live authoring state. Preview reads
// two keys of the captured axis, never the active editor or selection.
MmsResult EditCapturedBoneCurve(MMDApp& app, const EvaluationData& source, uint32_t bone,
    const MmsBoneCurveHandleV1& request, MmsBoneCurvePreviewV1& preview,
    std::shared_ptr<HistoryChange>* staged) {
    if (!app.WindowLayoutReady() || app.SceneMutationInProgress() || app.sceneRecoveryPending)
        return MMS_E_NOT_READY;
    if (const auto status = CheckMotionEditRevision(app, source.hostRevision)) return status;
    if (source.boneSceneRevision != app.SceneRevision()) return MMS_E_STALE;
    const auto slot = CurrentModelSlot(app, source.object);
    if (slot == kModelSlotCount) return MMS_E_STALE;
    const auto* model = app.ModelSlot(slot);
    const auto* owner = identities.Retained(model);
    if (!owner || bone >= mdl::Mdl(model)->boneCount) return MMS_E_STALE;
    const auto element = owner->elements.find(kBoneElementPrefix | bone);
    if (element == owner->elements.end() || !Same(element->second, request.bone)) return MMS_E_STALE;
    if (staged) {
        if (!NativeHistory(&app)) return MMS_E_NOT_READY;
        if (!OrdinaryPluginSceneEditReady(app)) return MMS_E_BUSY;
    }

    bool quaternion = false;
    const auto* tracks = source.boneCurves(bone, quaternion);
    if (!tracks) return MMS_E_UNSUPPORTED;
    const auto& axis = (*tracks)[request.axis];
    const auto& keys = axis.keys;
    const auto right = std::lower_bound(keys.begin(), keys.end(), request.lastFrame,
        [](const auto& key, int frame) { return key.frame < frame; });
    if (right == keys.end() || right->frame != request.lastFrame) return MMS_E_NOT_FOUND;
    if (right == keys.begin() || (right-1)->frame != request.firstFrame) return MMS_E_STALE;
    if (axis.discrete || right->interpolation == animation_curve::Interpolation::Step) return MMS_E_UNSUPPORTED;

    auto first = *(right-1), last = *right;
    const bool outgoing = request.handle == MMS_BONE_CURVE_OUTGOING;
    const double span = double(last.frame) - first.frame;
    const auto project = [&] {
        preview.frame = outgoing ? first.frame + first.outWeight * span : last.frame - last.inWeight * span;
        preview.value = animation_curve::ValueControls(first, last)[outgoing ? 1 : 2];
    };
    project();
    if (request.frame != preview.frame || request.value != preview.value) {
        if (!animation_curve::SetValueHandle(first, last, outgoing, request.frame, request.value) ||
            !bone_curve::ValidHandle(request.axis, first.value, first.outSlope, first.outWeight, span, true) ||
            !bone_curve::ValidHandle(request.axis, last.value, last.inSlope, last.inWeight, span, false))
            return MMS_E_ARGUMENT;
        project();
        const auto& original = outgoing ? *(right-1) : *right;
        const auto& modified = outgoing ? first : last;
        preview.changed = last.interpolation != right->interpolation || original.tangent != modified.tangent ||
            original.outWeight != modified.outWeight || original.inWeight != modified.inWeight ||
            original.outSlope != modified.outSlope || original.inSlope != modified.inSlope;
    }
    if (!std::isfinite(preview.frame) || !std::isfinite(preview.value) ||
        !CopyBoneCurveKey(first, preview.first) || !CopyBoneCurveKey(last, preview.last)) return MMS_E_FAILED;
    if (!staged) return MMS_OK;
    return PlanBoneCurveHandle(app, slot, bone, *tracks, quaternion, request.axis,
        static_cast<std::size_t>(right - keys.begin()), first, last, *staged);
}
