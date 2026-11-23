#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mms/evaluation.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <string_view>
#include <thread>
#include <vector>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
MmsString Text(std::string_view text) { return {text.data(), text.size()}; }
bool Same(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
bool Same(MmsObjectRef a, MmsObjectRef b) { return Same(a.id, b.id) && a.generation == b.generation; }

struct Probe {
    const MmsHostV1* host;
    MmsEvaluationApiV1_8 motion{};
    MmsEvaluationApiV1_9 writer{};
    MmsEvaluationApiV1_10 signedWriter{};
    MmsEvaluationApiV1_11 morphMotion{};
    MmsEvaluationApiV1_12 morphWriter{};
    MmsSceneApiV1 scene{};
    bool signedFixture=false, firstNegative=false;
    bool livePhysics=false;
    HWND testWindow = nullptr;
    HMODULE module = nullptr;
    MmsHandle held = 0;
    MmsId replacedBone{};
    MmsBoneMotionKeyV1 replacementKey{};
    MmsBoneMotionInfoV1 initial{};
    std::vector<MmsBoneMotionKeyV1> heldKeys;
    MmsMorphMotionInfoV1 initialMorph{};
    std::vector<MmsMorphMotionKeyV1> heldMorphKeys;
    MmsId replacedMorph{};
    void Log(std::string_view text) { host->log(host->context, 1, Text(text)); }
};

struct Lease {
    const MmsEvaluationApiV1_7& api;
    MmsHandle value = 0;
    ~Lease() { if (value) api.release(api.context, value); }
};

constexpr wchar_t kWriteProbeWindow[] = L"MMSBoneMotionWriteProbe";
constexpr UINT kWriteProbeCommand = WM_APP + 0x52;

struct MotionRows {
    MmsBoneMotionInfoV1 info{};
    MmsBoneMotionTrackV1 tracks[2]{};
    std::vector<MmsBoneMotionKeyV1> keys[2];
};
bool ReadRows(Probe& p, Lease& source, MotionRows& rows) {
    const auto& api = p.motion;
    auto* ctx = api.base.context;
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>()};
    if (api.createBoneMotionSource(ctx, &query, &source.value) != MMS_OK ||
        api.describeBoneMotion(ctx, source.value, &rows.info) != MMS_OK || rows.info.trackCount < 2) return false;
    for (uint32_t i = 0; i < 2; ++i) {
        auto& track = rows.tracks[i];
        if (api.boneMotionTrackAt(ctx, source.value, i, &track) != MMS_OK) return false;
        rows.keys[i].resize(track.keyCount);
        if (api.readBoneMotionKeys(ctx, source.value, track.firstKey, track.keyCount, rows.keys[i].data()) != MMS_OK)
            return false;
    }
    return true;
}
const MmsBoneMotionKeyV1* Frame(const MotionRows& rows, unsigned bone, int frame) {
    const auto& keys = rows.keys[bone];
    const auto found = std::find_if(keys.begin(), keys.end(), [&](const auto& key) { return key.frame == frame; });
    return found == keys.end() ? nullptr : &*found;
}
bool Original(const MotionRows& rows) {
    const auto* old = Frame(rows, 0, 15);
    const auto* negative = Frame(rows, 0, -7);
    const auto* outside = Frame(rows, 1, 31);
    return old && old->position[0] == 3.25 && (old->flags & MMS_MOTION_KEY_SELECTED) &&
        negative && negative->position[0] == 8.5 && outside && outside->position[0] == 3.25 &&
        !Frame(rows, 0, 18) && !Frame(rows, 1, 20);
}
bool Replaced(const MotionRows& rows) {
    const auto* inserted = Frame(rows, 0, 18);
    const auto* second = Frame(rows, 1, 20);
    const auto* negative = Frame(rows, 0, -7);
    const auto* outside = Frame(rows, 1, 31);
    return inserted && inserted->position[0] == 9.5 && inserted->scale[0] == 2 &&
        inserted->scaleInterpolation[1] == 31 && (inserted->flags & MMS_MOTION_KEY_PHYSICS_DISABLED) &&
        !(inserted->flags & MMS_MOTION_KEY_SELECTED) && second && second->position[0] == -6.5 &&
        negative && negative->position[0] == 8.5 && outside && outside->position[0] == 3.25 && !Frame(rows, 0, 15);
}
bool SignedReplaced(const MotionRows& rows, bool firstNegative) {
    const auto* key=Frame(rows,0,-9);
    if(!key||key->position[0]!=11.25||key->scale[0]!=0.5||key->interpolation[0]!=20||key->scaleInterpolation[1]!=31||
       key->flags!=(MMS_MOTION_KEY_NATIVE_CONTROLS|MMS_MOTION_KEY_PHYSICS_KNOWN|MMS_MOTION_KEY_PHYSICS_DISABLED))return false;
    if(firstNegative)return true;
    const auto* zero=Frame(rows,0,0);
    const auto* positive=Frame(rows,0,18);
    const auto* second=Frame(rows,1,-4);
    const auto* outside=Frame(rows,1,31);
    return zero&&zero->position[0]==6&&positive&&positive->position[0]==9.5&&second&&second->position[0]==-2.25&&
        outside&&outside->position[0]==3.25&&!Frame(rows,0,15)&&!Frame(rows,0,-7);
}
MmsResult WriteSignedFixture(Probe& p) {
    const auto& base=p.motion.base;
    Lease source{base};
    MotionRows original;
    if(!ReadRows(p,source,original))return MMS_E_FAILED;
    if(p.firstNegative?Frame(original,0,-9)!=nullptr:!Original(original))return MMS_E_FAILED;
    MmsBoneMotionKeyV1 inserted{};
    inserted.h=Header<MmsBoneMotionKeyV1>();inserted.frame=-9;
    inserted.flags=MMS_MOTION_KEY_NATIVE_CONTROLS|MMS_MOTION_KEY_PHYSICS_KNOWN|MMS_MOTION_KEY_PHYSICS_DISABLED;
    inserted.position[0]=11.25;inserted.rotation[3]=1;inserted.scale[0]=.5;inserted.scale[4]=inserted.scale[8]=1;
    for(unsigned i=0;i<16;++i)inserted.interpolation[i]=i<8?20:107;
    constexpr uint8_t controls[]{7,31,88,119};
    std::copy_n(controls,4,inserted.scaleInterpolation);
    MmsBoneMotionKeyV1 first[]{inserted,{},{}},second[2]{};
    if(!p.firstNegative) {
        first[1]=*Frame(original,0,0);first[1].position[0]=6;
        first[2]=*Frame(original,0,15);first[2].frame=18;first[2].position[0]=9.5;
        second[0]=inserted;second[0].frame=-4;second[0].position[0]=-2.25;
        second[1]=*Frame(original,1,0);
    }
    MmsBoneMotionTrackEditV1 tracks[]{{original.tracks[0].bone,{first,p.firstNegative?1u:3u,sizeof(first[0]),1}},
                                     {original.tracks[1].bone,{second,2,sizeof(second[0]),1}}};
    const MmsBoneMotionReplaceV1 edit{Header<MmsBoneMotionReplaceV1>(),-10,p.firstNegative?-1:25,
        {tracks,p.firstNegative?1u:2u,sizeof(tracks[0]),1}};
    const auto replace=[&](const auto& batch) {return p.signedWriter.replaceSignedBoneMotionRange(base.context,source.value,&batch);};
    if(p.writer.replaceBoneMotionRange(base.context,source.value,&edit)!=MMS_E_ARGUMENT)return MMS_E_FAILED;
    if(!p.firstNegative) {
        // A malformed positive key must leave the valid negative keys and the
        // positive pool untouched, including the registered frame-zero anchor.
        first[1].position[0]=std::numeric_limits<double>::quiet_NaN();
        if(replace(edit)!=MMS_E_ARGUMENT)return MMS_E_FAILED;
        first[1].position[0]=6;
        Lease untouched{base};MotionRows intact;
        if(!ReadRows(p,untouched,intact)||!Original(intact)||
           std::memcmp(intact.info.registeredKeyDigest,original.info.registeredKeyDigest,32))return MMS_E_FAILED;
    }
    if(const auto result=replace(edit);result!=MMS_OK)return result;
    if(replace(edit)!=MMS_E_STALE)return MMS_E_FAILED;
    Lease after{base};MotionRows changed;
    if(!ReadRows(p,after,changed)||!SignedReplaced(changed,p.firstNegative)||
       changed.info.playheadFrame!=original.info.playheadFrame)return MMS_E_FAILED;
    p.replacedBone=tracks[0].bone;p.replacementKey=inserted;
    if(const auto result=base.retain(base.context,source.value,&p.held);result!=MMS_OK)return result;
    p.Log("motion write committed atomically and stale retry refused");
    return MMS_OK;
}
MmsResult WriteFixture(Probe& p) {
    const auto& base = p.motion.base;
    auto* ctx = base.context;
    Lease source{base};
    MotionRows original;
    if (!ReadRows(p, source, original) || !Original(original)) return MMS_E_FAILED;
    MmsBoneMotionKeyV1 first = *Frame(original, 0, 15);
    MmsBoneMotionKeyV1 second = *Frame(original, 1, 31);
    first.frame = 18;
    first.position[0] = 9.5;
    first.scale[0] = 2;
    std::copy_n(std::array<uint8_t,4>{7,31,88,119}.data(), 4, first.scaleInterpolation);
    second.frame = 20;
    second.position[0] = -6.5;
    MmsBoneMotionTrackEditV1 tracks[]{{original.tracks[0].bone, {&first, 1, sizeof(first), 1}},
                                    {original.tracks[1].bone, {&second, 1, sizeof(second), 1}}};
    const MmsBoneMotionReplaceV1 edit{Header<MmsBoneMotionReplaceV1>(), 12, 25, {tracks, 2, sizeof(tracks[0]), 1}};
    const auto replace = [&](const auto& value) { return p.writer.replaceBoneMotionRange(ctx, source.value, &value); };
    MmsResult worker = MMS_OK;
    std::thread denied([&] { worker = replace(edit); });
    denied.join();
    if (worker != MMS_E_THREAD) return MMS_E_FAILED;
    const auto translation = second.position[0];
    second.position[0] = std::numeric_limits<double>::quiet_NaN();
    if (replace(edit) != MMS_E_ARGUMENT) return MMS_E_FAILED;
    second.position[0] = translation;
    Lease afterError{base};
    MotionRows intact;
    if (!ReadRows(p, afterError, intact) || !Original(intact) ||
        std::memcmp(original.info.registeredKeyDigest, intact.info.registeredKeyDigest,
                    sizeof(original.info.registeredKeyDigest))) return MMS_E_FAILED;

    const MmsBoneMotionTrackEditV1 empty{original.tracks[0].bone, {nullptr, 0, sizeof(first), 1}};
    const MmsBoneMotionReplaceV1 noChange{Header<MmsBoneMotionReplaceV1>(), 22, 22, {&empty, 1, sizeof(empty), 1}};
    if (auto result = replace(noChange); result != MMS_OK) return result;
    if (auto result = replace(edit); result != MMS_OK) return result;
    if (replace(edit) != MMS_E_STALE) return MMS_E_FAILED;
    Lease after{base};
    MotionRows changed;
    if (!ReadRows(p, after, changed) || !Replaced(changed)) return MMS_E_FAILED;
    for (unsigned bone = 0; bone < 2; ++bone) {
        for (const auto& key : original.keys[bone]) {
            if (key.frame >= edit.firstFrame && key.frame <= edit.lastFrame) continue;
            const auto* still = Frame(changed, bone, key.frame);
            if (!still || std::memcmp(still, &key, sizeof(key))) return MMS_E_FAILED;
        }
    }
    MmsBoneMotionKeyV1 immutable{};
    if (p.motion.readBoneMotionKeys(ctx, source.value, original.tracks[0].firstKey + 2, 1, &immutable) != MMS_OK ||
        immutable.frame != 15 || immutable.position[0] != 3.25) return MMS_E_FAILED;
    p.replacedBone = tracks[0].bone;
    p.replacementKey = first;
    if (const auto result = base.retain(ctx, source.value, &p.held); result != MMS_OK) return result;
    p.Log("motion write committed atomically and stale retry refused");
    return MMS_OK;
}
struct MorphWriteRows {
    MmsMorphMotionInfoV1 info{};
    MmsMorphMotionTrackV1 tracks[2]{};
    std::vector<MmsMorphMotionKeyV1> keys[2];
};

bool ReadMorphWriteRows(Probe& p, Lease& lease, MorphWriteRows& out, bool changed, bool requireUnmarked = true) {
    const auto& api = p.morphWriter.base;
    auto* ctx = lease.api.context;
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>()};
    if (api.createMorphMotionSource(ctx, &query, &lease.value) != MMS_OK ||
        api.describeMorphMotion(ctx, lease.value, &out.info) != MMS_OK) return false;
    for (unsigned i = 0; i < out.info.trackCount; ++i) {
        MmsMorphMotionTrackV1 track{};
        if (api.morphMotionTrackAt(ctx, lease.value, i, &track) != MMS_OK) return false;
        if (track.keyCount != 4) continue;
        std::vector<MmsMorphMotionKeyV1> keys(track.keyCount);
        if (api.readMorphMotionKeys(ctx, lease.value, track.firstKey, track.keyCount, keys.data()) != MMS_OK ||
            keys[1].frame != 0 || keys[3].frame != 15 || keys[3].weight != 0) return false;
        unsigned row;
        if (keys[1].weight == (changed ? .75f : .5f)) row = 0;
        else if (keys[1].weight == (changed ? .25f : .3f)) row = 1;
        else continue;
        if (!out.keys[row].empty()) return false;
        if (changed) {
            if (keys[0].frame != (row ? -7 : -8) || keys[0].weight != (row ? -.25f : .125f) ||
                keys[2].frame != (row ? 5 : 13) || keys[2].weight != (row ? .625f : 1.25f) ||
                (requireUnmarked && ((keys[0].flags & MMS_MOTION_KEY_SELECTED) ||
                                     (row && (keys[2].flags & MMS_MOTION_KEY_SELECTED)))))
                return false;
        } else if (keys[0].frame != -2 || keys[0].weight != 0 || keys[2].frame != 13 ||
                   keys[2].weight != keys[1].weight) return false;
        out.tracks[row] = track;
        out.keys[row] = std::move(keys);
    }
    return !out.keys[0].empty() && !out.keys[1].empty();
}

MmsResult MorphWriteCommand(Probe& p, WPARAM action) {
    const auto& writer = p.morphWriter;
    const auto& base = writer.base.base.base.base.base;
    auto* ctx = base.context;
    if (action == 8 || action == 11 || action == 12) {
        // Both fixture vowel tracks have an untouched endpoint at frame 15.
        Lease deleted{base};
        const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>()};
        MmsMorphMotionInfoV1 info{};
        if (auto result = writer.base.createMorphMotionSource(ctx, &query, &deleted.value)) return result;
        if (auto result = writer.base.describeMorphMotion(ctx, deleted.value, &info)) return result;
        unsigned endpoints = 0, legacyRegistered = 0;
        for (uint32_t i = 0; i < info.trackCount; ++i) {
            MmsMorphMotionTrackV1 track{};
            if (auto result = writer.base.morphMotionTrackAt(ctx, deleted.value, i, &track)) return result;
            if (track.flags & MMS_MOTION_MORPH_BASE) continue;
            MmsMorphMotionKeyV1 keys[3]{};
            if (!track.keyCount || track.keyCount > 3 ||
                writer.base.readMorphMotionKeys(ctx, deleted.value, track.firstKey, track.keyCount, keys) != MMS_OK)
                return MMS_E_FAILED;
            unsigned root = 0;
            if (action == 12 && keys[0].frame == -4) {
                ++legacyRegistered;
                root = 1;
            }
            if (keys[root].frame != 0) return MMS_E_FAILED;
            const auto tail = track.keyCount - root - 1;
            if (action == 11) {
                if (tail && (tail != 2 || keys[2].frame != 15 || keys[2].weight != 0 ||
                    (keys[1].frame != 5 && keys[1].frame != 13))) return MMS_E_FAILED;
            } else if (keys[root].weight != 0 ||
                (tail && (tail != 1 || keys[root+1].frame != 15 || keys[root+1].weight != 0))) return MMS_E_FAILED;
            if (tail) ++endpoints;
        }
        return endpoints == 2 && (action != 12 || legacyRegistered == 1) ? MMS_OK : MMS_E_FAILED;
    }
    if (action == 7) {
        Lease lease{base};
        const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>()};
        MmsMorphMotionInfoV1 info{};
        if (auto result = writer.base.createMorphMotionSource(ctx, &query, &lease.value)) return result;
        if (auto result = writer.base.describeMorphMotion(ctx, lease.value, &info)) return result;
        return info.playheadFrame;
    }
    if (action == 4) {
        const MmsMorphMotionTrackEditV1 row{p.replacedMorph, {nullptr, 0, sizeof(MmsMorphMotionKeyV1), 1}};
        const MmsMorphMotionReplaceV1 edit{Header<MmsMorphMotionReplaceV1>(), 14, 14, {&row, 1, sizeof(row), 1}};
        return writer.replaceSignedMorphMotionRange(ctx, p.held, &edit) == MMS_E_STALE ? MMS_OK : MMS_E_FAILED;
    }
    Lease source{base};
    MorphWriteRows original;
    const bool edited = action == 3 || action == 9 || action == 10;
    if (!ReadMorphWriteRows(p, source, original, edited, action == 3)) return MMS_E_NOT_READY;
    if (action == 9) {
        for (const auto& keys : original.keys)
            if (!(keys[0].flags & MMS_MOTION_KEY_SELECTED) || !(keys[2].flags & MMS_MOTION_KEY_SELECTED) ||
                (keys[3].flags & MMS_MOTION_KEY_SELECTED)) return MMS_E_FAILED;
        return MMS_OK;
    }
    if (action == 5) return original.info.playheadFrame == -4 ? MMS_OK : MMS_E_FAILED;
    if (action == 6) {
        const MmsMorphMotionTrackEditV1 row{original.tracks[0].morph, {nullptr, 0, sizeof(MmsMorphMotionKeyV1), 1}};
        const MmsMorphMotionReplaceV1 edit{Header<MmsMorphMotionReplaceV1>(), 14, 14, {&row, 1, sizeof(row), 1}};
        return writer.replaceSignedMorphMotionRange(ctx, source.value, &edit);
    }
    if (action != 1) return MMS_OK;

    const auto key = [](int frame, float weight) {
        return MmsMorphMotionKeyV1{Header<MmsMorphMotionKeyV1>(), frame, MMS_MOTION_KEY_SELECTED, weight, 0};
    };
    MmsMorphMotionKeyV1 left[]{key(-8, .125f), key(0, .75f), key(13, 1.25f)};
    MmsMorphMotionKeyV1 right[]{key(-7, -.25f), key(0, .25f), key(5, .625f)};
    MmsMorphMotionTrackEditV1 rows[]{
        {original.tracks[0].morph, {left, 3, sizeof(left[0]), 1}},
        {original.tracks[1].morph, {right, 3, sizeof(right[0]), 1}}
    };
    MmsMorphMotionReplaceV1 edit{Header<MmsMorphMotionReplaceV1>(), -8, 13, {rows, 2, sizeof(rows[0]), 1}};
    auto write = [&] { return writer.replaceSignedMorphMotionRange(ctx, source.value, &edit); };
    auto workerResult = MMS_OK;
    std::thread worker([&] { workerResult = write(); });
    worker.join();
    if (workerResult != MMS_E_THREAD) return MMS_E_FAILED;
    right[1].frame = 1;
    if (write() != MMS_E_ARGUMENT) return MMS_E_FAILED;
    right[1].frame = 0;
    right[2].weight = std::numeric_limits<float>::quiet_NaN();
    if (write() != MMS_E_ARGUMENT) return MMS_E_FAILED;
    right[2].weight = .625f;
    rows[1].morph = rows[0].morph;
    if (write() != MMS_E_ARGUMENT) return MMS_E_FAILED;
    rows[1].morph = original.tracks[1].morph;
    Lease unchanged{base};
    MorphWriteRows still;
    if (!ReadMorphWriteRows(p, unchanged, still, false)) return MMS_E_FAILED;
    if (const auto result = write(); result != MMS_OK) return result;
    if (write() != MMS_E_STALE) return MMS_E_FAILED;
    Lease after{base};
    MorphWriteRows written;
    if (!ReadMorphWriteRows(p, after, written, true) || written.info.playheadFrame != original.info.playheadFrame ||
        left[0].flags != MMS_MOTION_KEY_SELECTED || right[2].flags != MMS_MOTION_KEY_SELECTED ||
        written.keys[0][2].flags != original.keys[0][2].flags ||
        written.keys[0][1].flags != original.keys[0][1].flags ||
        written.keys[1][1].flags != original.keys[1][1].flags) return MMS_E_FAILED;
    MmsMorphMotionKeyV1 old{};
    if (writer.base.readMorphMotionKeys(ctx, source.value, original.tracks[0].firstKey, 1, &old) != MMS_OK ||
        old.frame != -2 || old.weight != 0) return MMS_E_FAILED;
    p.replacedMorph = rows[0].morph;
    if (const auto result = base.retain(ctx, source.value, &p.held); result != MMS_OK) return result;
    p.Log("morph write committed atomically and stale retry refused");
    return MMS_OK;
}

MmsResult LivePhysicsCommand(Probe& p, WPARAM action) {
    const auto& api = p.motion.base;
    Lease source{api};
    MotionRows rows;
    if (!ReadRows(p, source, rows)) return MMS_E_NOT_READY;
    const auto* key = Frame(rows, 1, 30);
    const auto* anchor = Frame(rows, 1, 0);
    if (!key || !anchor || key->position[0] != 8 || (anchor->flags & MMS_MOTION_KEY_PHYSICS_DISABLED))
        return MMS_E_FAILED;
    const bool disabled = (key->flags & MMS_MOTION_KEY_PHYSICS_DISABLED) != 0;
    if (action == 2 || action == 3) return disabled == (action == 3) ? MMS_OK : MMS_E_FAILED;
    if (disabled || (action != 1 && action != 4)) return MMS_E_ARGUMENT;

    auto after = *key;
    after.flags |= MMS_MOTION_KEY_PHYSICS_DISABLED;
    const MmsBoneMotionTrackEditV1 track{rows.tracks[1].bone, {&after, 1, sizeof(after), 1}};
    const MmsBoneMotionReplaceV1 edit{Header<MmsBoneMotionReplaceV1>(), 30, 30, {&track, 1, sizeof(track), 1}};
    const auto replace = action == 1 ? p.writer.replaceBoneMotionRange : p.signedWriter.replaceSignedBoneMotionRange;
    after.reserved = 1;
    if (replace(api.context, source.value, &edit) != MMS_E_ARGUMENT) return MMS_E_FAILED;
    after.reserved = 0;
    if (const auto result = replace(api.context, source.value, &edit); result != MMS_OK) return result;
    if (replace(api.context, source.value, &edit) != MMS_E_STALE) return MMS_E_FAILED;
    return MMS_OK;
}

LRESULT CALLBACK WriteProbeProc(HWND window, UINT message, WPARAM action, LPARAM param) {
    if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA,
        reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(param)->lpCreateParams));
    if (message != kWriteProbeCommand) return DefWindowProcW(window, message, action, param);
    try {
        auto& p = *reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (p.livePhysics) return LivePhysicsCommand(p, action);
        if (p.morphWriter.replaceSignedMorphMotionRange) return MorphWriteCommand(p, action);
        if (action == 1) return p.signedFixture?WriteSignedFixture(p):WriteFixture(p);
        if (action == 4) {
            const MmsBoneMotionTrackEditV1 row{p.replacedBone, {&p.replacementKey, 1, sizeof(p.replacementKey), 1}};
            if(p.signedFixture) {
                const MmsBoneMotionReplaceV1 signedEdit{Header<MmsBoneMotionReplaceV1>(),-9,-9,{&row,1,sizeof(row),1}};
                return p.signedWriter.replaceSignedBoneMotionRange(p.motion.base.context,p.held,&signedEdit)==MMS_E_STALE?MMS_OK:MMS_E_FAILED;
            }
            const MmsBoneMotionReplaceV1 edit{Header<MmsBoneMotionReplaceV1>(), 12, 25, {&row, 1, sizeof(row), 1}};
            return p.writer.replaceBoneMotionRange(p.motion.base.context, p.held, &edit) == MMS_E_STALE ? MMS_OK : MMS_E_FAILED;
        }
        Lease source{p.motion.base};
        MotionRows rows;
        if (!ReadRows(p, source, rows)) return MMS_E_NOT_READY;
        if(p.signedFixture)return (action==2?(p.firstNegative?!Frame(rows,0,-9):Original(rows)):
            SignedReplaced(rows,p.firstNegative))?MMS_OK:MMS_E_FAILED;
        return (action == 2 ? Original(rows) : Replaced(rows)) ? MMS_OK : MMS_E_FAILED;
    } catch (...) { return MMS_E_FAILED; }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe{host};
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* state) {
    auto& p = *static_cast<Probe*>(state);
    const auto query = [&](uint32_t major, uint32_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, Text("mms.scene.evaluate"), major, minor, bytes, out);
    };
    static_assert(offsetof(MmsEvaluationApiV1_8, createBoneMotionSource) == sizeof(MmsEvaluationApiV1_7));
    static_assert(sizeof(MmsBoneMotionKeyV1) == 168);
    struct Previous { MmsEvaluationApiV1_7 table{}; uint64_t marker = 0x1fcc96a; } old;
    if (query(1, UINT32_MAX, sizeof(old.table), &old.table) != MMS_E_VERSION ||
        query(1, 8, sizeof(old.table), &old.table) != MMS_E_ARGUMENT || old.table.h.size ||
        query(1, 7, sizeof(old.table), &old.table) != MMS_OK || old.table.h.minor != 7 ||
        old.marker != 0x1fcc96a || query(1, 8, sizeof(p.motion), &p.motion) != MMS_OK ||
        p.motion.base.h.minor != 8 || p.motion.base.h.size != sizeof(p.motion)) return MMS_E_FAILED;
    MmsEvaluationCapsV1 caps{};
    if (old.table.getCapabilities(old.table.context, &caps) != MMS_OK || caps.flags != 7) return MMS_E_FAILED;
    if (p.host->queryService(p.host->context, Text("mms.scene"), 1, 0, sizeof(p.scene), &p.scene) != MMS_OK)
        return MMS_E_FAILED;
    if (GetEnvironmentVariableW(L"MMS_TEST_MORPH_MOTION", nullptr, 0)) {
        static_assert(offsetof(MmsEvaluationApiV1_11, createMorphMotionSource) == sizeof(MmsEvaluationApiV1_10));
        if (query(1, 11, sizeof(p.morphMotion) - 1, &p.morphMotion) != MMS_E_ARGUMENT ||
            p.morphMotion.base.base.base.base.h.size ||
            query(1, 11, sizeof(p.morphMotion), &p.morphMotion) != MMS_OK ||
            p.morphMotion.base.base.base.base.h.minor != 11 ||
            p.morphMotion.base.base.base.base.h.size != sizeof(p.morphMotion)) return MMS_E_FAILED;
    }
    const bool morphWrite = GetEnvironmentVariableW(L"MMS_TEST_MORPH_MOTION_WRITE", nullptr, 0) != 0;
    const bool boneWrite = GetEnvironmentVariableW(L"MMS_TEST_MOTION_WRITE", nullptr, 0) != 0;
    if (morphWrite) {
        static_assert(offsetof(MmsEvaluationApiV1_12, replaceSignedMorphMotionRange) == sizeof(MmsEvaluationApiV1_11));
        if (query(1, 12, sizeof(p.morphWriter) - 1, &p.morphWriter) != MMS_E_ARGUMENT ||
            p.morphWriter.base.base.base.base.base.h.size ||
            query(1, 12, sizeof(p.morphWriter), &p.morphWriter) != MMS_OK ||
            p.morphWriter.base.base.base.base.base.h.minor != 12 ||
            p.morphWriter.base.base.base.base.base.h.size != sizeof(p.morphWriter)) return MMS_E_FAILED;
    }
    if (boneWrite) {
        static_assert(offsetof(MmsEvaluationApiV1_9, replaceBoneMotionRange) == sizeof(MmsEvaluationApiV1_8));
        if (query(1, 9, sizeof(p.writer), &p.writer) != MMS_OK || p.writer.base.base.h.minor != 9)
            return MMS_E_FAILED;
        p.signedFixture=GetEnvironmentVariableW(L"MMS_TEST_MOTION_SIGNED",nullptr,0)!=0;
        p.firstNegative=GetEnvironmentVariableW(L"MMS_TEST_MOTION_FRESH",nullptr,0)!=0;
        p.livePhysics=GetEnvironmentVariableW(L"MMS_TEST_MOTION_LIVE_PHYSICS",nullptr,0)!=0;
        static_assert(offsetof(MmsEvaluationApiV1_10,replaceSignedBoneMotionRange)==sizeof(MmsEvaluationApiV1_9));
        if((p.signedFixture || p.livePhysics)&&(query(1,10,sizeof(p.signedWriter),&p.signedWriter)!=MMS_OK||
           p.signedWriter.base.base.base.h.minor!=10||p.signedWriter.base.base.base.h.size!=sizeof(p.signedWriter)))return MMS_E_FAILED;
    }
    if (boneWrite || morphWrite) {
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&WriteProbeProc), &p.module)) return MMS_E_FAILED;
        WNDCLASSW klass{};
        klass.lpfnWndProc = WriteProbeProc;
        klass.hInstance = p.module;
        klass.lpszClassName = kWriteProbeWindow;
        if (!RegisterClassW(&klass)) return MMS_E_FAILED;
        p.testWindow = CreateWindowExW(0, kWriteProbeWindow, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, p.module, &p);
        if (!p.testWindow) { UnregisterClassW(kWriteProbeWindow, p.module); return MMS_E_FAILED; }
    }
    return MMS_OK;
}

const char* Inspect(Probe& p, bool signedFixture, int expectedFrame) {
    MmsSceneQueryV1 query{};
    query.h = Header<MmsSceneQueryV1>();
    query.stage = MMS_STAGE_BIND;
    query.flags = MMS_SCENE_CURRENT_TIME;
    query.channels = MMS_CHANNEL_BONES;
    MmsSnapshotV1 snapshot{};
    if (p.scene.acquire(p.scene.context, &query, &snapshot) != MMS_OK) return "acquire BIND scene";
    struct SceneLease { MmsSceneApiV1& api; MmsHandle handle; ~SceneLease() { api.release(api.context, handle); } } guard{p.scene, snapshot.handle};
    MmsSpan rows{};
    if (p.scene.objects(p.scene.context, snapshot.handle, &rows) != MMS_OK || rows.stride != sizeof(MmsObjectV1))
        return "scene objects";
    const auto* objects = static_cast<const MmsObjectV1*>(rows.data);
    MmsObjectRef object{};
    const auto& api = p.motion;
    auto* ctx = api.base.context;
    MmsEvaluationSourceQueryV1 capture{Header<MmsEvaluationSourceQueryV1>()};
    Lease active{api.base};
    const auto activeResult = api.createBoneMotionSource(ctx, &capture, &active.value);
    if (activeResult != MMS_OK && activeResult != MMS_E_NOT_FOUND) return "current model resolution";
    if (active.value) {
        MmsBoneMotionInfoV1 current{};
        if (api.describeBoneMotion(ctx, active.value, &current) != MMS_OK || !(current.flags & MMS_MOTION_ACTIVE_MODEL))
            return "current model context";
        object = current.object;
    }
    for (uint64_t i = 0; i < rows.count; ++i) {
        if (objects[i].kind == MMS_OBJECT_MODEL && !object.generation) object = objects[i].object;
    }
    if (!object.generation) return "no model";
    MmsSpan bones{};
    if (p.scene.readChannel(p.scene.context, snapshot.handle, object, MMS_CHANNEL_BONES, &bones) != MMS_OK ||
        bones.stride != sizeof(MmsBoneV1) || !bones.count) return "BIND bone identities";

    if (p.held) {
        MmsBoneMotionInfoV1 past{};
        std::vector<MmsBoneMotionKeyV1> retained(p.heldKeys.size());
        if (api.describeBoneMotion(ctx, p.held, &past) != MMS_OK || past.captureId != p.initial.captureId ||
            past.playheadFrame != p.initial.playheadFrame || Same(past.object, object) ||
            api.readBoneMotionKeys(ctx, p.held, 0, uint32_t(retained.size()), retained.data()) != MMS_OK ||
            std::memcmp(retained.data(), p.heldKeys.data(), retained.size() * sizeof(retained[0])))
            return "retained source across project changes";
        auto stale = capture;
        stale.object = past.object;
        MmsHandle refused = 0x78;
        if (api.createBoneMotionSource(ctx, &stale, &refused) != MMS_E_STALE || refused != 0x78)
            return "stale model generation";
        if (api.base.release(ctx, p.held) != MMS_OK) return "release previous source";
        p.held = 0;
    }

    capture.object = object;
    capture.maxRetainedBytes = 1;
    MmsHandle refused = 0x78;
    if (api.createBoneMotionSource(ctx, &capture, &refused) != MMS_E_MEMORY || refused != 0x78 ||
        api.base.createSourceChannels(ctx, &capture, 8, &refused) != MMS_E_ARGUMENT || refused != 0x78)
        return "budget or legacy channel validation";
    capture.maxRetainedBytes = 0;
    Lease source{api.base};
    if (api.createBoneMotionSource(ctx, &capture, &source.value) != MMS_OK) return "capture authored tracks";
    MmsEvaluationSourceInfoV1 sampledInfo{};
    if (api.base.describeSource(ctx, source.value, &sampledInfo) != MMS_E_UNSUPPORTED || sampledInfo.h.size)
        return "legacy sampling description refuses a motion source";
    MmsBoneMotionInfoV1 info{};
    if (api.describeBoneMotion(ctx, source.value, &info) != MMS_OK || !Same(info.object, object) ||
        info.trackCount != bones.count || !info.keyCount || !info.captureId || !info.retainedBytes ||
        (signedFixture && info.playheadFrame != expectedFrame)) return "motion source metadata";
    if (active.value) {
        MmsBoneMotionInfoV1 current{};
        if (api.describeBoneMotion(ctx, active.value, &current) != MMS_OK || current.captureId == info.captureId ||
            std::memcmp(current.registeredKeyDigest, info.registeredKeyDigest, sizeof(info.registeredKeyDigest)))
            return "stable registered key digest";
    }
    const auto* bind = static_cast<const MmsBoneV1*>(bones.data);
    bool negative = false, positive = false, stationary = false;
    uint32_t next = 0;
    for (uint32_t bone = 0; bone < info.trackCount; ++bone) {
        MmsBoneMotionTrackV1 track{};
        if (api.boneMotionTrackAt(ctx, source.value, bone, &track) != MMS_OK ||
            track.firstKey != next || !track.keyCount || !Same(track.bone, bind[bone].id)) return "bone track extent or identity";
        int32_t previous = INT32_MIN;
        std::vector<MmsBoneMotionKeyV1> keys(track.keyCount);
        for (uint32_t offset = 0; offset < track.keyCount;) {
            const auto count = std::min(track.keyCount - offset, MMS_MOTION_MAX_KEYS_PER_READ);
            if (api.readBoneMotionKeys(ctx, source.value, next + offset, count, keys.data() + offset) != MMS_OK)
                return "bone key batch";
            offset += count;
        }
        for (const auto& key : keys) {
            if (key.frame <= previous || key.h.size != sizeof(key) || key.reserved) return "bone key order or layout";
            previous = key.frame;
            if (bone == 0 && key.frame == -7) negative = key.position[0] == 8.5 && (key.flags & MMS_MOTION_KEY_SELECTED);
            if (bone == 0 && key.frame == 15) {
                constexpr uint8_t controls[]{20,40,60,88,18,36,64,92,24,48,72,96,14,34,58,86};
                positive = key.position[0] == 3.25 && key.position[1] == -2 && key.position[2] == 7 &&
                    key.flags == (MMS_MOTION_KEY_SELECTED | MMS_MOTION_KEY_NATIVE_CONTROLS |
                                  MMS_MOTION_KEY_PHYSICS_KNOWN | MMS_MOTION_KEY_PHYSICS_DISABLED) &&
                    !std::memcmp(controls, key.interpolation, sizeof(controls));
            }
            if (bone == 1 && key.frame == 31) stationary = key.position[0] == 3.25 && !(key.flags & MMS_MOTION_KEY_SELECTED);
        }
        next += track.keyCount;
    }
    if (next != info.keyCount || (signedFixture && (!negative || !positive || !stationary))) return "authored fixture values or key selection";
    for (uint32_t i = 0; i < info.ikCount; ++i) {
        MmsBoneMotionIkV1 ik{};
        if (api.boneMotionIkAt(ctx, source.value, i, &ik) != MMS_OK || ik.enabled > 1 ||
            std::none_of(bind, bind + bones.count, [&](const auto& bone) { return Same(ik.bone, bone.id); }))
            return "current IK switch identity";
    }
    MmsBoneMotionKeyV1 untouched{};
    untouched.frame = -99;
    if (api.readBoneMotionKeys(ctx, source.value, info.keyCount, 1, &untouched) != MMS_E_ARGUMENT || untouched.frame != -99 ||
        api.readBoneMotionKeys(ctx, source.value, info.keyCount, 0, nullptr) != MMS_OK ||
        api.readBoneMotionKeys(ctx, source.value, 0, MMS_MOTION_MAX_KEYS_PER_READ + 1, &untouched) != MMS_E_ARGUMENT)
        return "bounded reads preserve caller output";
    if (signedFixture && info.keyCount > MMS_MOTION_MAX_KEYS_PER_READ) return "fixture key count";
    if (signedFixture) {
        if (api.base.retain(ctx, source.value, &p.held) != MMS_OK) return "retain owned source";
        p.initial = info;
        p.heldKeys.resize(info.keyCount);
        bool worker = false;
        std::thread read([&] {
            MmsHandle ignored = 0x78;
            worker = api.readBoneMotionKeys(ctx, p.held, 0, info.keyCount, p.heldKeys.data()) == MMS_OK &&
                api.createBoneMotionSource(ctx, &capture, &ignored) == MMS_E_THREAD && ignored == 0x78;
        });
        read.join();
        if (!worker) return "worker read, UI-only capture";
    }
    char message[160];
    std::snprintf(message, sizeof(message), "motion ABI verified frame=%d tracks=%u keys=%u ik=%u active=%u",
        info.playheadFrame, info.trackCount, info.keyCount, info.ikCount, unsigned(active.value != 0));
    p.Log(message);
    return nullptr;
}

const char* InspectMorphMotion(Probe& p) {
    const auto& api = p.morphMotion;
    const auto& base = api.base.base.base.base;
    auto* ctx = base.context;
    const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND,
        MMS_SCENE_CURRENT_TIME, MMS_CHANNEL_MORPHS};
    MmsSnapshotV1 snapshot{};
    if (p.scene.acquire(p.scene.context, &query, &snapshot) != MMS_OK) return "acquire BIND morphs";
    struct SceneLease { MmsSceneApiV1& api; MmsHandle handle; ~SceneLease() { api.release(api.context, handle); } }
        guard{p.scene, snapshot.handle};
    MmsSpan objects{};
    if (p.scene.objects(p.scene.context, snapshot.handle, &objects) != MMS_OK ||
        objects.stride != sizeof(MmsObjectV1)) return "enumerate models";
    MmsEvaluationSourceQueryV1 capture{Header<MmsEvaluationSourceQueryV1>()};
    Lease active{base};
    MmsMorphMotionInfoV1 info{};
    const auto current = api.createMorphMotionSource(ctx, &capture, &active.value);
    if (current == MMS_OK) {
        if (api.describeMorphMotion(ctx, active.value, &info) != MMS_OK || !(info.flags & MMS_MOTION_ACTIVE_MODEL))
            return "active model capture";
        capture.object = info.object;
    } else if (current != MMS_E_NOT_FOUND) return "resolve active model";
    const auto* object = static_cast<const MmsObjectV1*>(objects.data);
    for (uint64_t i = 0; !capture.object.generation && i < objects.count; ++i)
        if (object[i].kind == MMS_OBJECT_MODEL) capture.object = object[i].object;
    if (!capture.object.generation) return "fixture has no model";

    MmsSpan morphs{};
    if (p.scene.readChannel(p.scene.context, snapshot.handle, capture.object, MMS_CHANNEL_MORPHS, &morphs) != MMS_OK ||
        morphs.stride != sizeof(MmsMorphV1) || !morphs.count) return "read BIND morph identities";
    const auto* bind = static_cast<const MmsMorphV1*>(morphs.data);
    MmsHandle untouched = 0x78;
    capture.maxRetainedBytes = 1;
    if (api.createMorphMotionSource(ctx, &capture, &untouched) != MMS_E_MEMORY || untouched != 0x78 ||
        base.createSourceChannels(ctx, &capture, 16, &untouched) != MMS_E_ARGUMENT || untouched != 0x78)
        return "budget and legacy sample channel checks";
    capture.maxRetainedBytes = 0;
    Lease source{base};
    if (api.createMorphMotionSource(ctx, &capture, &source.value) != MMS_OK) return "capture registered morphs";
    MmsEvaluationSourceInfoV1 incompatible{};
    MmsBoneMotionInfoV1 boneInfo{};
    if (base.describeSource(ctx, source.value, &incompatible) != MMS_E_UNSUPPORTED || incompatible.h.size ||
        api.base.base.base.describeBoneMotion(ctx, source.value, &boneInfo) != MMS_E_UNSUPPORTED || boneInfo.h.size)
        return "reject mismatched source types";
    if (api.describeMorphMotion(ctx, source.value, &info) != MMS_OK || !Same(capture.object, info.object) ||
        info.trackCount != morphs.count || !info.captureId || !info.retainedBytes ||
        info.keyCount > MMS_MOTION_MAX_KEYS_PER_READ) return "validate source metadata";

    std::vector<MmsMorphMotionKeyV1> keys(info.keyCount);
    if (api.readMorphMotionKeys(ctx, source.value, 0, info.keyCount, keys.data()) != MMS_OK) return "read morphed keys";
    uint32_t next = 0, vowels = 0, bases = 0, selectors = 0;
    for (uint32_t i = 0; i < info.trackCount; ++i) {
        MmsMorphMotionTrackV1 track{};
        if (api.morphMotionTrackAt(ctx, source.value, i, &track) != MMS_OK || !Same(track.morph, bind[i].id) ||
            track.firstKey != next || track.keyCount > info.keyCount - next || track.reserved)
            return "track order, identity or bounds";
        for (const auto selected : info.selectors) if (Same(selected, track.morph)) ++selectors;
        if (track.flags & MMS_MOTION_MORPH_BASE) {
            if (track.keyCount) return "PMD base has editable keys";
            ++bases;
            continue;
        }
        bool zero = false;
        for (uint32_t j = track.firstKey; j < track.firstKey + track.keyCount; ++j) {
            if (keys[j].reserved || keys[j].flags & ~MMS_MOTION_KEY_SELECTED ||
                (j != track.firstKey && keys[j-1].frame >= keys[j].frame)) return "signed frame order";
            zero |= keys[j].frame == 0;
        }
        if (!zero) return "track has no zero key";
        const std::string_view name(bind[i].name.data, bind[i].name.bytes);
        if (name == "\xe3\x81\x82" || name == "\xe3\x81\x84") {
            const float peak = name == "\xe3\x81\x82" ? .5f : .3f;
            const auto* key = keys.data() + track.firstKey;
            if (track.keyCount != 4 ||
                key[0].frame != -2 || key[0].weight != 0 ||
                key[1].frame != 0 || key[1].weight != peak ||
                key[2].frame != 13 || key[2].weight != peak ||
                key[3].frame != 15 || key[3].weight != 0) return "registered VSQ vowel keys";
            ++vowels;
        }
        next += track.keyCount;
    }
    const auto selected = std::count_if(std::begin(info.selectors), std::end(info.selectors),
        [](MmsId id) { return id.lo || id.hi; });
    if (vowels != 2 || selectors != selected || next != info.keyCount) return "vowel count or selector identities";
    MmsMorphMotionKeyV1 marker{};
    marker.frame = -77;
    if (api.readMorphMotionKeys(ctx, source.value, info.keyCount, 1, &marker) != MMS_E_ARGUMENT ||
        marker.frame != -77 || api.readMorphMotionKeys(ctx, source.value, info.keyCount, 0, nullptr) != MMS_OK)
        return "key bounds preserve caller output";
    if (p.held) {
        MmsMorphMotionInfoV1 past{};
        std::vector<MmsMorphMotionKeyV1> retained(p.heldMorphKeys.size());
        if (api.describeMorphMotion(ctx, p.held, &past) != MMS_OK || past.captureId != p.initialMorph.captureId ||
            !Same(past.object, p.initialMorph.object) || Same(past.object, info.object) ||
            api.readMorphMotionKeys(ctx, p.held, 0, uint32_t(retained.size()), retained.data()) != MMS_OK ||
            std::memcmp(retained.data(), p.heldMorphKeys.data(), retained.size() * sizeof(retained[0])))
            return "retained snapshot across reload";
        auto stale = capture;
        stale.object = past.object;
        if (api.createMorphMotionSource(ctx, &stale, &untouched) != MMS_E_STALE || untouched != 0x78 ||
            base.release(ctx, p.held) != MMS_OK) return "retired generation checks";
        p.held = 0;
    }
    if (base.retain(ctx, source.value, &p.held) != MMS_OK) return "retain registered morph source";
    p.initialMorph = info;
    p.heldMorphKeys = keys;
    bool workerRead = false;
    std::thread worker([&] {
        MmsMorphMotionInfoV1 read{};
        workerRead = api.describeMorphMotion(ctx, p.held, &read) == MMS_OK && read.captureId == info.captureId &&
            api.readMorphMotionKeys(ctx, p.held, 0, info.keyCount, keys.data()) == MMS_OK &&
            api.createMorphMotionSource(ctx, &capture, &untouched) == MMS_E_THREAD && untouched == 0x78;
    });
    worker.join();
    if (!workerRead) return "worker read and UI-only capture";
    char message[156];
    std::snprintf(message, sizeof(message),
        "morph ABI verified frame=%d tracks=%u keys=%u bases=%u selectors=%u",
        info.playheadFrame, info.trackCount, info.keyCount, bases, selectors);
    p.Log(message);
    return nullptr;
}

void MMS_CALL Event(void* state, const MmsEventV1* event) {
    auto& p = *static_cast<Probe*>(state);
    if (p.testWindow) {
        if (event->kind == MMS_EVENT_PROJECT_OPENED) p.Log("motion write project opened");
        if (event->kind == MMS_EVENT_PROJECT_SAVED) p.Log("motion write project saved");
        return;
    }
    if (event->kind != MMS_EVENT_PROJECT_OPENED || event->payload.bytes < sizeof(MmsProjectEventV1)) return;
    if (p.morphMotion.createMorphMotionSource) {
        if (const auto* error = InspectMorphMotion(p)) {
            p.Log("morph motion ABI verification failed");
            p.Log(error);
        }
        return;
    }
    const auto& project = *static_cast<const MmsProjectEventV1*>(event->payload.data);
    const std::string_view path(project.path.data, project.path.bytes);
    const bool signedFixture = path.find("signed-model-") != std::string_view::npos;
    const int expected = path.find("--5.pmm") != std::string_view::npos ? -5 : 17;
    if (const auto* error = Inspect(p, signedFixture, expected)) {
        p.Log("motion ABI verification failed");
        p.Log(error);
    }
}
MmsResult MMS_CALL Stop(void* state) {
    auto& p = *static_cast<Probe*>(state);
    if (p.testWindow) {
        DestroyWindow(p.testWindow);
        UnregisterClassW(kWriteProbeWindow, p.module);
        p.testWindow = nullptr;
    }
    if (!p.held) return MMS_OK;
    const auto result = p.motion.base.release(p.motion.base.context, p.held);
    if (result == MMS_OK) p.held = 0;
    return result;
}
void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
