// Included in the full-profile curve host after the strict TargetChannels reader.
namespace {
std::size_t CopyAuthoringIndex(Kind kind, int slot) {
    switch(kind) {
    case Kind::Camera:case Kind::Light:case Kind::Shadow:case Kind::Gravity:
        if(slot!=0)throw std::invalid_argument("global copy authoring requires slot zero");
        return static_cast<std::size_t>(kind);
    case Kind::Accessory:
        if(slot<0||slot>=255)throw std::invalid_argument("invalid accessory copy authoring slot");
        return std::size_t(slot)+4;
    default:throw std::invalid_argument("unknown global copy authoring kind");
    }
}
void ValidateCopyCallbacks(const std::vector<Channel>& channels) {
    // Inspect the callable without copying it: an opaque closure's copy
    // constructor can itself access external state or have side effects.
    for(const auto& channel:channels)
        if(channel.sample&&!CanonicalCameraTiming(channel))
            throw std::invalid_argument("opaque global copy authoring callback");
}
void ValidateCopyChannels(const std::vector<Channel>& channels, Kind kind, bool baseline) {
    const auto& fields=Fields(kind);
    if(channels.size()!=fields.size())throw std::invalid_argument("invalid global copy authoring lanes");
    std::string detail;
    for(std::size_t c=0;c<channels.size();++c) {
        const auto& channel=channels[c];const auto& track=channel.track;const auto& field=fields[c];
        if(channel.id!=field.id||track.discrete!=field.discrete||!ac::Validate(track,detail)||
           (!baseline&&track.keys.empty())||(!track.keys.empty()&&track.keys.front().frame!=0))
            throw std::invalid_argument("invalid global copy authoring track");
        if(!std::isfinite(channel.base)||!std::isfinite(channel.minimum)||!std::isfinite(channel.maximum)||
           channel.minimum>channel.maximum)
            throw std::invalid_argument("invalid global copy authoring display bounds");
        for(const auto& key:track.keys) {
            if(key.frame>frame_limits::maximum||(!baseline&&(key.value<field.minimum||key.value>field.maximum))||
               (field.discrete&&std::floor(key.value)!=key.value))
                throw std::invalid_argument("invalid global copy authoring key value");
        }
        // Native baseline lanes share their frame domain. Load can deliberately
        // retain an entirely empty baseline while restoring valid authoring.
        if(baseline&&c) {
            const auto& first=channels.front().track.keys;
            if(track.keys.size()!=first.size())throw std::invalid_argument("inconsistent global copy authoring baseline");
            for(std::size_t i=0;i<first.size();++i)if(track.keys[i].frame!=first[i].frame)
                throw std::invalid_argument("inconsistent global copy authoring baseline frames");
        }
        // Metadata may be inactive after scalar editing (including the -1
        // geometry sentinel); never normalize or discard such stored rows.
        // The root's raw bytes are not sampled and may occupy the full byte
        // range. Other controls use native timing, including crossed/endpoint X.
        for(std::size_t i=0;i<channel.nativeControls.size();++i)
            for(double value:channel.nativeControls[i])
                if(!std::isfinite(value)||value<0||value>(i?127:255))
                    throw std::invalid_argument("invalid global copy native controls");
        for(const auto& geometry:channel.controlGeometry)for(double value:geometry)
            if(!std::isfinite(value))throw std::invalid_argument("invalid global copy control geometry");
        if(!channel.preservedCameraIntervals.empty()&&
           (kind!=Kind::Camera||c>=8||!CanonicalCameraTiming(channel)))
            throw std::invalid_argument("invalid global copy exact camera owner");
        int previousEnd=-1;
        for(const auto& interval:channel.preservedCameraIntervals) {
            if(!PreservedCurrent(channel,interval)||interval.first<previousEnd||
               interval.sourceValueFirst<field.minimum||interval.sourceValueFirst>field.maximum||
               interval.sourceValueLast<field.minimum||interval.sourceValueLast>field.maximum||
               SamplePreservedSource(interval,interval.first).value!=interval.geometry[0]||
               SamplePreservedSource(interval,interval.last).value!=interval.geometry[3])
                throw std::invalid_argument("invalid global copy exact camera interval");
            previousEnd=interval.last;
        }
    }
}
template<class Key> std::vector<Channel> CopyNativeChannels(const Key* pool, Kind kind) {
    const auto capacity=mdl::KeyPoolCapacity(pool);
    // TargetChannels checks every later backlink. Check the head too, without
    // weakening or changing that shared reader's existing callers.
    if(!pool||!capacity||pool[0].previous)
        throw std::invalid_argument("invalid global copy native head");
    const NativeKeyView view{pool,capacity,
        [](const void* source,std::uint32_t index) noexcept -> const void* {
            return static_cast<const Key*>(source)+index;
        }};
    return TargetChannels(view,kind);
}
std::vector<Channel> CopyNativeChannels(MMDApp& app, Kind kind, int slot) {
    switch(kind) {
    case Kind::Camera:return CopyNativeChannels(app.CameraKeys(),kind);
    case Kind::Light:return CopyNativeChannels(app.LightKeys(),kind);
    case Kind::Shadow:return CopyNativeChannels(app.ShadowKeys(),kind);
    case Kind::Gravity:return CopyNativeChannels(app.GravityKeys(),kind);
    case Kind::Accessory:return CopyNativeChannels(app.AccessoryKeys(slot),kind);
    default:throw std::invalid_argument("unknown global copy native kind");
    }
}
}

bool CaptureCopyAuthoring(MMDApp& app,const std::vector<CopyAuthoringTarget>& targets,
                          std::vector<CopyAuthoring>& out,std::wstring& error) {
    out.clear();error.clear();
    try {
        // Validate selectors even when there is no registry entry. No author
        // means no native traversal: raw clipboard admission is a later stage.
        for(const auto& target:targets)CopyAuthoringIndex(target.kind,target.slot);
        std::array<bool,259> seen{};
        std::vector<CopyAuthoring> captured;
        for(const auto& target:targets) {
            const auto index=CopyAuthoringIndex(target.kind,target.slot);
            if(seen[index])continue;
            seen[index]=true;
            const auto found=states.find({&app,target.kind,target.slot});
            if(found==states.end()||!StateIdentityCurrent(found->second,app,target.kind,target.slot))continue;
            // A registration may intentionally add a sparse authored key even
            // when the native row equals its old baseline. Reconcile alone
            // cannot infer that intent, so leave the pending batch untouched.
            for(auto* batch=LegacyRegistrationBatch::active_;batch;batch=batch->previous_)
                if(batch->app_==&app&&!batch->frames_[index].empty())
                    throw std::invalid_argument("unfinished global copy authoring registration");
            const State& stored=found->second;
            ValidateCopyCallbacks(stored.channels);
            ValidateCopyCallbacks(stored.baseline);
            ValidateCopyChannels(stored.channels,target.kind,false);
            ValidateCopyChannels(stored.baseline,target.kind,true);
            // Copy construction preserves revision/author without advancing
            // NextAuthoringRevision. Never default-construct a temporary State.
            State detached=stored;
            const auto native=CopyNativeChannels(app,target.kind,target.slot);
            Reconcile(detached,native);
            ValidateCopyChannels(detached.channels,target.kind,false);
            captured.push_back({target.kind,target.slot,std::move(detached.channels)});
        }
        out.swap(captured);return true;
    }catch(const std::bad_alloc&){throw;}
    catch(const std::exception& failure) {
        const char* message=failure.what();
        error.assign(message,message+std::strlen(message));return false;
    }
}

namespace {
bool EnvironmentKind(Kind kind) noexcept {
    return kind == Kind::Light || kind == Kind::Shadow || kind == Kind::Gravity;
}

bool CaptureGlobalSampling(MMDApp& app, Kind kind, int slot, std::uint64_t limit, std::vector<Channel>& out,
                           std::uint64_t& retainedBytes) {
    retainedBytes = 0;
    out.clear();
    const auto found = states.find({&app, kind, slot});
    if (found == states.end() || !StateIdentityCurrent(found->second, app, kind, slot) ||
        found->second.nativeCameraTiming) return true;
    if (kind != Kind::Camera) {
        // Other global authoring is scalar, with no detached counterpart to
        // callbacks that may depend on editor state or caller lifetime.
        for (const auto* channels : {&found->second.channels, &found->second.baseline})
            if (std::any_of(channels->begin(), channels->end(),
                            [](const Channel& channel) { return bool(channel.sample); })) return false;
    }
    const auto bytes = RetainedChannelsBytes(found->second.channels);
    if (bytes == UINT64_MAX) return false;
    if (bytes > limit) throw std::bad_alloc();
    std::vector<CopyAuthoring> copy;
    std::wstring error;
    if (!CaptureCopyAuthoring(app, {{kind, slot}}, copy, error)) return false;
    if (copy.empty()) return true;
    auto& channels = copy.front().channels;
    ValidateCopyCallbacks(channels);
    // The only allowed callback is the stateless canonical native sampler.
    // No editor caches or live fallbacks need to survive the capture.
    for (auto& channel : channels) decltype(channel.mmdFallback){}.swap(channel.mmdFallback);
    retainedBytes = RetainedChannelsBytes(channels);
    if (retainedBytes > limit) throw std::bad_alloc();
    out = std::move(channels);
    return true;
}
}

bool CaptureCameraSampling(MMDApp& app, std::uint64_t limit, std::vector<Channel>& out,
                           std::uint64_t& retainedBytes) {
    return CaptureGlobalSampling(app, Kind::Camera, 0, limit, out, retainedBytes);
}

bool CaptureEnvironmentSampling(MMDApp& app, Kind kind, std::uint64_t limit, std::vector<Channel>& out,
                                std::uint64_t& retainedBytes) {
    if (!EnvironmentKind(kind)) return false;
    return CaptureGlobalSampling(app, kind, 0, limit, out, retainedBytes);
}

bool CaptureAccessorySampling(MMDApp& app, int slot, std::uint64_t limit, std::vector<Channel>& out,
                              std::uint64_t& retainedBytes) {
    if (slot < 0 || slot >= 255 || !app.AccessorySlot(slot)) return false;
    return CaptureGlobalSampling(app, Kind::Accessory, slot, limit, out, retainedBytes);
}

namespace {
std::array<std::uint64_t, 2> GlobalAuthoringStamp(MMDApp& app, Kind kind, int slot = 0) {
    const auto found = states.find({&app, kind, slot});
    if (found == states.end() || !StateIdentityCurrent(found->second, app, kind, slot)) return {};
    return {found->second.revision, AuthoringDigest(found->second)};
}
}

std::array<std::uint64_t, 2> CameraAuthoringStamp(MMDApp& app) {
    return GlobalAuthoringStamp(app, Kind::Camera);
}

std::array<std::uint64_t, 2> EnvironmentAuthoringStamp(MMDApp& app, Kind kind) {
    return EnvironmentKind(kind) ? GlobalAuthoringStamp(app, kind) : std::array<std::uint64_t, 2>{};
}

std::array<std::uint64_t, 2> AccessoryAuthoringStamp(MMDApp& app, int slot) {
    return GlobalAuthoringStamp(app, Kind::Accessory, slot);
}

namespace {
template<class Key> size_t CountGlobalNativeKeys(const Key* pool) {
    const auto capacity = mdl::KeyPoolCapacity(pool);
    if (!capacity || !mdl::KeyPoolIdentity(pool) || pool[0].frame || pool[0].previous)
        throw std::invalid_argument("unowned or invalid global track");
    size_t used = 1;
    for (size_t index = 0; pool[index].next; ++used) {
        const auto next = pool[index].next;
        if (next >= capacity || pool[next].previous != index || pool[next].frame <= pool[index].frame ||
            pool[next].frame > frame_limits::maximum)
            throw std::invalid_argument("invalid global track");
        index = next;
    }
    return used;
}

void PrepareGlobalChannelsForEdit(MMDApp& app, Kind kind, int slot, bool useNative, std::uint64_t limit,
                                  std::vector<Channel>& out) {
    const auto& fields = Fields(kind);
    if (!useNative) {
        std::vector<Channel> channels(fields.size());
        for (size_t i = 0; i < fields.size(); ++i) {
            channels[i].id = fields[i].id;
            channels[i].track.discrete = fields[i].discrete;
        }
        out = std::move(channels);
        return;
    }
    size_t used;
    switch (kind) {
    case Kind::Camera: used = CountGlobalNativeKeys(app.CameraKeys()); break;
    case Kind::Light: used = CountGlobalNativeKeys(app.LightKeys()); break;
    case Kind::Shadow: used = CountGlobalNativeKeys(app.ShadowKeys()); break;
    case Kind::Gravity: used = CountGlobalNativeKeys(app.GravityKeys()); break;
    case Kind::Accessory: used = CountGlobalNativeKeys(app.AccessoryKeys(slot)); break;
    default: throw std::invalid_argument("unsupported global track for curve replacement");
    }
    const auto rowCost = fields.size() * (sizeof(ac::Key) +
        (kind == Kind::Camera ? 2 * sizeof(std::array<double, 4>) : 0));
    if (used > limit / rowCost) throw std::bad_alloc();
    auto channels = CopyNativeChannels(app, kind, slot);
    if (RetainedChannelsBytes(channels) > limit) throw std::bad_alloc();
    out = std::move(channels);
}
}

void PrepareCameraChannelsForEdit(MMDApp& app, bool useNative, std::uint64_t limit, std::vector<Channel>& out) {
    PrepareGlobalChannelsForEdit(app, Kind::Camera, 0, useNative, limit, out);
}

void PrepareEnvironmentChannelsForEdit(MMDApp& app, Kind kind, bool useNative, std::uint64_t limit,
                                       std::vector<Channel>& out) {
    if (!EnvironmentKind(kind)) throw std::invalid_argument("invalid environment track");
    PrepareGlobalChannelsForEdit(app, kind, 0, useNative, limit, out);
}

void PrepareAccessoryChannelsForEdit(MMDApp& app, unsigned slot, bool useNative, std::uint64_t limit,
                                     std::vector<Channel>& out) {
    if (slot >= 255 || !app.AccessorySlot(slot)) throw std::invalid_argument("invalid accessory track");
    PrepareGlobalChannelsForEdit(app, Kind::Accessory, static_cast<int>(slot), useNative, limit, out);
}

bool SampleCameraAuthoring(const std::vector<Channel>& channels, double frame, int floor,
                           std::array<double,11>& values) {
    const auto& fields = Fields(Kind::Camera);
    if (channels.size() != values.size() || fields.size() != values.size()) return false;
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const auto& channel = channels[i];
        const double value = SampleValue(channel, channel.track.discrete ? double(floor) : frame);
        if (!std::isfinite(value)) return false;
        const double clamped = std::clamp(value, fields[i].minimum, fields[i].maximum);
        values[i] = float(i >= 3 && i < 6 ? clamped * pi / 180 : clamped);
    }
    return true;
}

namespace {
bool SampleScalarGlobalAuthoring(Kind kind, const std::vector<Channel>& channels, double frame, int floor,
                                std::array<double,16>& values) {
    if (!std::isfinite(frame) || frame < 0 ||
        floor < 0 || floor > frame_limits::maximum) return false;
    const auto& fields = Fields(kind);
    if (channels.size() != fields.size()) return false;
    // Scalar lanes can also use STEP segments. A rounded double must not
    // cross a key when the rational time still belongs to the lower frame.
    const double first = floor;
    const double continuous = std::clamp(frame, first, std::nextafter(first + 1.0, first));
    std::array<double,16> sampled{};
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const auto& channel = channels[i];
        const auto& field = fields[i];
        if (channel.sample) return false;
        const double value = ac::Evaluate(channel.track, field.discrete ? first : continuous).value;
        if (!std::isfinite(value)) return false;
        auto clamped = std::clamp(value, field.minimum, field.maximum);
        if (kind == Kind::Accessory && i >= 3 && i < 6) clamped = clamped * pi / 180;
        sampled[i] = field.discrete ? double(static_cast<std::int32_t>(clamped)) : double(float(clamped));
    }
    values = sampled;
    return true;
}
}

bool SampleEnvironmentAuthoring(Kind kind, const std::vector<Channel>& channels, double frame, int floor,
                                std::array<double,16>& values) {
    return EnvironmentKind(kind) && SampleScalarGlobalAuthoring(kind, channels, frame, floor, values);
}

bool SampleAccessoryAuthoring(const std::vector<Channel>& channels, double frame, int floor,
                              std::array<double,16>& values) {
    return SampleScalarGlobalAuthoring(Kind::Accessory, channels, frame, floor, values);
}
