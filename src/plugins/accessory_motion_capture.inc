namespace accessory_sampling = accessory_key_sampling;

static_assert(MMS_ACCESSORY_MOTION_PARENT_NONE == MMS_CAMERA_MOTION_PARENT_NONE &&
    MMS_ACCESSORY_MOTION_PARENT_BONE == MMS_CAMERA_MOTION_PARENT_BONE &&
    MMS_ACCESSORY_MOTION_PARENT_UNRESOLVED == MMS_CAMERA_MOTION_PARENT_UNRESOLVED);

struct FrozenAccessoryMotion {
    struct Parent {
        CameraAuthorParent identity;
        std::array<float, 3> rest{};
    };
    std::vector<mdl::AccessoryKey> positive;
    std::vector<accessory_sampling::SignedKey> negative;
    std::vector<curve_editor::Channel> authored;
    std::map<std::pair<int, int>, Parent> parents;
    uint64_t poolIdentity = 0;
    std::array<uint64_t, 2> authorStamp{};
    uint32_t slot = 0;

    bool Matches(const FrozenAccessoryMotion& other) const {
        if (slot != other.slot || poolIdentity != other.poolIdentity || authorStamp != other.authorStamp) return false;
        const auto sameNative = [](const auto& left, const auto& right) {
            return left.frame == right.frame &&
                accessory_sampling::NativeValues(left) == accessory_sampling::NativeValues(right);
        };
        const auto sameParent = [](const auto& left, const auto& right) {
            const auto& a = left.second.identity;
            const auto& b = right.second.identity;
            return left.first == right.first && a.kind == b.kind && Same(a.model, b.model) && Same(a.bone, b.bone) &&
                left.second.rest == right.second.rest;
        };
        return std::equal(positive.begin(), positive.end(), other.positive.begin(), other.positive.end(), sameNative) &&
            std::equal(negative.begin(), negative.end(), other.negative.begin(), other.negative.end(),
                negative_frames::detail::SameKeyData) &&
            std::equal(parents.begin(), parents.end(), other.parents.begin(), other.parents.end(), sameParent);
    }

    bool Pose(const accessory_sampling::Values& values, MmsAccessoryMotionPoseV1& pose,
        std::array<float, 3>* rest = nullptr) const {
        constexpr auto maxFloat = double((std::numeric_limits<float>::max)());
        for (size_t i = 0; i < 8; ++i)
            if (!std::isfinite(values[i]) || std::abs(values[i]) > maxFloat) return false;
        if (!std::isfinite(values[8]) || !std::isfinite(values[9])) return false;
        for (size_t i : {10u, 11u})
            if (!std::isfinite(values[i]) || values[i] < INT32_MIN || values[i] > INT32_MAX) return false;
        pose = {};
        pose.h = Header<MmsAccessoryMotionPoseV1>();
        for (size_t axis = 0; axis < 3; ++axis) {
            pose.position[axis] = float(values[axis]);
            pose.rotation[axis] = float(values[axis + 3]);
        }
        pose.scale = float(values[6]);
        pose.opacity = float(values[7]);
        pose.visible = values[8] != 0;
        pose.shadowEnabled = values[9] != 0;
        const auto model = int(values[10]);
        if (model < 0) return true;
        const auto parent = parents.find({model, int(values[11])});
        if (parent == parents.end()) return false;
        pose.parentKind = parent->second.identity.kind;
        pose.parentModel = parent->second.identity.model;
        pose.parentBone = parent->second.identity.bone;
        if (rest) *rest = parent->second.rest;
        return true;
    }

    MmsResult Sample(const EvaluationTime& time, MmsAccessoryMotionPoseV1& pose, std::array<float, 3>* rest) const {
        const auto floor = time.SignedDiscreteFrame();
        accessory_sampling::Values values{};
        if (floor < 0 && !negative.empty()) {
            accessory_sampling::SignedKey zero;
            zero.values = accessory_sampling::NativeValues(positive.front());
            if (!accessory_sampling::SampleSigned(negative, zero, time.Frame(), floor, values)) return MMS_E_FAILED;
        } else if (!authored.empty()) {
            if (!curve_host::SampleAccessoryAuthoring(authored, (std::max)(0., time.Frame()), (std::max)(0, floor), values))
                return MMS_E_FAILED;
        } else {
            const auto right = std::upper_bound(positive.begin(), positive.end(), uint32_t((std::max)(0, floor)),
                [](uint32_t frame, const mdl::AccessoryKey& key) { return frame < key.frame; });
            const auto& left = *(right - 1);
            values = accessory_sampling::NativeValues(left);
            if (right != positive.end() && time.Frame() > left.frame) {
                const auto span = int(right->frame - left.frame);
                const auto elapsed = std::clamp(time.Frame() - left.frame, 0., std::nextafter(double(span), 0.));
                const auto target = accessory_sampling::NativeValues(*right);
                if (!accessory_sampling::SampleNative(values, target, span, elapsed, false, values))
                    return MMS_E_FAILED;
            }
        }
        return Pose(values, pose, rest) ? MMS_OK : MMS_E_FAILED;
    }
};

namespace {

MmsResult CaptureAccessoryMotion(MMDApp& app, uint32_t slot, uint64_t limit, EvaluationData& data,
    bool registerElements = true) {
    const auto* pool = app.AccessoryKeys(slot);
    const auto capacity = mdl::KeyPoolCapacity(pool);
    const auto poolIdentity = mdl::KeyPoolIdentity(pool);
    if (!pool || !capacity || !poolIdentity) return MMS_E_NOT_READY;
    if (pool[0].frame || pool[0].previous) return MMS_E_FAILED;

    uint64_t bytes = 0;
    ChargeBoneMotion(bytes, 1, sizeof(EvaluationData) + sizeof(AccessoryMotionData) + sizeof(FrozenAccessoryMotion) + 256,
        limit);
    auto motion = std::make_shared<AccessoryMotionData>();
    auto frozen = std::make_shared<FrozenAccessoryMotion>();
    frozen->slot = slot;
    frozen->poolIdentity = poolIdentity;
    frozen->authorStamp = curve_host::AccessoryAuthoringStamp(app, slot);
    for (size_t index = 0;;) {
        auto key = pool[index];
        const auto next = key.next;
        key.previous = key.next = 0;
        AppendMotionRecord(frozen->positive, key, bytes, limit);
        if (!next) break;
        if (next >= capacity || pool[next].previous != index || pool[next].frame <= key.frame ||
            pool[next].frame > frame_limits::maximum) return MMS_E_FAILED;
        index = next;
    }
    struct SignedCapture {
        FrozenAccessoryMotion& frozen;
        uint64_t& bytes;
        uint64_t limit;
    } signedCapture{*frozen, bytes, limit};
    negative_frames::VisitRegisteredAccessoryKeys(app, slot, &signedCapture, [](void* context, const auto& key) {
        auto& capture = *static_cast<SignedCapture*>(context);
        ChargeBoneMotion(capture.bytes, negative_frames::authoring::RetainedBytes(key.author), 1, capture.limit);
        ChargeBoneMotion(capture.bytes, negative_frames::authoring::RetainedBytes(key.zeroIncoming), 1, capture.limit);
        accessory_sampling::SignedKey stored;
        stored.target = key.target;
        stored.frame = key.frame;
        stored.selected = key.selected;
        stored.values = key.values;
        stored.author = key.author;
        stored.zeroIncoming = key.zeroIncoming;
        stored.zeroIncomingFrom = key.zeroIncomingFrom;
        AppendMotionRecord(capture.frozen.negative, stored, capture.bytes, capture.limit);
    });
    std::sort(frozen->negative.begin(), frozen->negative.end(),
        [](const auto& a, const auto& b) { return a.frame < b.frame; });

    uint64_t authorBytes = 0;
    if (!curve_host::CaptureAccessorySampling(app, slot, limit - bytes, frozen->authored, authorBytes))
        return MMS_E_UNSUPPORTED;
    ChargeBoneMotion(bytes, authorBytes, 1, limit);

    struct ParentCapture {
        MMDApp& app;
        decltype(FrozenAccessoryMotion::parents)& parents;
        uint64_t& bytes;
        uint64_t limit;
        bool registerElements;
    } parentCapture{app, frozen->parents, bytes, limit, registerElements};
    const auto remember = [](void* context, int model, int bone) {
        if (model < 0) return;
        auto& capture = *static_cast<ParentCapture*>(context);
        const auto pair = std::make_pair(model, bone);
        if (capture.parents.find(pair) != capture.parents.end()) return;
        ChargeBoneMotion(capture.bytes, 1, sizeof(FrozenAccessoryMotion::Parent) + sizeof(pair) + 64, capture.limit);
        MmsAccessoryMotionPoseV1 resolved{};
        CaptureMotionParent(capture.app, model, bone, capture.registerElements, resolved);
        FrozenAccessoryMotion::Parent parent{{resolved.parentModel, resolved.parentBone, resolved.parentKind}, {}};
        if (resolved.parentKind == MMS_ACCESSORY_MOTION_PARENT_BONE) {
            const auto* token = capture.app.ModelSlot(model);
            std::copy_n(mdl::Mdl(token)->boneTable[bone].position, parent.rest.size(), parent.rest.begin());
        }
        capture.parents.emplace(pair, parent);
    };
    if (!frozen->authored.empty() && (frozen->authored.size() != 12 ||
        !accessory_sampling::VisitAuthoredParents(frozen->authored[10].track, frozen->authored[11].track, &parentCapture,
            remember))) return MMS_E_FAILED;

    const auto appendKey = [&](int32_t frame, bool selected, const accessory_sampling::Values& values) {
        for (size_t i : {10u, 11u})
            if (!std::isfinite(values[i]) || values[i] < INT32_MIN || values[i] > INT32_MAX) return false;
        remember(&parentCapture, int(values[10]), int(values[11]));
        MmsAccessoryMotionKeyV1 key{};
        key.h = Header<MmsAccessoryMotionKeyV1>();
        key.frame = frame;
        key.flags = selected ? MMS_MOTION_KEY_SELECTED : 0;
        if (!frozen->Pose(values, key.pose)) return false;
        AppendMotionRecord(motion->keys, key, bytes, limit);
        return true;
    };
    const auto rememberAuthor = [&](const negative_frames::authoring::Ptr& author) {
        if (author && author->Author()) {
            const auto& lanes = author->Author()->Data().lanes;
            if (lanes.size() != 12 || !accessory_sampling::VisitAuthoredParents(lanes[10].track, lanes[11].track,
                &parentCapture, remember)) return false;
        }
        return true;
    };
    for (const auto& key : frozen->negative) {
        if (!rememberAuthor(key.author) || !rememberAuthor(key.zeroIncoming) ||
            !appendKey(key.frame, key.selected, key.values)) return MMS_E_FAILED;
    }
    if (!frozen->negative.empty()) {
        const auto& last = frozen->negative.back();
        motion->tail.firstFrame = last.frame;
        if (const auto tail = negative_frames::detail::ActiveZeroIncoming(last, negative_frames::authoring::Family::Accessory))
            motion->tail.mode = tail->Semantics() == negative_frames::authoring::Mode::Native
                ? MMS_ACCESSORY_CURVE_NATIVE : MMS_ACCESSORY_CURVE_AUTHORED;
    }
    for (const auto& key : frozen->positive)
        if (!appendKey(int32_t(key.frame), key.selected != 0, accessory_sampling::NativeValues(key))) return MMS_E_FAILED;
    if (motion->keys.size() > UINT32_MAX) return MMS_E_MEMORY;
    motion->info.h = Header<MmsAccessoryMotionSourceInfoV1>();
    motion->info.object = data.object;
    motion->info.sceneGeneration = app.SceneGeneration();
    motion->info.sceneRevision = app.SceneRevision();
    motion->info.keyCount = static_cast<uint32_t>(motion->keys.size());
    motion->track = frozen;
    motion->sample = [frozen = std::move(frozen)](const EvaluationTime& time, MmsAccessoryMotionPoseV1& out,
        std::array<float, 3>* parentRest) {
        return frozen->Sample(time, out, parentRest);
    };
    data.retainedBytes = bytes;
    data.accessoryMotion = std::move(motion);
    return MMS_OK;
}
} // namespace
