#include "native_morph_keys.hpp"
#include <mms/pose.h>
#include "mikumikustudio/legacy_undo_cursor.hpp"
#include "native_key_move_source.hpp"
#include "native_model_multiply.hpp"
#include "native_key_selection.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "native_bone_registration.hpp"
#include "history_runtime.hpp"
#include "native_pose_scope.hpp"
#include "native_range_scale.hpp"
#include "native_model_paste.hpp"
#include "scene_object_history.hpp"
#include "../animation/negative_history.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/morph_curve.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include <array>
#include <algorithm>
#include <cmath>
#include <exception>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <unordered_map>

namespace mikumikustudio::plugins {
namespace {
struct Patch { unsigned slot; mdl::MorphKey before, after; };
struct Dependency { unsigned slot; mdl::MorphKey key; };
struct Rule {
    unsigned morph;
    std::array<char, 20> name;
    mdl::MorphPanel panel;
    unsigned char type;
    bool explicitWeight = false;
};
using Owners = std::map<unsigned, unsigned>;
bool SameKey(mdl::MorphKey a, mdl::MorphKey b, bool marks) noexcept {
    if (!marks) a.allocated = b.allocated = 0;
    return !std::memcmp(&a, &b, sizeof(a));
}
bool SameFloat(float a, float b) noexcept { return !std::memcmp(&a, &b, sizeof(a)); }
template<class Key> bool Marked(const Key* keys, std::size_t capacity) noexcept {
    for (std::size_t slot = 0; keys && slot < capacity; ++slot) if (keys[slot].allocated) return true;
    return false;
}
// Follow every root so shared slots and malformed unrelated tracks cannot
// make a deletion silently unlink somebody else's key. Frame-zero heads may
// carry a nonzero previous sentinel after the legacy last-key deletion.
template<class Read> std::vector<Dependency> TrackChains(unsigned count, std::size_t capacity, Read read, Owners& owners,
    bool reserve=false) {
    owners.clear(); std::vector<Dependency> dependencies;
    if(reserve)dependencies.reserve(capacity);
    for (unsigned morph = 0; morph < count; ++morph) {
        unsigned slot = morph, previous = 0, frame = 0; bool ended = false;
        for (std::size_t hop = 0; hop < capacity; ++hop) {
            if (slot >= capacity || (hop && slot < count) || !owners.emplace(slot, morph).second)
                throw std::invalid_argument("shared or invalid morph key slot");
            const auto key = read(slot);
            if (key.previous >= capacity || key.next >= capacity || key.frame > unsigned(frame_limits::maximum) ||
                !std::isfinite(key.value) || (!hop && key.frame) || (hop && (key.previous != previous || key.frame <= frame)))
                throw std::invalid_argument("invalid morph key link frame or value");
            dependencies.push_back({slot, key});
            if (!key.next) { ended = true; break; }
            previous = slot; frame = key.frame; slot = key.next;
        }
        if (!ended) throw std::invalid_argument("unterminated morph key track");
    }
    return dependencies;
}
std::vector<Dependency> Chains(const mdl::ModelRecord& model, Owners& owners,bool reserve=false) {
    const auto capacity = mdl::MorphKeyCapacity(model.morphKeys);
    if (!model.morphs || !model.morphKeys || model.morphCount > capacity)
        throw std::invalid_argument("missing morph tracks");
    return TrackChains(model.morphCount, capacity, [&](unsigned slot) { return model.morphKeys[slot]; }, owners,reserve);
}
void AddBytes(std::uint64_t& bytes, std::size_t count, std::size_t stride) noexcept {
    if (count > (UINT64_MAX - bytes) / stride) bytes = UINT64_MAX;
    else bytes += std::uint64_t(count) * stride;
}
#include "morph_key_guard.inc"
struct MorphDeletion final : MorphKeyDeletion, std::enable_shared_from_this<MorphDeletion> {
    MMDApp& app;
    unsigned modelSlot;
    unsigned char* model;
    std::shared_ptr<RetainedSceneObject> lifetime;
    mdl::MorphRecord* morphs;
    unsigned count;
    std::uint64_t poolIdentity;
    std::size_t capacity;
    std::vector<Patch> patches;
    std::vector<Rule> rules;
    bool frameLine = false, preserveEditedValues = false, preserveKeyMarks = false;
    bool moving = false, publishedOnce = false;
    std::unique_ptr<RegisteredMorphEdit> registered;
    bool RequiresPhysicsReset() const noexcept override { return !registered || registered->data; }
    HistoryEffects Effects() const noexcept override {
        return RequiresPhysicsReset() ? HistoryEffects::All : HistoryEffects::ProjectData | HistoryEffects::SceneReadout;
    }
    std::vector<unsigned char> moveMarks;
    std::unique_ptr<morph_curve::AuthoredReplacement> author;
    std::uint32_t maxBefore = 0, maxAfter = 0;
    void VisitRetainedModels(void* context,ModelDeletionOwnerVisitor visit) const override {
        visit(context,lifetime);
    }
    MorphDeletion(MMDApp& owner, unsigned slot) : app(owner), modelSlot(slot), model(app.ModelSlot(slot)),
        lifetime(RetainSceneObject(app, MMS_OBJECT_MODEL, slot)), morphs(mdl::Mdl(model)->morphs),
        count(mdl::Mdl(model)->morphCount), poolIdentity(mdl::MorphKeyPoolIdentity(mdl::Mdl(model)->morphKeys)),
        capacity(mdl::MorphKeyCapacity(mdl::Mdl(model)->morphKeys)) {}
    bool Structure() const noexcept {
        if (!lifetime || !lifetime->Present() || app.ModelSlot(modelSlot) != model || !SceneObjectPresent(model, lifetime->Id())) return false;
        const auto& live = *mdl::Mdl(model);
        if (live.morphs != morphs || live.morphCount != count || mdl::MorphKeyPoolIdentity(live.morphKeys) != poolIdentity ||
            mdl::MorphKeyCapacity(live.morphKeys) < capacity) return false;
        if(moving&&!publishedOnce)for(std::size_t i=0;i<moveMarks.size();++i)
            if(live.morphKeys[i].allocated!=moveMarks[i])return false;
        if (registered && (live.physicsMode != registered->physicsMode ||
            !IsolatedMorphStorage(app,modelSlot))) return false;
        for (const auto& rule : rules) {
            const auto& morph = morphs[rule.morph];
            if (morph.panel != rule.panel || morph.type != rule.type || std::memcmp(morph.name, rule.name.data(), rule.name.size())) return false;
        }
        return true;
    }
    struct Candidate final : PreparedMorphKeyDeletion {
        std::shared_ptr<MorphDeletion> source;
        bool forward, published = false, publishWeights = true;
        mdl::MorphKey* pool;
        std::size_t capacity;
        int frame;
        morph_curve::AuthoredLayers layers;
        std::unique_ptr<morph_curve::AuthoredReplacement::Target> author;
        std::optional<negative_frames::MorphReplaySource> signedMorphs;
        std::vector<mdl::MorphKey> current;
        std::vector<Dependency> dependencies;
        std::vector<float> beforeValues, afterValues;
        std::vector<MorphDeletionTarget> zeroTargets;
        struct Cursor { uint32_t before, after; unsigned char active, nextActive; };
        uint32_t* cursors = nullptr;
        unsigned char* active = nullptr;
        std::vector<Cursor> targets;
        const std::vector<MorphDeletionTarget>& ZeroTargets() const noexcept override { return zeroTargets; }
        void VisitRetainedModels(void* context,ModelDeletionOwnerVisitor visit) const override {source->VisitRetainedModels(context,visit);}
        Candidate(std::shared_ptr<MorphDeletion> owner, bool direction) : source(std::move(owner)), forward(direction),
            pool(mdl::Mdl(source->model)->morphKeys), capacity(mdl::MorphKeyCapacity(pool)), frame(source->app.CurrentFrame()) {}
        const mdl::MorphKey* Target(unsigned slot) const noexcept {
            const auto& patches = source->patches;
            const auto found = std::lower_bound(patches.begin(), patches.end(), slot,
                [](const Patch& patch, unsigned index) { return patch.slot < index; });
            if (found != patches.end() && found->slot == slot) return forward ? &found->after : &found->before;
            return slot < capacity ? &pool[slot] : nullptr;
        }
        bool IsCurrent() const noexcept override {
            if (published || !source->Structure() || source->app.CurrentFrame() != frame ||
                mdl::Mdl(source->model)->morphKeys != pool || mdl::MorphKeyCapacity(pool) != capacity ||
                (source->frameLine && mdl::Mdl(source->model)->maxFrame != (forward ? source->maxBefore : source->maxAfter)) ||
                (signedMorphs && !signedMorphs->IsCurrent())) return false;
            for (std::size_t i = 0; i < source->patches.size(); ++i)
                if (!SameKey(current[i], pool[source->patches[i].slot], true)) return false;
            for (const auto& dependency : dependencies)
                if (!SameKey(dependency.key, pool[dependency.slot], true)) return false;
            if (source->registered) {
                if (!source->registered->data) return true;
                const auto& m = *mdl::Mdl(source->model);
                if (cursors != m.morphKeyCursors || active != m.morphTrackActive) return false;
                for (size_t i = 0; i < targets.size(); ++i) {
                    auto index = source->rules[i].morph;
                    if (cursors[index] != targets[i].before || active[index] != targets[i].active) return false;
                }
            }
            for (std::size_t i = 0; i < source->rules.size(); ++i)
                if (!SameFloat(beforeValues[i], source->morphs[source->rules[i].morph].value)) return false;
            return (!author||author->IsCurrent())&&morph_curve::LayersUnchanged(source->model, layers);
        }
        void Publish() noexcept override {
            // The enclosing journal/aggregate validates every participant
            // before publication; other families must not write these fields.
            if (!IsCurrent()) std::terminate();
            for (size_t i = 0; i < source->patches.size(); ++i) {
                const auto& patch = source->patches[i];
                const auto mark = pool[patch.slot].allocated;
                pool[patch.slot] = forward ? patch.after : patch.before;
                if (source->preserveKeyMarks || (source->registered && !source->registered->members[i].mark))
                    pool[patch.slot].allocated = mark;
            }
            for (size_t i = 0; i < targets.size(); ++i) {
                auto index = source->rules[i].morph;
                cursors[index] = targets[i].after;
                active[index] = targets[i].nextActive;
            }
            for (std::size_t i = 0; publishWeights && i < source->rules.size(); ++i) {
                const auto& rule = source->rules[i];
                if (!rule.explicitWeight) source->morphs[rule.morph].value = afterValues[i];
            }
            if (source->frameLine) mdl::Mdl(source->model)->maxFrame = forward ? source->maxAfter : source->maxBefore;
            if(author)author->Publish();
            source->publishedOnce=true;
            published = true;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset();
        std::unique_ptr<PreparedMorphKeyDeletion> candidate;
        if (auto result = PrepareCandidate(forward, false, candidate)) return result;
        out = std::move(candidate); return MMS_OK;
    }
    MmsResult PrepareSigned(bool forward, std::unique_ptr<PreparedMorphKeyDeletion>& out) override {
        return PrepareCandidate(forward, true, out);
    }
    MmsResult PrepareSignedBudgeted(bool forward,std::uint64_t& remainingBytes,
        std::unique_ptr<PreparedMorphKeyDeletion>& out) noexcept override {
        out.reset();if(!Structure())return MMS_E_STALE;
        if(app.CurrentFrame()<frame_limits::minimum||app.CurrentFrame()>frame_limits::maximum)return MMS_E_ARGUMENT;
        return Boundary([&]()->MmsResult {
            const auto liveCapacity=mdl::MorphKeyCapacity(mdl::Mdl(model)->morphKeys);
            model_delete_budget::Bytes bytes;bytes.Add(sizeof(Candidate));
            bytes.Array<Dependency>(liveCapacity);bytes.Nodes<Owners::value_type>(liveCapacity);
            bytes.Array<mdl::MorphKey>(patches.size());
            bytes.Array<float>(rules.size());bytes.Array<float>(rules.size());
            bytes.Array<MorphDeletionTarget>(rules.size());
            bytes.Add(morph_curve::DeletionPreparationBytes(model,liveCapacity));
            if(author)bytes.Add(author->PreparationBytes(liveCapacity));
            auto remaining=remainingBytes;bytes.Take(remaining);
            std::unique_ptr<PreparedMorphKeyDeletion> prepared;
            if(auto result=PrepareCandidate(forward,true,prepared,true))return result;
            if(!prepared)return MMS_E_NOT_READY;
            out=std::move(prepared);remainingBytes=remaining;return MMS_OK;
        });
    }
    MmsResult PrepareCandidate(bool forward, bool signedPreparation, std::unique_ptr<PreparedMorphKeyDeletion>& out,
        bool budgeted=false) {
        if (!Structure()) return MMS_E_STALE;
        const int playhead = app.CurrentFrame();
        const bool negativeReplay = (registered || (frameLine && publishedOnce)) && !signedPreparation && playhead < 0;
        if (playhead < (signedPreparation || negativeReplay ? frame_limits::minimum : 0) ||
            playhead > frame_limits::maximum) return MMS_E_ARGUMENT;
        return Boundary([&]() -> MmsResult {
            auto candidate = std::make_unique<Candidate>(shared_from_this(), forward);
            candidate->publishWeights = candidate->frame >= 0 || negativeReplay;
            if (negativeReplay && (!registered || registered->data)) {
                candidate->signedMorphs.emplace(app);
                if (!candidate->signedMorphs->IsCurrent()) return MMS_E_BUSY;
            }
            Owners owners; candidate->dependencies = Chains(*mdl::Mdl(model), owners,budgeted);
            if(moving)for(std::size_t i=0;i<candidate->capacity;++i)
                if(!owners.count(unsigned(i))&&(candidate->pool[i].frame||candidate->pool[i].allocated))return MMS_E_STALE;
            if(author&&!author->IsCurrent())return MMS_E_STALE;
            candidate->current.reserve(patches.size());
            for (const auto& patch : patches) {
                const auto live = candidate->pool[patch.slot];
                if (!SameKey(live, forward ? patch.before : patch.after, registered && !publishedOnce)) return MMS_E_STALE;
                candidate->current.push_back(live);
            }
            if (registered) {
                if (!registered->ValidTarget(patches,owners,count,candidate->capacity,forward,
                        [&](unsigned slot){ return *candidate->Target(slot); })) return MMS_E_STALE;
                if (!registered->data) {
                    candidate->publishWeights = false;
                    if (!candidate->IsCurrent()) return MMS_E_STALE;
                    out = std::move(candidate);
                    return MMS_OK;
                }
                const auto& m = *mdl::Mdl(model);
                candidate->cursors = m.morphKeyCursors;
                candidate->active = m.morphTrackActive;
                if (candidate->cursors && candidate->active) candidate->targets.reserve(rules.size());
            }
            std::string error;
            if (!morph_curve::CaptureLayers(model, candidate->layers, error)) return MMS_E_ARGUMENT;
            morph_curve::NativeKeyView view;
            view.context = candidate.get(); view.capacity = candidate->capacity;
            view.key = [](const void* context, std::uint32_t slot) noexcept {
                return static_cast<const Candidate*>(context)->Target(slot);
            };
            if(author)candidate->author=author->Prepare(view,forward);
            const auto sample=[&](unsigned morph,int frame,float& value) {
                return candidate->author?candidate->author->Sample(int(morph),frame,value):
                    morph_curve::SampleLayersTarget(candidate->layers,view,int(morph),frame,value,error);
            };
            const morph_curve::NativeKeyView currentView{candidate->pool, [](const void* context, std::uint32_t index) noexcept {
                return static_cast<const mdl::MorphKey*>(context) + index;
            }, candidate->capacity};
            const int sampleFrame = negativeReplay ? 0 : candidate->frame;
            candidate->beforeValues.reserve(rules.size()); candidate->afterValues.reserve(rules.size());
            if (signedPreparation) candidate->zeroTargets.reserve(rules.size());
            for (const auto& rule : rules) {
                const float before = morphs[rule.morph].value;
                if (registered && !std::isfinite(before)) return MMS_E_ARGUMENT;
                if (candidate->cursors && candidate->active) {
                    auto cursor = rule.morph;
                    while (candidate->Target(cursor)->frame < uint32_t(sampleFrame) && candidate->Target(cursor)->next)
                        cursor = candidate->Target(cursor)->next;
                    candidate->targets.push_back({candidate->cursors[rule.morph],cursor,candidate->active[rule.morph],
                        uint8_t(candidate->Target(cursor)->frame >= uint32_t(sampleFrame))});
                }
                candidate->beforeValues.push_back(before);
                if (signedPreparation) {
                    float zero = 0;
                    if (!sample(rule.morph, 0, zero))
                        return MMS_E_ARGUMENT;
                    candidate->zeroTargets.push_back({rule.morph, zero});
                }
                if (!candidate->publishWeights) continue;
                // The pose participant owns both directions of an explicit
                // local edit. Keep cursor updates, but never resample over it.
                if (rule.explicitWeight) {
                    candidate->afterValues.push_back(before);
                    continue;
                }
                float value = 0;
                if (!sample(rule.morph, sampleFrame, value))
                    return MMS_E_ARGUMENT;
                if (frameLine || preserveEditedValues) {
                    float evaluated = 0;
                    if (!morph_curve::SampleLayersTarget(candidate->layers, currentView, int(rule.morph), sampleFrame, evaluated, error))
                        return MMS_E_ARGUMENT;
                    if (const auto& signedMorphs = candidate->signedMorphs) {
                        const float targetZero = value;
                        value = before;
                        if (!SameFloat(evaluated, targetZero)) {
                            float registered = 0;
                            if (!signedMorphs->Sample(model, rule.morph, candidate->frame, evaluated, registered)) return MMS_E_ARGUMENT;
                            if (SameFloat(registered, before) &&
                                !signedMorphs->Sample(model, rule.morph, candidate->frame, targetZero, value)) return MMS_E_ARGUMENT;
                        }
                    } else if (!SameFloat(evaluated, before)) value = before;
                }
                candidate->afterValues.push_back(value);
            }
            if (!candidate->IsCurrent()) return MMS_E_STALE;
            out = std::move(candidate); return MMS_OK;
        });
    }
    std::uint64_t RetainedBytes() const noexcept override {
        std::uint64_t bytes = sizeof(*this) + 4 * sizeof(void*);
        AddBytes(bytes, patches.capacity(), sizeof(Patch)); AddBytes(bytes, rules.capacity(), sizeof(Rule));
        if (registered) {
            AddBytes(bytes,1,sizeof(RegisteredMorphEdit));
            AddBytes(bytes,registered->members.capacity(),sizeof(RegisteredMorphEdit::Member));
        }
        AddBytes(bytes,moveMarks.capacity(),sizeof(unsigned char));if(author)AddBytes(bytes,1,author->RetainedBytes());return bytes;
    }
};
struct RegistrationPatch { Patch key; bool data = false; };
struct RegistrationFlag { unsigned slot; unsigned char before; };
struct RegistrationTarget { Rule rule; float value; };
struct MorphRegistration final : HistoryChange, std::enable_shared_from_this<MorphRegistration> {
    MMDApp& app;
    unsigned modelSlot;
    unsigned char* model;
    std::shared_ptr<RetainedSceneObject> lifetime;
    mdl::MorphRecord* morphs;
    unsigned count;
    unsigned char physicsMode;
    std::vector<RegistrationTarget> targets;
    std::shared_ptr<negative_frames::SelectedDeletion> negative;
    std::uint64_t identity, boneIdentity, displayIdentity;
    std::size_t capacity, boneCapacity, displayCapacity;
    std::vector<RegistrationPatch> patches;
    std::vector<RegistrationFlag> boneFlags, displayFlags;
    bool commitImmediately = false;
    std::uint32_t maxBefore, maxAfter, lastBefore, lastAfter;
    int search, playheadBefore;
    bool published = false;
    MorphRegistration(MMDApp& a, unsigned slot)
        : app(a), modelSlot(slot), model(a.ModelSlot(slot)),
          lifetime(RetainSceneObject(a, MMS_OBJECT_MODEL, slot)), morphs(mdl::Mdl(model)->morphs),
          count(mdl::Mdl(model)->morphCount), physicsMode(mdl::Mdl(model)->physicsMode),
          identity(mdl::MorphKeyPoolIdentity(mdl::Mdl(model)->morphKeys)),
          boneIdentity(mdl::BoneKeyPoolIdentity(mdl::Mdl(model)->boneKeys)),
          displayIdentity(mdl::KeyPoolIdentity(mdl::Mdl(model)->displayKeys)),
          capacity(mdl::MorphKeyCapacity(mdl::Mdl(model)->morphKeys)),
          boneCapacity(mdl::BoneKeyCapacity(mdl::Mdl(model)->boneKeys)),
          displayCapacity(mdl::KeyPoolCapacity(mdl::Mdl(model)->displayKeys)),
          maxBefore(mdl::Mdl(model)->maxFrame), maxAfter(maxBefore),
          lastBefore(a.state.lastRegisteredFrame), lastAfter(lastBefore),
          search(mdl::Mdl(model)->searchCursor), playheadBefore(a.CurrentFrame()) {}
    bool ValuesCurrent() const noexcept {
        return std::all_of(targets.begin(), targets.end(), [&](const RegistrationTarget& target) {
            return SameFloat(morphs[target.rule.morph].value, target.value);
        });
    }
    bool Structure() const noexcept {
        if (!lifetime->Present() || app.ModelSlot(modelSlot) != model || !SceneObjectPresent(model, lifetime->Id())) return false;
        const auto& m = *mdl::Mdl(model);
        return m.morphs == morphs && m.morphCount == count && m.physicsMode == physicsMode &&
            mdl::MorphKeyPoolIdentity(m.morphKeys) == identity && mdl::MorphKeyCapacity(m.morphKeys) >= capacity &&
            (boneIdentity ? mdl::BoneKeyPoolIdentity(m.boneKeys) == boneIdentity && mdl::BoneKeyCapacity(m.boneKeys) >= boneCapacity : !m.boneKeys) &&
            (displayIdentity ? mdl::KeyPoolIdentity(m.displayKeys) == displayIdentity && mdl::KeyPoolCapacity(m.displayKeys) >= displayCapacity : !m.displayKeys) &&
            std::all_of(targets.begin(), targets.end(), [&](const RegistrationTarget& target) {
                const auto& rule = target.rule;
                const auto& morph = morphs[rule.morph];
                return morph.panel == rule.panel && morph.type == rule.type &&
                    !std::memcmp(morph.name, rule.name.data(), rule.name.size());
            });
    }
    bool InitialMarksCurrent() const noexcept {
        const auto& m = *mdl::Mdl(model);
        if (mdl::MorphKeyCapacity(m.morphKeys) != capacity || mdl::BoneKeyCapacity(m.boneKeys) != boneCapacity ||
            mdl::KeyPoolCapacity(m.displayKeys) != displayCapacity) return false;
        std::size_t markedMorphs = 0;
        for (const auto& patch : patches) {
            const auto mark = patch.key.before.allocated;
            if (!mark) continue;
            if (m.morphKeys[patch.key.slot].allocated != mark) return false;
            ++markedMorphs;
        }
        for (const auto& flag : boneFlags)
            if (m.boneKeys[flag.slot].allocated != flag.before) return false;
        for (const auto& flag : displayFlags)
            if (m.displayKeys[flag.slot].allocated != flag.before) return false;
        // The sparse entries account for every original nonzero mark. Count
        // the live marks as well to catch a selection in any other slot.
        const auto countMarks = [](const auto* keys, std::size_t length) {
            std::size_t result = 0;
            for (std::size_t i = 0; i < length; ++i) result += keys[i].allocated != 0;
            return result;
        };
        return countMarks(m.morphKeys, capacity) == markedMorphs &&
            countMarks(m.boneKeys, boneCapacity) == boneFlags.size() &&
            countMarks(m.displayKeys, displayCapacity) == displayFlags.size();
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<MorphRegistration> source;
        bool forward, first, consumed = false;
        int frame;
        mdl::MorphKey* pool;
        mdl::BoneKey* bones;
        mdl::DisplayKey* displays;
        std::size_t capacity, boneCapacity, displayCapacity;
        std::vector<mdl::MorphKey> current;
        std::vector<Dependency> dependencies;
        std::vector<unsigned char> morphMarks, boneMarks, displayMarks;
        morph_curve::AuthoredLayers layers;
        std::unique_ptr<mdl::MorphKeyPoolGrowth> growth;
        std::unique_ptr<PreparedHistoryChange> negative;
        std::optional<negative_frames::MorphReplaySource> signedMorphs;
        struct Weight { float before, after; };
        std::vector<Weight> weights;
        Candidate(std::shared_ptr<MorphRegistration> s, bool f)
            : source(std::move(s)), forward(f), first(!source->published), frame(source->app.CurrentFrame()),
              pool(mdl::Mdl(source->model)->morphKeys), bones(mdl::Mdl(source->model)->boneKeys),
              displays(mdl::Mdl(source->model)->displayKeys), capacity(mdl::MorphKeyCapacity(pool)),
              boneCapacity(mdl::BoneKeyCapacity(bones)), displayCapacity(mdl::KeyPoolCapacity(displays)) {
            weights.reserve(source->targets.size());
            for (const auto& target : source->targets) {
                const auto value = source->morphs[target.rule.morph].value;
                weights.push_back({value, value});
            }
        }
        const mdl::MorphKey* Target(unsigned slot) const noexcept {
            const auto& patches = source->patches;
            const auto found = std::lower_bound(patches.begin(), patches.end(), slot,
                [](const RegistrationPatch& patch, unsigned index) { return patch.key.slot < index; });
            if (found != patches.end() && found->key.slot == slot && found->data)
                return forward ? &found->key.after : &found->key.before;
            return slot < capacity ? &pool[slot] : nullptr;
        }
        bool IsCurrent() const noexcept override { return MatchesInputs(true); }
        bool MatchesInputs(bool checkInitialMarks) const noexcept {
            if (consumed || !source->Structure() || first == source->published || !growth || !growth->IsCurrent() ||
                source->app.CurrentFrame() != frame || (negative && !negative->IsCurrent()) ||
                (signedMorphs && !signedMorphs->IsCurrent())) return false;
            for (size_t i = 0; i < weights.size(); ++i)
                if (!SameFloat(weights[i].before, source->morphs[source->targets[i].rule.morph].value)) return false;
            const auto& m = *mdl::Mdl(source->model);
            if (m.morphKeys != pool || m.boneKeys != bones || m.displayKeys != displays ||
                mdl::MorphKeyCapacity(pool) != capacity || mdl::BoneKeyCapacity(bones) != boneCapacity ||
                mdl::KeyPoolCapacity(displays) != displayCapacity || m.searchCursor != source->search ||
                m.maxFrame != (forward ? source->maxBefore : source->maxAfter) ||
                source->app.state.lastRegisteredFrame != (forward ? source->lastBefore : source->lastAfter)) return false;
            for (std::size_t i = 0; i < source->patches.size(); ++i) {
                const auto slot = source->patches[i].key.slot;
                const auto live = slot < capacity ? pool[slot] : mdl::MorphKey{};
                if (!SameKey(current[i], live, true)) return false;
            }
            for (const auto& dependency : dependencies)
                if (!SameKey(dependency.key, pool[dependency.slot], true)) return false;
            if (first && checkInitialMarks && !source->InitialMarksCurrent()) return false;
            for (std::size_t i = 0; i < morphMarks.size(); ++i) if (pool[i].allocated != morphMarks[i]) return false;
            for (std::size_t i = 0; i < boneMarks.size(); ++i) if (bones[i].allocated != boneMarks[i]) return false;
            for (std::size_t i = 0; i < displayMarks.size(); ++i) if (displays[i].allocated != displayMarks[i]) return false;
            return morph_curve::LayersUnchanged(source->model, layers);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            PublishValidated();
        }
        void PublishValidated() noexcept override {
            if (!growth->Publish()) std::terminate();
            auto& m = *mdl::Mdl(source->model);
            // Match display registration's complete selection snapshot over
            // the pools captured by this record. Sparse flags retain nonzero
            // values, but newly selected originally-zero slots must also clear.
            // Later unrelated growth tails remain outside this record; its own
            // newly inserted slot is restored by the data patch below.
            if (!first) {
                for (std::size_t i = 0; i < source->capacity; ++i) m.morphKeys[i].allocated = 0;
                for (std::size_t i = 0; i < source->boneCapacity; ++i) bones[i].allocated = 0;
                for (std::size_t i = 0; i < source->displayCapacity; ++i) displays[i].allocated = 0;
            }
            for (const auto& patch : source->patches) {
                const auto& target = forward ? patch.key.after : patch.key.before;
                if (patch.data) m.morphKeys[patch.key.slot] = target;
                else m.morphKeys[patch.key.slot].allocated = target.allocated;
            }
            for (const auto& flag : source->boneFlags) bones[flag.slot].allocated = forward ? 0 : flag.before;
            for (const auto& flag : source->displayFlags) displays[flag.slot].allocated = forward ? 0 : flag.before;
            m.maxFrame = forward ? source->maxAfter : source->maxBefore;
            source->app.state.lastRegisteredFrame = forward ? source->lastAfter : source->lastBefore;
            // The current-value registrar never seeks. Subsequent history
            // traversal evaluates only its own channel at the current frame.
            if (negative) negative->Publish();
            else if (!first) for (size_t i = 0; i < weights.size(); ++i)
                source->morphs[source->targets[i].rule.morph].value = weights[i].after;
            source->published = true; consumed = true;
            if (!growth->Accept()) std::terminate();
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset();
        if (!Structure()) return MMS_E_STALE;
        if (!published && (!forward || app.CurrentFrame() != playheadBefore || !ValuesCurrent()))
            return MMS_E_STALE;
        if (app.CurrentFrame() < frame_limits::minimum || app.CurrentFrame() > frame_limits::maximum) return MMS_E_ARGUMENT;
        return Boundary([&]() -> MmsResult {
            auto& m = *mdl::Mdl(model);
            if (m.maxFrame != (forward ? maxBefore : maxAfter) || m.searchCursor != search ||
                app.state.lastRegisteredFrame != (forward ? lastBefore : lastAfter)) return MMS_E_STALE;
            auto candidate = std::make_unique<Candidate>(shared_from_this(), forward);
            Owners owners; candidate->dependencies = Chains(m, owners);
            std::uint64_t needed = count;
            for (const auto& patch : patches) {
                const auto live = patch.key.slot < candidate->capacity ? m.morphKeys[patch.key.slot] : mdl::MorphKey{};
                if (patch.data && !SameKey(live, forward ? patch.key.before : patch.key.after, false)) return MMS_E_STALE;
                candidate->current.push_back(live); needed = (std::max)(needed, std::uint64_t(patch.key.slot) + 1);
            }
            if (!candidate->first) {
                candidate->morphMarks.reserve(candidate->capacity);
                candidate->boneMarks.reserve(candidate->boneCapacity);
                candidate->displayMarks.reserve(candidate->displayCapacity);
                for (std::size_t i = 0; i < candidate->capacity; ++i) candidate->morphMarks.push_back(m.morphKeys[i].allocated);
                for (std::size_t i = 0; i < candidate->boneCapacity; ++i) candidate->boneMarks.push_back(m.boneKeys[i].allocated);
                for (std::size_t i = 0; i < candidate->displayCapacity; ++i) candidate->displayMarks.push_back(m.displayKeys[i].allocated);
            }
            if (!mdl::MorphKeyPoolGrowth::Prepare(m, needed, candidate->growth)) return MMS_E_MEMORY;
            std::string error;
            if (!morph_curve::CaptureLayers(model, candidate->layers, error)) return MMS_E_ARGUMENT;
            morph_curve::NativeKeyView view;
            view.context = candidate.get(); view.capacity = candidate->growth->CandidateCapacity();
            view.key = [](const void* context, std::uint32_t slot) noexcept {
                return static_cast<const Candidate*>(context)->Target(slot);
            };
            if (negative) {
                const auto* history = BoundNativePoseHistory(&app);
                if (!history) history = NativeHistory(&app);
                if (!history) return MMS_E_NOT_READY;
                const auto retained = RetainedBytes();
                if (retained >= history->MaxBytes()) return MMS_E_MEMORY;
                auto remaining = history->MaxBytes() - retained;
                if (auto result = negative->PrepareSigned(forward, candidate->first, {}, remaining, candidate->negative)) return result;
            } else if (!candidate->first && candidate->frame < 0) {
                candidate->signedMorphs.emplace(app);
                if (!candidate->signedMorphs->IsCurrent()) return MMS_E_BUSY;
                const morph_curve::NativeKeyView live{candidate->pool, [](const void* context, std::uint32_t slot) noexcept {
                    return static_cast<const mdl::MorphKey*>(context) + slot;
                }, candidate->capacity};
                for (size_t i = 0; i < targets.size(); ++i) {
                    const auto morph = targets[i].rule.morph;
                    float oldZero = 0, newZero = 0;
                    if (!morph_curve::SampleLayersTarget(candidate->layers, live, int(morph), 0, oldZero, error) ||
                        !morph_curve::SampleLayersTarget(candidate->layers, view, int(morph), 0, newZero, error)) return MMS_E_ARGUMENT;
                    if (SameFloat(oldZero, newZero)) continue;
                    float registered = 0;
                    const auto& signedMorphs = *candidate->signedMorphs;
                    if (!signedMorphs.Sample(model, morph, candidate->frame, oldZero, registered)) return MMS_E_ARGUMENT;
                    // A draft is measured against the currently registered pose,
                    // including its negative track and the live zero baseline.
                    if (!SameFloat(candidate->weights[i].before, registered)) continue;
                    if (!signedMorphs.Sample(model, morph, candidate->frame, newZero, candidate->weights[i].after)) return MMS_E_ARGUMENT;
                }
            } else if (!candidate->first) {
                for (size_t i = 0; i < targets.size(); ++i)
                    if (!morph_curve::SampleLayersTarget(candidate->layers, view, int(targets[i].rule.morph),
                        candidate->frame, candidate->weights[i].after, error)) return MMS_E_ARGUMENT;
            }
            // The ordinary button prepares and commits in one message handler.
            // CommitNative checks all selection marks before writing. A caller
            // keeping a plan for later also checks the marks during preparation.
            if (!candidate->MatchesInputs(!commitImmediately)) return MMS_E_STALE;
            out = std::move(candidate); return MMS_OK;
        });
    }
    std::uint64_t RetainedBytes() const noexcept override {
        std::uint64_t bytes = sizeof(*this) + 4 * sizeof(void*);
        AddBytes(bytes, targets.capacity(), sizeof(RegistrationTarget));
        AddBytes(bytes, patches.capacity(), sizeof(RegistrationPatch));
        AddBytes(bytes, boneFlags.capacity(), sizeof(RegistrationFlag));
        AddBytes(bytes, displayFlags.capacity(), sizeof(RegistrationFlag));
        if (negative) AddBytes(bytes, 1, negative->RetainedBytes());
        return bytes;
    }
};
struct MorphPaste final : HistoryChange, std::enable_shared_from_this<MorphPaste> {
    MMDApp& app;
    unsigned modelSlot, morph;
    unsigned char* model;
    std::shared_ptr<RetainedSceneObject> lifetime;
    mdl::MorphRecord* morphs;
    unsigned count;
    unsigned char physicsMode;
    Rule rule;
    std::vector<Rule> pasteRules;
    std::vector<unsigned> pasteNameTargets;
    std::unique_ptr<morph_curve::AuthoredImport> importedCurves;
    std::uint64_t identity, boneIdentity, displayIdentity;
    std::size_t capacity, boneCapacity, displayCapacity;
    std::vector<RegistrationPatch> patches;
    std::vector<RegistrationFlag> boneFlags, displayFlags;
    std::uint32_t maxBefore, maxAfter, lastBefore, lastAfter;
    int search, searchAfter, playheadBefore;
    float value;
    bool published = false;
    bool aggregate = false;
    bool clearPeerMarks = true;
    bool signedInput = false;
    SharedHistory* motionHistory = nullptr;
    std::optional<legacy_undo::Receipt> ordinaryMotionCursor;
    std::shared_ptr<negative_frames::SelectedDeletion> negative;
    std::uint64_t generation = 1;
    MorphPaste(MMDApp& a, unsigned slot, unsigned index, int frame)
        : app(a), modelSlot(slot), morph(index), model(a.ModelSlot(slot)),
          lifetime(RetainSceneObject(a, MMS_OBJECT_MODEL, slot)), morphs(mdl::Mdl(model)->morphs),
          count(mdl::Mdl(model)->morphCount), physicsMode(mdl::Mdl(model)->physicsMode),
          rule{index, {}, morphs[index].panel, morphs[index].type},
          identity(mdl::MorphKeyPoolIdentity(mdl::Mdl(model)->morphKeys)),
          boneIdentity(mdl::BoneKeyPoolIdentity(mdl::Mdl(model)->boneKeys)),
          displayIdentity(mdl::KeyPoolIdentity(mdl::Mdl(model)->displayKeys)),
          capacity(mdl::MorphKeyCapacity(mdl::Mdl(model)->morphKeys)),
          boneCapacity(mdl::BoneKeyCapacity(mdl::Mdl(model)->boneKeys)),
          displayCapacity(mdl::KeyPoolCapacity(mdl::Mdl(model)->displayKeys)),
          maxBefore(mdl::Mdl(model)->maxFrame), maxAfter(maxBefore),
          lastBefore(a.state.lastRegisteredFrame), lastAfter(lastBefore),
          search(mdl::Mdl(model)->searchCursor), searchAfter(search), playheadBefore(a.CurrentFrame()), value(morphs[index].value) {
        (void)frame;
        std::memcpy(rule.name.data(), morphs[index].name, rule.name.size());
    }
    bool MatchesCurrentTimeline() const noexcept override { return MatchesOrdinaryMotion(); }
    bool MatchesOrdinaryMotion() const noexcept {
        return !ordinaryMotionCursor || (!app.CameraMode() && app.SelectedModelSlot() == modelSlot &&
            app.ModelSlot(modelSlot) == model && legacy_undo::Matches(*mdl::Mdl(model), *ordinaryMotionCursor));
    }
    bool Structure() const noexcept {
        if (!lifetime->Present() || app.ModelSlot(modelSlot) != model || !SceneObjectPresent(model, lifetime->Id())) return false;
        const auto& current=*mdl::Mdl(model);
        if (current.morphs!=morphs || current.morphCount!=count) return false;
        // Resolve by name only for initial publication. History traversal owns
        // the resolved indices and never consults a later clipboard.
        if (!published) for (auto target : pasteNameTargets) {
            unsigned matches = 0;
            for (unsigned index = 0; index < count; ++index)
                if (!std::strncmp(morphs[target].name, morphs[index].name, sizeof morphs[index].name)) ++matches;
            if (matches != 1) return false;
        }
        for (const auto& item : pasteRules) {
            const auto& actual=morphs[item.morph];
            if (actual.panel!=item.panel || actual.type!=item.type || std::memcmp(actual.name,item.name.data(),item.name.size())) return false;
        }
        const auto& m = *mdl::Mdl(model);
        return m.morphs == morphs && m.morphCount == count && m.physicsMode == physicsMode &&
            mdl::MorphKeyPoolIdentity(m.morphKeys) == identity && mdl::MorphKeyCapacity(m.morphKeys) >= capacity &&
            (aggregate || ((boneIdentity ? mdl::BoneKeyPoolIdentity(m.boneKeys) == boneIdentity && mdl::BoneKeyCapacity(m.boneKeys) >= boneCapacity : !m.boneKeys) &&
            (displayIdentity ? mdl::KeyPoolIdentity(m.displayKeys) == displayIdentity && mdl::KeyPoolCapacity(m.displayKeys) >= displayCapacity : !m.displayKeys))) &&
            morphs[morph].panel == rule.panel && morphs[morph].type == rule.type &&
            !std::memcmp(morphs[morph].name, rule.name.data(), rule.name.size());
    }
    bool InitialMarksCurrent() const noexcept {
        const auto& m = *mdl::Mdl(model);
        if (mdl::MorphKeyCapacity(m.morphKeys) < capacity || mdl::BoneKeyCapacity(m.boneKeys) < boneCapacity ||
            mdl::KeyPoolCapacity(m.displayKeys) < displayCapacity) return false;
        std::size_t patch = 0, bone = 0, display = 0;
        for (std::size_t slot = 0; slot < capacity; ++slot) {
            while (patch < patches.size() && patches[patch].key.slot < slot) ++patch;
            const auto mark = patch < patches.size() && patches[patch].key.slot == slot ? patches[patch].key.before.allocated : 0;
            if (m.morphKeys[slot].allocated != mark) return false;
        }
        if (!clearPeerMarks) return true;
        for (std::size_t slot = 0; slot < boneCapacity; ++slot) {
            const auto mark = bone < boneFlags.size() && boneFlags[bone].slot == slot ? boneFlags[bone++].before : 0;
            if (m.boneKeys[slot].allocated != mark) return false;
        }
        for (std::size_t slot = 0; slot < displayCapacity; ++slot) {
            const auto mark = display < displayFlags.size() && displayFlags[display].slot == slot ? displayFlags[display++].before : 0;
            if (m.displayKeys[slot].allocated != mark) return false;
        }
        return true;
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<MorphPaste> source;
        bool forward, first, consumed = false;
        std::uint64_t generation;
        int frame;
        mdl::MorphKey* pool;
        mdl::BoneKey* bones;
        mdl::DisplayKey* displays;
        std::size_t capacity, boneCapacity, displayCapacity;
        std::vector<mdl::MorphKey> current;
        std::vector<Dependency> dependencies;
        std::vector<unsigned char> morphMarks, boneMarks, displayMarks;
        morph_curve::AuthoredLayers layers;
        std::unique_ptr<morph_curve::AuthoredImport::Target> importedLayers;
        std::unique_ptr<mdl::MorphKeyPoolGrowth> growth;
        std::unique_ptr<PreparedHistoryChange> negative;
        std::optional<negative_frames::MorphReplaySource> signedMorphs;
        float beforeValue, afterValue;
        std::vector<float> beforeValues, afterValues;
        std::vector<std::pair<uint32_t, unsigned char>> morphCursors;
        Candidate(std::shared_ptr<MorphPaste> s, bool f)
            : source(std::move(s)), forward(f), first(!source->published), generation(source->generation), frame(source->app.CurrentFrame()),
              pool(mdl::Mdl(source->model)->morphKeys), bones(mdl::Mdl(source->model)->boneKeys),
              displays(mdl::Mdl(source->model)->displayKeys), capacity(mdl::MorphKeyCapacity(pool)),
              boneCapacity(mdl::BoneKeyCapacity(bones)), displayCapacity(mdl::KeyPoolCapacity(displays)),
              beforeValue(source->morphs[source->morph].value), afterValue(beforeValue) {
            for (const auto& item : source->pasteRules) beforeValues.push_back(source->morphs[item.morph].value);
            afterValues=beforeValues;
        }
        const mdl::MorphKey* Target(unsigned slot) const noexcept {
            const auto& patches = source->patches;
            const auto found = std::lower_bound(patches.begin(), patches.end(), slot,
                [](const RegistrationPatch& patch, unsigned index) { return patch.key.slot < index; });
            if (found != patches.end() && found->key.slot == slot && found->data)
                return forward ? &found->key.after : &found->key.before;
            return slot < capacity ? &pool[slot] : nullptr;
        }
        bool IsCurrent() const noexcept override {
            if (consumed || source->generation != generation || !source->MatchesOrdinaryMotion() ||
                !source->Structure() || first == source->published || !growth || !growth->IsCurrent() ||
                source->app.CurrentFrame() != frame || !SameFloat(beforeValue, source->morphs[source->morph].value) ||
                (negative && !negative->IsCurrent()) || (signedMorphs && !signedMorphs->IsCurrent())) return false;
            for (std::size_t i=0;i<source->pasteRules.size();++i)
                if (!SameFloat(beforeValues[i],source->morphs[source->pasteRules[i].morph].value)) return false;
            const auto& m = *mdl::Mdl(source->model);
            if (m.morphKeys != pool || mdl::MorphKeyCapacity(pool) != capacity) return false;
            if (!source->aggregate && (m.boneKeys != bones || m.displayKeys != displays || mdl::BoneKeyCapacity(bones) != boneCapacity ||
                mdl::KeyPoolCapacity(displays) != displayCapacity || m.searchCursor != (forward ? source->search : source->searchAfter) ||
                m.maxFrame != (forward ? source->maxBefore : source->maxAfter) ||
                source->app.state.lastRegisteredFrame != (forward ? source->lastBefore : source->lastAfter))) return false;
            for (std::size_t i = 0; i < source->patches.size(); ++i) {
                const auto slot = source->patches[i].key.slot;
                const auto live = slot < capacity ? pool[slot] : mdl::MorphKey{};
                if (!SameKey(current[i], live, true)) return false;
            }
            for (const auto& dependency : dependencies)
                if (!SameKey(dependency.key, pool[dependency.slot], true)) return false;
            for (std::size_t i = 0; i < morphMarks.size(); ++i) if (pool[i].allocated != morphMarks[i]) return false;
            for (std::size_t i = 0; i < boneMarks.size(); ++i) if (bones[i].allocated != boneMarks[i]) return false;
            for (std::size_t i = 0; i < displayMarks.size(); ++i) if (displays[i].allocated != displayMarks[i]) return false;
            return morph_curve::LayersUnchanged(source->model, layers) && (!importedLayers || importedLayers->IsCurrent());
        }
        void Publish() noexcept override {
            // Aggregate validated all participants before bone publication.
            // A bone growth may have replaced other pools or their marks.
            if (source->aggregate ? consumed || source->generation != generation : !IsCurrent()) std::terminate();
            if (!growth->Publish()) std::terminate();
            auto& m = *mdl::Mdl(source->model);
            // Match display registration's complete selection snapshot over
            // the pools captured by this record. Sparse flags retain nonzero
            // values, but newly selected originally-zero slots must also clear.
            // Later unrelated growth tails remain outside this record; its own
            // newly inserted slot is restored by the data patch below.
            if (!source->aggregate && !source->motionHistory) {
                for (std::size_t i = 0; i < source->capacity; ++i) m.morphKeys[i].allocated = 0;
            }
            if (source->clearPeerMarks) {
                for (std::size_t i = 0; i < source->boneCapacity; ++i) bones[i].allocated = 0;
                for (std::size_t i = 0; i < source->displayCapacity; ++i) displays[i].allocated = 0;
            }
            for (const auto& patch : source->patches) {
                const auto& target = forward ? patch.key.after : patch.key.before;
                if (patch.data) {
                    auto& live = m.morphKeys[patch.key.slot];
                    const auto mark = live.allocated;
                    live = target;
                    if (source->motionHistory && patch.key.before.frame == patch.key.after.frame)
                        live.allocated = mark;
                }
                else m.morphKeys[patch.key.slot].allocated = target.allocated;
            }
            if (importedLayers) importedLayers->Publish();
            if (!source->aggregate) {
                for (const auto& flag : source->boneFlags) bones[flag.slot].allocated = forward ? 0 : flag.before;
                for (const auto& flag : source->displayFlags) displays[flag.slot].allocated = forward ? 0 : flag.before;
                m.maxFrame = forward ? source->maxAfter : source->maxBefore;
                source->app.state.lastRegisteredFrame = forward ? source->lastAfter : source->lastBefore;
            }
            // The current-value registrar never seeks. Subsequent history
            // traversal evaluates only its own channel at the current frame.
            for (std::size_t i=0;i<source->pasteRules.size();++i) source->morphs[source->pasteRules[i].morph].value=afterValues[i];
            for (std::size_t i = 0; i < morphCursors.size(); ++i) {
                const auto index = source->pasteRules[i].morph;
                m.morphKeyCursors[index] = morphCursors[i].first;
                m.morphTrackActive[index] = morphCursors[i].second;
            }
            if (negative) negative->Publish();
            if (!source->aggregate) m.searchCursor = forward ? source->searchAfter : source->search;
            source->published = true; ++source->generation; consumed = true;
            if (!growth->Accept()) std::terminate();
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset();
        if (!MatchesOrdinaryMotion()) return MMS_E_CONFLICT;
        if (!Structure() || (importedCurves && !importedCurves->IsCurrent())) return MMS_E_STALE;
        if (generation == UINT64_MAX) return MMS_E_NOT_READY;
        if (!published && (!forward || app.CurrentFrame() != playheadBefore || !SameFloat(value, morphs[morph].value) ||
            (!aggregate && !motionHistory && !InitialMarksCurrent())))
            return MMS_E_STALE;
        if (app.CurrentFrame() < (signedInput ? frame_limits::minimum : 0) || app.CurrentFrame() > frame_limits::maximum)
            return MMS_E_ARGUMENT;
        return Boundary([&]() -> MmsResult {
            auto& m = *mdl::Mdl(model);
            if (!aggregate && (m.maxFrame != (forward ? maxBefore : maxAfter) || m.searchCursor != (forward ? search : searchAfter) ||
                app.state.lastRegisteredFrame != (forward ? lastBefore : lastAfter))) return MMS_E_STALE;
            auto candidate = std::make_unique<Candidate>(shared_from_this(), forward);
            Owners owners; candidate->dependencies = Chains(m, owners);
            std::uint64_t needed = count;
            for (const auto& patch : patches) {
                const auto live = patch.key.slot < candidate->capacity ? m.morphKeys[patch.key.slot] : mdl::MorphKey{};
                if (patch.data && !SameKey(live, forward ? patch.key.before : patch.key.after, false)) return MMS_E_STALE;
                candidate->current.push_back(live); needed = (std::max)(needed, std::uint64_t(patch.key.slot) + 1);
            }
            candidate->morphMarks.reserve(candidate->capacity);
            if (clearPeerMarks) {
                candidate->boneMarks.reserve(candidate->boneCapacity);
                candidate->displayMarks.reserve(candidate->displayCapacity);
            }
            for (std::size_t i = 0; i < candidate->capacity; ++i) candidate->morphMarks.push_back(m.morphKeys[i].allocated);
            if (clearPeerMarks) {
                for (std::size_t i = 0; i < candidate->boneCapacity; ++i) candidate->boneMarks.push_back(m.boneKeys[i].allocated);
                for (std::size_t i = 0; i < candidate->displayCapacity; ++i) candidate->displayMarks.push_back(m.displayKeys[i].allocated);
            }
            if (!mdl::MorphKeyPoolGrowth::Prepare(m, needed, candidate->growth)) return MMS_E_MEMORY;
            std::string error;
            if (!morph_curve::CaptureLayers(model, candidate->layers, error)) return MMS_E_ARGUMENT;
            morph_curve::NativeKeyView view;
            view.context = candidate.get(); view.capacity = candidate->growth->CandidateCapacity();
            view.key = [](const void* context, std::uint32_t slot) noexcept {
                return static_cast<const Candidate*>(context)->Target(slot);
            };
            if (importedCurves) candidate->importedLayers=importedCurves->Prepare(view,forward);
            morph_curve::NativeKeyView currentView;
            currentView.context=candidate->pool;currentView.capacity=candidate->capacity;
            currentView.key=[](const void* context,std::uint32_t index) noexcept {return static_cast<const mdl::MorphKey*>(context)+index;};
            std::vector<MorphDeletionTarget> zeros;
            if (candidate->frame < 0 && !negative) {
                candidate->signedMorphs.emplace(app);
                if (!candidate->signedMorphs->IsCurrent()) return MMS_E_BUSY;
            }
            const auto sampleFrame = (std::max)(candidate->frame, 0);
            for (std::size_t i=0;i<pasteRules.size();++i) {
                float oldValue=0,targetValue=0;
                const auto index=int(pasteRules[i].morph);
                if (motionHistory && m.morphKeyCursors && m.morphTrackActive) {
                    uint32_t cursor = index;
                    while (candidate->Target(cursor)->frame < uint32_t(sampleFrame) && candidate->Target(cursor)->next)
                        cursor = candidate->Target(cursor)->next;
                    candidate->morphCursors.emplace_back(cursor, candidate->Target(cursor)->frame >= uint32_t(sampleFrame));
                }
                if (!morph_curve::SampleLayersTarget(candidate->layers,currentView,index,sampleFrame,oldValue,error)) return MMS_E_ARGUMENT;
                if (candidate->importedLayers ? !candidate->importedLayers->Sample(index,sampleFrame,targetValue) :
                    !morph_curve::SampleLayersTarget(candidate->layers,view,index,sampleFrame,targetValue,error)) return MMS_E_ARGUMENT;
                if (candidate->frame < 0 && negative) {
                    if (!SameFloat(oldValue, targetValue)) zeros.push_back({unsigned(index), targetValue});
                    continue;
                }
                if (candidate->signedMorphs) {
                    if (SameFloat(oldValue, targetValue)) continue;
                    const auto& signedMorphs = *candidate->signedMorphs;
                    if (!signedMorphs.Sample(model, unsigned(index), candidate->frame, oldValue, oldValue) ||
                        !signedMorphs.Sample(model, unsigned(index), candidate->frame, targetValue, targetValue)) return MMS_E_ARGUMENT;
                }
                if (SameFloat(oldValue,candidate->beforeValues[i])) candidate->afterValues[i]=targetValue;
            }
            if (negative) {
                const auto* history = motionHistory ? motionHistory : BoundNativePoseHistory(&app);
                if (!history && signedInput) history = NativeHistory(&app);
                if (!history) return MMS_E_NOT_READY;
                const auto retained = RetainedBytes();
                if (retained >= history->MaxBytes()) return MMS_E_MEMORY;
                auto remaining = history->MaxBytes() - retained;
                const negative_frames::DeletionTargets targets{nullptr, nullptr, modelSlot, &zeros, true};
                if (auto result = negative->PrepareSigned(forward, candidate->first, targets, remaining, candidate->negative)) return result;
            }
            if (!candidate->IsCurrent()) return MMS_E_STALE;
            out = std::move(candidate); return MMS_OK;
        });
    }
    std::uint64_t RetainedBytes() const noexcept override {
        std::uint64_t bytes = sizeof(*this) + 4 * sizeof(void*);
        AddBytes(bytes, patches.capacity(), sizeof(RegistrationPatch));
        AddBytes(bytes, boneFlags.capacity(), sizeof(RegistrationFlag));
        AddBytes(bytes, displayFlags.capacity(), sizeof(RegistrationFlag));
        AddBytes(bytes,pasteRules.capacity(),sizeof(Rule));
        AddBytes(bytes,pasteNameTargets.capacity(),sizeof(unsigned));if(importedCurves)AddBytes(bytes,importedCurves->RetainedBytes(),1);
        if (negative) AddBytes(bytes, 1, negative->RetainedBytes());
        return bytes;
    }
};
}
#include "morph_key_payload.inc"
static MmsResult PlanMorphRegistrationRange(MMDApp& app, unsigned slot, unsigned first, unsigned end,
    int frame, std::shared_ptr<HistoryChange>& out, bool commitImmediately = false) noexcept {
    out.reset();
    if (frame < frame_limits::minimum || frame > frame_limits::maximum) return MMS_E_ARGUMENT;
    if (slot >= kModelSlotCount || !app.ModelSlot(slot) || app.PlaybackActive() || app.FrameStepPlayback() ||
        app.state.recordPlaybackStartPending || app.SceneMutationInProgress()) return MMS_E_NOT_READY;
    return Boundary([&]() -> MmsResult {
        const auto& m = *mdl::Mdl(app.ModelSlot(slot));
        if (!m.morphs || end > m.morphCount) return MMS_E_ARGUMENT;
        if (first >= end) return MMS_OK;
        if ((m.physicsMode != 2 && first == 0) || !mdl::MorphKeyPoolIdentity(m.morphKeys) ||
            (m.boneKeys && !mdl::BoneKeyPoolIdentity(m.boneKeys)) ||
            (m.displayKeys && !mdl::KeyPoolIdentity(m.displayKeys))) return MMS_E_NOT_READY;
        Owners owners;
        Chains(m, owners);
        const auto capacity = mdl::MorphKeyCapacity(m.morphKeys);
        auto change = std::make_shared<MorphRegistration>(app, slot);
        change->commitImmediately = commitImmediately;
        change->targets.reserve(end - first);
        for (unsigned index = first; index < end; ++index) {
            const auto& morph = m.morphs[index];
            if (!std::isfinite(morph.value)) return MMS_E_ARGUMENT;
            RegistrationTarget target{{index, {}, morph.panel, morph.type}, morph.value};
            std::memcpy(target.rule.name.data(), morph.name, target.rule.name.size());
            change->targets.push_back(target);
        }
        std::map<unsigned, RegistrationPatch> planned;
        const auto read = [&](unsigned index) {
            const auto found = planned.find(index);
            return found != planned.end() ? found->second.key.after :
                index < capacity ? m.morphKeys[index] : mdl::MorphKey{};
        };
        const auto write = [&](unsigned index, bool data) -> mdl::MorphKey& {
            auto found = planned.find(index);
            if (found == planned.end()) {
                const auto key = index < capacity ? m.morphKeys[index] : mdl::MorphKey{};
                found = planned.emplace(index, RegistrationPatch{{index, key, key}, data}).first;
            }
            found->second.data |= data;
            return found->second.key.after;
        };
        for (std::size_t index = 0; index < capacity; ++index)
            if (m.morphKeys[index].allocated) write(unsigned(index), false).allocated = 0;
        if (frame < 0) {
            if (auto result = negative_frames::PlanMorphRegistration(app, slot, first, end, frame, change->negative)) return result;
            if (!change->negative) return MMS_OK;
        } else {
            const auto targetFrame = unsigned(frame);
            unsigned free = m.morphCount;
            bool changed = false;
            for (const auto& target : change->targets) {
                unsigned current = target.rule.morph;
                while (m.morphKeys[current].frame < targetFrame && m.morphKeys[current].next)
                    current = m.morphKeys[current].next;
                const auto& existing = m.morphKeys[current];
                if (existing.frame == targetFrame) {
                    const bool updated = !SameFloat(existing.value, target.value);
                    auto& key = write(current, updated);
                    key.value = target.value;
                    key.allocated = 1;
                    changed |= updated;
                    continue;
                }
                while (free < capacity && m.morphKeys[free].frame) ++free;
                if (free >= mdl::kMorphKeyCapacityLimit) return MMS_E_ARGUMENT;
                auto& key = write(free, true);
                if (existing.frame < targetFrame) {
                    write(current, true).next = free;
                    key.previous = current;
                } else {
                    write(existing.previous, true).next = free;
                    key.previous = existing.previous;
                    write(current, true).previous = free;
                    key.next = current;
                }
                key.frame = targetFrame;
                key.value = target.value;
                key.allocated = 1;
                ++free;
                change->maxAfter = (std::max)(change->maxAfter, targetFrame);
                changed = true;
            }
            if (!changed) return MMS_OK;
        }
        const auto targetCapacity = planned.empty() ? capacity :
            (std::max)(capacity, std::size_t(planned.rbegin()->first) + 1);
        Owners targetOwners;
        TrackChains(m.morphCount, targetCapacity, read, targetOwners);
        for (const auto& item : planned)
            if (item.second.key.before.allocated || !SameKey(item.second.key.before, item.second.key.after, true))
                change->patches.push_back(item.second);
        for (std::size_t index = 0; index < change->boneCapacity; ++index)
            if (m.boneKeys[index].allocated) change->boneFlags.push_back({unsigned(index), m.boneKeys[index].allocated});
        for (std::size_t index = 0; index < change->displayCapacity; ++index)
            if (m.displayKeys[index].allocated) change->displayFlags.push_back({unsigned(index), m.displayKeys[index].allocated});
        change->lastAfter = (std::max)(change->lastBefore, change->maxAfter);
        out = std::move(change);
        return MMS_OK;
    });
}
MmsResult PlanMorphRegistration(MMDApp& app, unsigned slot, int morph, int frame,
    std::shared_ptr<HistoryChange>& out, bool commitImmediately) noexcept {
    out.reset();
    if (morph < 0) return MMS_E_ARGUMENT;
    return PlanMorphRegistrationRange(app, slot, unsigned(morph), unsigned(morph) + 1, frame, out, commitImmediately);
}
MmsResult PlanAllMorphRegistration(MMDApp& app, unsigned slot, std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    if (slot >= kModelSlotCount || !app.ModelSlot(slot)) return MMS_E_NOT_READY;
    const auto& model = *mdl::Mdl(app.ModelSlot(slot));
    return PlanMorphRegistrationRange(app, slot, model.physicsMode == 2 ? 0 : 1, model.morphCount, app.CurrentFrame(), out);
}
MmsResult PlanMorphKeyPaste(MMDApp& app,unsigned slot,std::shared_ptr<HistoryChange>& out, ModelPasteFamilyResult* aggregate) noexcept {
    out.reset();if(aggregate)*aggregate={};
    if(slot>=kModelSlotCount||!app.ModelSlot(slot)||app.PlaybackActive()||app.FrameStepPlayback()||
        app.state.recordPlaybackStartPending||app.SceneMutationInProgress())return MMS_E_NOT_READY;
    const auto& counts=app.ClipboardCounts();
    if(!aggregate&&(counts.bones||counts.displays))return MMS_E_NOT_READY;
    ModelPasteSource source;
    if(auto result=CaptureModelPasteSource(app,source,ModelPasteMorphs))return result;
    return PlanMorphKeyPaste(app,slot,source,out,aggregate);
}
static MmsResult PlanMorphPaste(MMDApp& app,unsigned slot,const ModelPasteSource& input,
    std::shared_ptr<HistoryChange>& out,ModelPasteFamilyResult* aggregate,
    const std::vector<RegisteredMorphKey>* negativeRows,
    bool allowNegativePlayhead=false) noexcept {
    out.reset();if(aggregate)*aggregate={};
    if (slot>=kModelSlotCount || !app.ModelSlot(slot) || app.PlaybackActive() || app.FrameStepPlayback() ||
        app.state.recordPlaybackStartPending || app.SceneMutationInProgress()) return MMS_E_NOT_READY;
    const bool allowNeg = negativeRows != nullptr || allowNegativePlayhead;
    if (app.CurrentFrame() < (allowNeg ? frame_limits::minimum : 0) || app.CurrentFrame()>frame_limits::maximum) return MMS_E_ARGUMENT;
    if(auto result=ValidateModelPasteSource(input,ModelPasteMorphs))return result;
    if(!aggregate&&(!input.bones.empty()||!input.displays.empty()))return MMS_E_NOT_READY;
    if(input.morphs.empty() && (!negativeRows || negativeRows->empty()))return MMS_OK;
    return Boundary([&]() -> MmsResult {
        const auto& model=*mdl::Mdl(app.ModelSlot(slot));
        if (!model.morphCount) {
            for(const auto& record:input.morphs)if(record.targetResolved&&record.targetIndex>=0)return MMS_E_ARGUMENT;
            return MMS_OK;
        }
        if (!mdl::MorphKeyPoolIdentity(model.morphKeys) || (model.boneKeys&&!mdl::BoneKeyPoolIdentity(model.boneKeys)) ||
            (model.displayKeys&&!mdl::KeyPoolIdentity(model.displayKeys))) return MMS_E_NOT_READY;
        Owners owners;Chains(model,owners);
        std::set<unsigned> nameTargets;
        std::unordered_map<std::string_view, int> morphNameMap;
        morphNameMap.reserve(model.morphCount);
        for (unsigned morph = 0; morph < model.morphCount; ++morph) {
            const auto len = strnlen_s(model.morphs[morph].name, sizeof(model.morphs[morph].name));
            auto [it, inserted] = morphNameMap.emplace(std::string_view(model.morphs[morph].name, len), int(morph));
            if (!inserted) it->second = -2;
        }
        struct Copy {unsigned morph,frame;float value;};std::vector<Copy> copies;
        copies.reserve(input.morphs.size());
        for (const auto& record:input.morphs) {
            const auto& rec=record.key;unsigned frame;
            if (!frame_limits::Add(int(input.frameOffset),rec.frame,frame) || !std::isfinite(rec.value)) return MMS_E_ARGUMENT;
            if(record.targetResolved) {
                if(record.targetIndex>=int(model.morphCount))return MMS_E_ARGUMENT;
                if(record.targetIndex>=0)copies.push_back({unsigned(record.targetIndex),frame,rec.value});
                continue;
            }
            const auto recLen = strnlen_s(rec.name, sizeof(rec.name));
            const auto it = morphNameMap.find(std::string_view(rec.name, recLen));
            const int target = it == morphNameMap.end() ? -1 : it->second;
            if(target==-2)return MMS_E_ARGUMENT;
            if(target>=0){copies.push_back({unsigned(target),frame,rec.value});nameTargets.insert(unsigned(target));}
        }
        if (copies.empty() && (!negativeRows || negativeRows->empty())) return MMS_OK;
        const auto primary = copies.empty() ? negativeRows->front().morph : copies.front().morph;
        auto change=std::make_shared<MorphPaste>(app,slot,primary,app.CurrentFrame());change->aggregate=aggregate!=nullptr;
        change->clearPeerMarks = !aggregate && !input.forceDestination;
        change->signedInput = allowNeg;
        change->pasteNameTargets.assign(nameTargets.begin(),nameTargets.end());
        const auto capacity=mdl::MorphKeyCapacity(model.morphKeys);auto targetCapacity=capacity;
        std::map<unsigned,RegistrationPatch> planned;
        const auto read=[&](unsigned index) -> mdl::MorphKey {
            const auto found=planned.find(index);
            return found!=planned.end()?found->second.key.after:index<capacity?model.morphKeys[index]:mdl::MorphKey{};
        };
        const auto write=[&](unsigned index,bool data) -> mdl::MorphKey& {
            const auto key=index<capacity?model.morphKeys[index]:mdl::MorphKey{};
            auto& patch=planned.emplace(index,RegistrationPatch{{index,key,key},data}).first->second;
            patch.data|=data;return patch.key.after;
        };
        if(!aggregate)for (std::size_t i=0;i<capacity;++i) if(model.morphKeys[i].allocated) write(unsigned(i),false).allocated=0;
        unsigned cursor=model.morphCount;while(cursor<targetCapacity&&read(cursor).frame)++cursor;
        std::vector<unsigned> morphCursors(model.morphCount);
        for (unsigned m = 0; m < model.morphCount; ++m) morphCursors[m] = m;
        std::set<unsigned> affected,marked;
        for (const auto& copy:copies) {
            affected.insert(copy.morph);
            unsigned current=morphCursors[copy.morph];
            mdl::MorphKey curKey=read(current);
            for (std::size_t hops=0;current!=copy.morph&&curKey.frame>copy.frame;++hops) {
                if(hops>=targetCapacity)return MMS_E_ARGUMENT;
                current=curKey.previous; curKey=read(current);
            }
            for (std::size_t hops=0;curKey.frame<copy.frame&&curKey.next;++hops) {
                if(hops>=targetCapacity)return MMS_E_ARGUMENT;
                current=curKey.next; curKey=read(current);
            }
            const auto existing=curKey;
            if(existing.frame==copy.frame) {auto& key=write(current,true);key.value=copy.value;key.allocated=1;marked.insert(current);morphCursors[copy.morph]=current;continue;}
            if(cursor<model.morphCount)cursor=model.morphCount;
            while(cursor<targetCapacity&&read(cursor).frame)++cursor;
            if(cursor>=mdl::kMorphKeyCapacityLimit)return MMS_E_MEMORY;
            targetCapacity=(std::max)(targetCapacity,std::size_t(cursor)+1);
            auto& key=write(cursor,true);
            if(existing.frame<copy.frame) {write(current,true).next=cursor;key.previous=current;key.next=0;}
            else {write(existing.previous,true).next=cursor;key.previous=existing.previous;write(current,true).previous=cursor;key.next=current;}
            key.frame=copy.frame;key.value=copy.value;key.allocated=1;marked.insert(cursor);
            morphCursors[copy.morph]=cursor;
            change->maxAfter=(std::max)(change->maxAfter,copy.frame);
        }
        Owners targets;TrackChains(model.morphCount,targetCapacity,read,targets);
        bool dataChanged=false;
        for(const auto& item:planned) if(item.second.data&&!SameKey(item.second.key.before,item.second.key.after,false)) {dataChanged=true;break;}
        if (negativeRows) {
            if (auto result = negative_frames::PlanMorphImport(app, slot, *negativeRows, change->negative)) return result;
            dataChanged |= bool(change->negative);
            for (const auto& key : *negativeRows) affected.insert(key.morph);
        }
        if(!input.morphCurveBlock.empty()) {
            // The aggregate clears all old export marks. Match the exact final
            // standard import, including marks, without publishing or mirroring.
            std::vector<mdl::MorphKey> future(targetCapacity);
            for(std::size_t index=0;index<future.size();++index){future[index]=read(unsigned(index));future[index].allocated=marked.count(unsigned(index))?1:0;}
            morph_curve::NativeKeyView view{&future,[](const void* context,std::uint32_t index)noexcept{
                const auto& pool=*static_cast<const std::vector<mdl::MorphKey>*>(context);return index<pool.size()?&pool[index]:nullptr;},future.size()};
            auto curves=std::make_unique<morph_curve::AuthoredImport>(app.ModelSlot(slot),view,input.morphCurveBlock.data(),input.morphCurveBlock.size(),int(input.frameOffset),
                input.curveTargetsResolved?&input.morphCurveTargets:nullptr);
            if(curves->Changed()){dataChanged=true;for(auto morph:curves->ChangedMorphs())affected.insert(morph);change->importedCurves=std::move(curves);}
        }
        if(!dataChanged&&!aggregate)return MMS_OK;
        for(const auto& item:planned)
            if((!aggregate && item.second.key.before.allocated) || !SameKey(item.second.key.before,item.second.key.after,true))
                change->patches.push_back(item.second);
        for(auto morph:affected) {
            const auto& value=model.morphs[morph];Rule rule{morph,{},value.panel,value.type};
            if(!std::isfinite(value.value))return MMS_E_ARGUMENT;
            std::memcpy(rule.name.data(),value.name,rule.name.size());change->pasteRules.push_back(rule);
        }
        if(aggregate) {
            ModelPasteFamilyResult result;
            result.change=change;result.hasKeys=true;result.dataChanged=dataChanged;result.maxFrame=change->maxAfter;result.searchCursor=int(cursor);
            result.markedSlots.assign(marked.begin(),marked.end());*aggregate=std::move(result);
        } else if (input.forceDestination) {
            change->searchAfter = int(cursor);
            change->lastAfter = (std::max)(change->lastBefore, change->maxAfter);
        } else {
            for(std::size_t i=0;i<change->boneCapacity;++i)if(model.boneKeys[i].allocated)change->boneFlags.push_back({unsigned(i),model.boneKeys[i].allocated});
            for(std::size_t i=0;i<change->displayCapacity;++i)if(model.displayKeys[i].allocated)change->displayFlags.push_back({unsigned(i),model.displayKeys[i].allocated});
            if (negativeRows) change->lastAfter = (std::max)(change->lastBefore, change->maxAfter);
            else {
                cursor=1;while(cursor<change->displayCapacity&&model.displayKeys[cursor].frame)++cursor;change->searchAfter=int(cursor);
            }
            if(!change->negative&&!change->importedCurves&&change->patches.empty()&&change->boneFlags.empty()&&change->displayFlags.empty()&&change->search==change->searchAfter&&change->maxBefore==change->maxAfter)return MMS_OK;
        }
        out=std::move(change);return MMS_OK;
    });
}
MmsResult PlanMorphKeyPaste(MMDApp& app, unsigned slot, const ModelPasteSource& input,
    std::shared_ptr<HistoryChange>& out, ModelPasteFamilyResult* aggregate,
    bool allowNegativePlayhead) noexcept {
    return PlanMorphPaste(app, slot, input, out, aggregate, nullptr, allowNegativePlayhead);
}
MmsResult PlanVsqMorphImport(MMDApp& app, unsigned slot, const std::vector<RegisteredMorphKey>& keys,
    std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    return Boundary([&]() -> MmsResult {
        if (slot >= kModelSlotCount || !app.ModelSlot(slot)) return MMS_E_NOT_READY;
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        ModelPasteSource source;
        std::vector<RegisteredMorphKey> negative;
        for (const auto& key : keys) {
            if (key.morph >= model.morphCount || !std::isfinite(key.weight) || key.frame < frame_limits::minimum ||
                key.frame > frame_limits::maximum || (model.physicsMode != 2 && key.morph == 0)) return MMS_E_ARGUMENT;
            if (key.frame < 0) negative.push_back(key);
            else {
                ModelMorphPasteRecord row{};
                row.targetResolved = true;
                row.targetIndex = int(key.morph);
                row.key.frame = unsigned(key.frame);
                row.key.value = key.weight;
                source.morphs.push_back(row);
            }
        }
        return PlanMorphPaste(app, slot, source, out, nullptr, &negative);
    });
}

MmsResult PlanMorphMotionRange(MMDApp& app, SharedHistory& history, unsigned slot, int first, int last,
    const std::vector<MorphMotionRangeTrack>& tracks, std::shared_ptr<HistoryChange>& out, uint32_t* batchExtent) noexcept {
    out.reset();
    return Boundary([&]() -> MmsResult {
        if (slot >= kModelSlotCount || !app.ModelSlot(slot)) return MMS_E_NOT_READY;
        if (tracks.empty() || first < frame_limits::minimum || last < first || last > frame_limits::maximum)
            return MMS_E_ARGUMENT;
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        std::set<unsigned> targets;
        for (const auto& track : tracks) {
            if (track.morph >= model.morphCount || (!track.morph && model.physicsMode != 2) ||
                !targets.insert(track.morph).second || (track.count && !track.keys)) return MMS_E_ARGUMENT;
            int64_t previous = int64_t(first) - 1;
            bool hasZero = false;
            for (uint32_t i = 0; i < track.count; ++i) {
                const auto& key = track.keys[i];
                if (!Valid(&key) || key.reserved || (key.flags & ~MMS_MOTION_KEY_SELECTED) ||
                    key.frame <= previous || key.frame > last || !std::isfinite(key.weight)) return MMS_E_ARGUMENT;
                previous = key.frame;
                hasZero |= key.frame == 0;
            }
            if (first <= 0 && last >= 0 && !hasZero) return MMS_E_ARGUMENT;
        }
        if (!model.morphs || !mdl::MorphKeyPoolIdentity(model.morphKeys)) return MMS_E_NOT_READY;
        const auto capacity = mdl::MorphKeyCapacity(model);
        const auto limit = history.MaxBytes();
        if (morph_curve::DeletionPreparationBytes(app.ModelSlot(slot), capacity) > limit) return MMS_E_MEMORY;
        Owners owners;
        Chains(model, owners);
        auto change = std::make_shared<MorphPaste>(app, slot, tracks.front().morph, app.CurrentFrame());
        change->motionHistory = &history;
        change->signedInput = true;
        change->clearPeerMarks = false;
        change->aggregate = batchExtent != nullptr;
        if (!batchExtent && !BoundNativePoseHistory(&app)) {
            const auto receipt = legacy_undo::Capture(model);
            if (!receipt) return MMS_E_NOT_READY;
            change->ordinaryMotionCursor = receipt;
        }
        if (auto result = negative_frames::PlanMorphMotionRange(app, slot, first, (std::min)(last, -1),
                tracks, limit, change->negative)) return result;

        std::map<unsigned, mdl::MorphKey> planned;
        const auto original = [&](unsigned index) { return index < capacity ? model.morphKeys[index] : mdl::MorphKey{}; };
        const auto read = [&](unsigned index) {
            auto key = planned.find(index);
            return key == planned.end() ? original(index) : key->second;
        };
        unsigned freeSlot = model.morphCount;
        if (last >= 0) for (const auto& track : tracks) {
            uint32_t slot = track.morph;
            const auto step = [&] { slot = original(slot).next; };
            std::vector<unsigned> ordered;
            while (original(slot).frame < unsigned((std::max)(0, first))) {
                ordered.push_back(slot);
                step();
                if (!slot) break;
            }
            bool hasOld = slot != 0 || ordered.empty();
            for (uint32_t i = 0; i < track.count; ++i) {
                const auto& key = track.keys[i];
                if (key.frame < 0) continue;
                const auto frame = unsigned(key.frame);
                while (hasOld && original(slot).frame < frame) {
                    planned[slot] = {};
                    step();
                    hasOld = slot != 0;
                }
                unsigned target;
                mdl::MorphKey record{};
                if (hasOld && original(slot).frame == frame) {
                    target = slot;
                    record = original(slot);
                    step();
                    hasOld = slot != 0;
                } else {
                    while (freeSlot < capacity && (original(freeSlot).frame || original(freeSlot).allocated))
                        ++freeSlot;
                    if (freeSlot >= mdl::kMorphKeyCapacityLimit) return MMS_E_MEMORY;
                    target = freeSlot++;
                }
                record.frame = frame;
                record.value = key.weight;
                planned[target] = record;
                ordered.push_back(target);
                change->maxAfter = (std::max)(change->maxAfter, frame);
                change->lastAfter = (std::max)(change->lastAfter, frame);
            }
            while (hasOld && original(slot).frame <= unsigned(last)) {
                planned[slot] = {};
                step();
                hasOld = slot != 0;
            }
            while (hasOld) {
                ordered.push_back(slot);
                step();
                hasOld = slot != 0;
            }
            if (ordered.empty() || ordered.front() != track.morph) return MMS_E_FAILED;
            for (size_t i = 0; i < ordered.size(); ++i) {
                auto key = read(ordered[i]);
                const auto previous = i ? ordered[i - 1] : key.previous;
                const auto next = i + 1 < ordered.size() ? ordered[i + 1] : 0;
                if (key.previous == previous && key.next == next) continue;
                key.previous = previous;
                key.next = next;
                planned[ordered[i]] = key;
            }
        }
        for (const auto& [index, key] : planned) {
            const auto before = original(index);
            if (!SameKey(before, key, false)) change->patches.push_back({{index, before, key}, true});
        }
        if (change->patches.empty() && !change->negative) return MMS_OK;
        for (auto morph : targets) {
            const auto& value = model.morphs[morph];
            Rule rule{morph, {}, value.panel, value.type};
            if (!std::isfinite(value.value)) return MMS_E_ARGUMENT;
            std::memcpy(rule.name.data(), value.name, rule.name.size());
            change->pasteRules.push_back(rule);
        }
        if (batchExtent) *batchExtent = change->maxAfter;
        out = std::move(change);
        return MMS_OK;
    });
}

MmsResult PlanMorphKeyMultiply(MMDApp& app, unsigned slot, const MorphMultiplyOptions& options,
    std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    if (!std::isfinite(options.scale) || !std::isfinite(options.offset)) return MMS_E_ARGUMENT;
    if (slot >= kModelSlotCount || !app.ModelSlot(slot) || app.PlaybackActive() || app.FrameStepPlayback() ||
        app.state.recordPlaybackStartPending || app.SceneMutationInProgress()) return MMS_E_NOT_READY;
    return Boundary([&]() -> MmsResult {
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        if (!mdl::MorphKeyPoolIdentity(model.morphKeys)) return MMS_E_NOT_READY;
        const auto capacity = mdl::MorphKeyCapacity(model.morphKeys);
        if ((options.scale == 1.f && options.offset == 0.f) || !Marked(model.morphKeys, capacity)) return MMS_OK;
        Owners owners; Chains(model, owners);
        auto change = std::make_shared<MorphDeletion>(app, slot);
        change->preserveEditedValues = true; change->preserveKeyMarks = true;
        std::set<unsigned> affected;
        for (std::size_t index = 0; index < capacity; ++index) {
            const auto before = model.morphKeys[index];
            if (!before.allocated) continue;
            const auto owner = owners.find(unsigned(index)); if (owner == owners.end()) return MMS_E_ARGUMENT;
            auto after = before; after.value = float(options.scale * before.value) + options.offset;
            if (!std::isfinite(after.value)) return MMS_E_ARGUMENT;
            if (SameFloat(before.value, after.value)) continue;
            change->patches.push_back({unsigned(index), before, after}); affected.insert(owner->second);
        }
        for (unsigned index : affected) {
            const auto& morph = model.morphs[index]; Rule rule{index, {}, morph.panel, morph.type};
            std::memcpy(rule.name.data(), morph.name, rule.name.size()); change->rules.push_back(rule);
        }
        if (!change->patches.empty()) out = std::move(change);
        return MMS_OK;
    });
}
MmsResult PlanMorphKeyDeletion(MMDApp& app, unsigned slot, std::shared_ptr<HistoryChange>& out, bool allowOtherMarks,
    const std::vector<unsigned>* selectedSlots) noexcept {
    out.reset();
    std::shared_ptr<MorphKeyDeletion> change;
    if (auto result = PlanSignedMorphKeyDeletion(app, slot, change, allowOtherMarks, selectedSlots)) return result;
    out = std::move(change); return MMS_OK;
}
MmsResult PlanSignedMorphKeyDeletion(MMDApp& app, unsigned slot, std::shared_ptr<MorphKeyDeletion>& out, bool allowOtherMarks,
    const std::vector<unsigned>* selectedSlots) noexcept {
    if (slot >= kModelSlotCount || !app.ModelSlot(slot) || app.PlaybackActive() || app.FrameStepPlayback() ||
        app.state.recordPlaybackStartPending || app.SceneMutationInProgress()) return MMS_E_NOT_READY;
    return Boundary([&]() -> MmsResult {
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        if (!mdl::MorphKeyPoolIdentity(model.morphKeys)) return MMS_E_NOT_READY;
        if (!allowOtherMarks) {
            if ((model.boneKeys && !mdl::BoneKeyPoolIdentity(model.boneKeys)) ||
                (model.displayKeys && !mdl::KeyPoolIdentity(model.displayKeys))) return MMS_E_NOT_READY;
            if (Marked(model.boneKeys, mdl::BoneKeyCapacity(model.boneKeys)) ||
                Marked(model.displayKeys, mdl::KeyPoolCapacity(model.displayKeys))) return MMS_E_NOT_READY;
        }
        const auto capacity = mdl::MorphKeyCapacity(model.morphKeys);
        if (selectedSlots && !ValidKeySelection(*selectedSlots, capacity)) return MMS_E_ARGUMENT;
        if (selectedSlots ? selectedSlots->empty() : !Marked(model.morphKeys, capacity)) { out.reset(); return MMS_OK; }
        Owners owners; Chains(model, owners);
        std::map<unsigned, Patch> planned; std::set<unsigned> affected;
        const auto write = [&](unsigned index) -> mdl::MorphKey& {
            auto found = planned.find(index);
            if (found == planned.end()) {
                const auto key = model.morphKeys[index]; found = planned.emplace(index, Patch{index, key, key}).first;
            }
            return found->second.after;
        };
        for (std::size_t index = 0; index < capacity; ++index) if (selectedSlots ?
            SelectedKeySlot(*selectedSlots, unsigned(index)) : model.morphKeys[index].allocated != 0) {
            const auto owner = owners.find(unsigned(index)); if (owner == owners.end()) return MMS_E_ARGUMENT;
            affected.insert(owner->second);
            auto& key = write(unsigned(index)); const auto previous = key.previous, next = key.next;
            key.frame = 0;
            if (index >= model.morphCount) { write(previous).next = next; write(next).previous = previous; }
            key.allocated = 0; key.value = 0;
            if (index >= model.morphCount) key.next = 0;
            key.previous = 0;
        }
        auto change = std::make_shared<MorphDeletion>(app, slot); change->patches.reserve(planned.size());
        change->preserveEditedValues = selectedSlots != nullptr;
        for (const auto& patch : planned) change->patches.push_back(patch.second);
        change->rules.reserve(affected.size());
        for (auto morph : affected) {
            const auto& record = model.morphs[morph]; Rule rule{morph, {}, record.panel, record.type};
            std::memcpy(rule.name.data(), record.name, rule.name.size()); change->rules.push_back(rule);
        }
        out = std::move(change); return MMS_OK;
    });
}
static MmsResult PlanSignedMorphKeyMoveImpl(MMDApp& app,unsigned slot,int offset,std::shared_ptr<MorphKeyDeletion>& out,bool sourceOnly) noexcept {
    if(slot>=kModelSlotCount||!app.ModelSlot(slot)||app.PlaybackActive()||app.FrameStepPlayback()||
        app.state.recordPlaybackStartPending||app.SceneMutationInProgress())return MMS_E_NOT_READY;
    return Boundary([&]()->MmsResult {
        const auto& model=*mdl::Mdl(app.ModelSlot(slot));
        if(!mdl::MorphKeyPoolIdentity(model.morphKeys))return MMS_E_NOT_READY;
        if(!sourceOnly&&!offset){out.reset();return MMS_OK;}
        Owners owners;const auto dependencies=Chains(model,owners);
        const auto capacity=mdl::MorphKeyCapacity(model.morphKeys);
        std::vector<mdl::MorphKey> future(model.morphKeys,model.morphKeys+capacity);
        std::set<unsigned> affected;
        if(sourceOnly)for(unsigned morph=0;morph<model.morphCount;++morph)affected.insert(morph);
        for(std::size_t i=0;i<capacity;++i) {
            const auto& key=model.morphKeys[i];const auto owner=owners.find(unsigned(i));
            if(owner==owners.end()){if(key.frame||key.allocated)return MMS_E_ARGUMENT;continue;}
            if(i<model.morphCount||!key.allocated)continue;
            const auto frame=std::int64_t(key.frame)+offset;
            if(frame<=0||frame>frame_limits::maximum)return MMS_E_ARGUMENT;
            future[i].frame=unsigned(frame);affected.insert(owner->second);
        }
        if(affected.empty()){out.reset();return MMS_OK;}
        // Relink affected morph chains and drop only exact-destination unselected collisions.
        for(unsigned morph:affected) {
            if(sourceOnly)break;
            std::set<std::uint32_t> destFrames;
            std::vector<unsigned> chain;
            for(unsigned s=morph;;) {
                chain.push_back(s);
                if(s>=model.morphCount&&model.morphKeys[s].allocated)
                    destFrames.insert(future[s].frame);
                if(!model.morphKeys[s].next)break;
                s=model.morphKeys[s].next;
            }
            std::vector<unsigned> survivors;
            survivors.reserve(chain.size());
            survivors.push_back(morph);
            for(std::size_t pos=1;pos<chain.size();++pos) {
                const unsigned s=chain[pos];
                const auto& orig=model.morphKeys[s];
                if(orig.allocated) {
                    survivors.push_back(s);
                } else if(destFrames.count(orig.frame)) {
                    future[s]={};
                } else {
                    survivors.push_back(s);
                }
            }
            std::sort(survivors.begin()+1,survivors.end(),[&](unsigned a,unsigned b){
                return future[a].frame<future[b].frame;
            });
            for(std::size_t pos=0;pos<survivors.size();++pos) {
                const unsigned cur=survivors[pos];
                future[cur].previous=pos?survivors[pos-1]:0;
                future[cur].next=pos+1<survivors.size()?survivors[pos+1]:0;
            }
        }
        Owners targetOwners;TrackChains(model.morphCount,capacity,[&](unsigned i){return future[i];},targetOwners);
        auto change=std::make_shared<MorphDeletion>(app,slot);
        change->moving=change->preserveEditedValues=change->preserveKeyMarks=true;
        change->moveMarks.reserve(capacity);change->patches.reserve(owners.size());
        for(std::size_t i=0;i<capacity;++i)change->moveMarks.push_back(model.morphKeys[i].allocated);
        for(const auto& owner:owners)change->patches.push_back({owner.first,model.morphKeys[owner.first],future[owner.first]});
        const std::vector<unsigned> morphs(affected.begin(),affected.end());
        const auto read=[](const void* p,std::uint32_t i)noexcept{return static_cast<const mdl::MorphKey*>(p)+i;};
        const morph_curve::NativeKeyView source{model.morphKeys,read,capacity},target{future.data(),read,capacity};
        change->author=std::make_unique<morph_curve::AuthoredReplacement>(
            morph_curve::AuthoredReplacement::RetimeNative(change->model,morphs,source,target));
        change->rules.reserve(affected.size());
        for(auto morph:affected) {
            const auto& record=model.morphs[morph];Rule rule{morph,{},record.panel,record.type};
            std::memcpy(rule.name.data(),record.name,rule.name.size());change->rules.push_back(rule);
        }
        out=std::move(change);return MMS_OK;
    });
}
MmsResult PlanSignedMorphKeyMove(MMDApp& app,unsigned slot,int offset,std::shared_ptr<MorphKeyDeletion>& out) noexcept {
    return PlanSignedMorphKeyMoveImpl(app,slot,offset,out,false);
}
MmsResult key_move_source::Morph(MMDApp& app,unsigned slot,std::shared_ptr<MorphKeyDeletion>& out) noexcept {
    out.reset();return PlanSignedMorphKeyMoveImpl(app,slot,0,out,true);
}
MmsResult PlanMorphFrameLine(MMDApp& app, unsigned slot, int frame, bool insert,
    std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    if (frame < 0 || frame > frame_limits::maximum) return MMS_E_ARGUMENT;
    if (slot >= kModelSlotCount || !app.ModelSlot(slot) || app.PlaybackActive() || app.FrameStepPlayback() ||
        app.state.recordPlaybackStartPending || app.SceneMutationInProgress()) return MMS_E_NOT_READY;
    return Boundary([&]() -> MmsResult {
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        if (!mdl::MorphKeyPoolIdentity(model.morphKeys)) return MMS_E_NOT_READY;
        const auto capacity = mdl::MorphKeyCapacity(model.morphKeys);
        if (!model.morphCount) return MMS_OK;
        Owners owners; Chains(model, owners);
        auto change = std::make_shared<MorphDeletion>(app, slot);
        change->frameLine = true; change->maxBefore = model.maxFrame; change->maxAfter = model.maxFrame;
        std::map<unsigned, Patch> planned; std::set<unsigned> affected;
        const auto read = [&](unsigned index) -> const mdl::MorphKey& {
            if (index >= capacity) throw std::invalid_argument("morph frame line outside pool");
            const auto found = planned.find(index);
            return found == planned.end() ? model.morphKeys[index] : found->second.after;
        };
        const auto write = [&](unsigned index) -> mdl::MorphKey& {
            const auto key = read(index);
            return planned.emplace(index, Patch{index, key, key}).first->second.after;
        };
        for (std::size_t i = model.morphCount; i < capacity; ++i) {
            const auto key = read(unsigned(i));
            if (!key.frame || key.frame < unsigned(frame)) continue;
            const auto owner = owners.find(unsigned(i)); if (owner == owners.end()) return MMS_E_ARGUMENT;
            affected.insert(owner->second);
            if (insert) {
                if (key.frame >= unsigned(frame_limits::maximum)) return MMS_E_ARGUMENT;
                write(unsigned(i)).frame = key.frame + 1;
                change->maxAfter = (std::max)(change->maxAfter, key.frame + 1);
            } else if (key.frame == unsigned(frame)) {
                write(key.previous).next = key.next; write(key.next).previous = key.previous;
                auto& target = write(unsigned(i)); target.frame = 0; target.allocated = 0; target.value = 0; target.next = target.previous = 0;
            } else {
                auto& target = write(unsigned(i)); target.frame = key.frame - 1;
                if (!target.frame) {
                    auto& previous = write(key.previous); previous.next = key.next; previous.value = key.value; previous.allocated = key.allocated;
                    std::memcpy(previous.reserved, key.reserved, sizeof(previous.reserved));
                    if (key.next) write(key.next).previous = key.previous;
                }
            }
        }
        Owners targetOwners; TrackChains(model.morphCount, capacity, read, targetOwners);
        for (const auto& entry : planned) if (!SameKey(entry.second.before, entry.second.after, true)) change->patches.push_back(entry.second);
        if (change->patches.empty()) return MMS_OK;
        for (auto morph : affected) {
            const auto& record = model.morphs[morph]; Rule rule{morph, {}, record.panel, record.type};
            std::memcpy(rule.name.data(), record.name, rule.name.size()); change->rules.push_back(rule);
        }
        out = std::move(change); return MMS_OK;
    });
}

MmsResult PlanMorphRangeScale(MMDApp& app, unsigned slot, const BoneRangeScaleOptions& options,
    RangeScaleResult& out) noexcept {
    out = {};
    if (options.start >= options.end || options.end > unsigned(frame_limits::maximum) ||
        !std::isfinite(options.scale) || options.scale <= 0) return MMS_E_ARGUMENT;
    if (slot >= kModelSlotCount || !app.ModelSlot(slot) || app.PlaybackActive() || app.FrameStepPlayback() ||
        app.state.recordPlaybackStartPending || app.SceneMutationInProgress()) return MMS_E_NOT_READY;
    return Boundary([&]() -> MmsResult {
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        if (!mdl::MorphKeyPoolIdentity(model.morphKeys)) return MMS_E_NOT_READY;
        const auto capacity = mdl::MorphKeyCapacity(model.morphKeys);
        RangeScaleResult result; result.maxFrame = model.maxFrame; result.searchCursor = model.searchCursor;
        if (!model.morphCount) {
            for (std::size_t index = 0; index < capacity; ++index)
                if (model.morphKeys[index].frame) return MMS_E_ARGUMENT;
            out = std::move(result); return MMS_OK;
        }
        Owners owners; Chains(model, owners);
        struct Copy { unsigned slot, owner, frame; float value; };
        std::vector<Copy> copies; std::set<unsigned> affected;
        for (std::size_t index = 0; index < capacity; ++index) {
            const auto& key = model.morphKeys[index];
            if ((!key.frame && index >= model.morphCount) || key.frame < options.start) continue;
            const auto owner = owners.find(unsigned(index)); if (owner == owners.end()) return MMS_E_ARGUMENT;
            const double scaled = double(key.frame <= options.end ? key.frame - options.start : options.end - options.start) * options.scale;
            // Truncate only after the bound check, without legacy uint32 wrap.
            if (!std::isfinite(scaled) || scaled < 0 || scaled > double(frame_limits::maximum)) return MMS_E_ARGUMENT;
            const auto target = std::uint64_t(options.start) + std::uint64_t(scaled) +
                (key.frame > options.end ? std::uint64_t(key.frame - options.end) : 0);
            if (target > std::uint64_t(frame_limits::maximum)) return MMS_E_ARGUMENT;
            result.moved |= target != key.frame;
            copies.push_back({unsigned(index), owner->second, unsigned(target), key.value}); affected.insert(owner->second);
        }
        result.hasKeys = !copies.empty();
        if (!result.hasKeys) { out = std::move(result); return MMS_OK; }
        std::map<unsigned, Patch> planned;
        const auto read = [&](unsigned index) -> const mdl::MorphKey& {
            if (index >= capacity) throw std::invalid_argument("morph range read outside pool");
            const auto found = planned.find(index);
            return found == planned.end() ? model.morphKeys[index] : found->second.after;
        };
        const auto write = [&](unsigned index) -> mdl::MorphKey& {
            if (index >= capacity) throw std::invalid_argument("morph range write outside pool");
            auto found = planned.find(index);
            if (found == planned.end()) {
                const auto key = model.morphKeys[index]; found = planned.emplace(index, Patch{index, key, key}).first;
            }
            return found->second.after;
        };
        for (std::size_t index = 0; index < capacity; ++index)
            if (model.morphKeys[index].allocated) write(unsigned(index)).allocated = 0;
        // Deletion follows the ascending original pool slots. Adjacent removals
        // use links changed by previous removals, including root-zero sentinel.
        for (const auto& copy : copies) {
            auto& key = write(copy.slot); const auto previous = key.previous, next = key.next;
            key.frame = 0;
            if (copy.slot >= model.morphCount) { write(previous).next = next; write(next).previous = previous; }
            key.allocated = 0; key.value = 0;
            if (copy.slot >= model.morphCount) key.next = 0;
            key.previous = 0;
        }
        unsigned cursor = model.morphCount;
        while (cursor < capacity && read(cursor).frame) ++cursor;
        const auto allocate = [&]() -> unsigned {
            if (cursor < model.morphCount || cursor >= capacity) cursor = model.morphCount;
            while (cursor < capacity && read(cursor).frame) ++cursor;
            return cursor;
        };
        for (const auto& copy : copies) {
            unsigned current = copy.owner; std::size_t hops = 0;
            while (read(current).frame < copy.frame && read(current).next) {
                if (++hops >= capacity) throw std::invalid_argument("cyclic private morph range track");
                current = read(current).next;
            }
            if (read(current).frame == copy.frame) {
                auto& key = write(current); key.value = copy.value; key.allocated = 1;
                continue; // The native overwrite branch does not raise maxFrame.
            }
            const auto fresh = allocate();
            // Retime cannot require more live non-root keys than it removed.
            // Reject corrupt/full storage rather than allocate during publish.
            if (fresh >= capacity) return MMS_E_NOT_READY;
            auto& key = write(fresh);
            if (read(current).frame < copy.frame) {
                write(current).next = fresh; key.previous = current;
                // Preserve the old registrar's append behavior and reserved bytes.
            } else {
                const auto previous = read(current).previous;
                write(previous).next = fresh; key.previous = previous;
                write(current).previous = fresh; key.next = current;
            }
            key.frame = copy.frame; key.value = copy.value; key.allocated = 1;
            result.maxFrame = (std::max)(result.maxFrame, copy.frame);
        }
        Owners targetOwners; TrackChains(model.morphCount, capacity, read, targetOwners);
        auto change = std::make_shared<MorphDeletion>(app, slot); change->patches.reserve(planned.size());
        for (const auto& patch : planned) {
            if (!SameKey(patch.second.before, patch.second.after, true)) change->patches.push_back(patch.second);
        }
        change->rules.reserve(affected.size());
        for (auto morph : affected) {
            const auto& record = model.morphs[morph]; Rule rule{morph, {}, record.panel, record.type};
            std::memcpy(rule.name.data(), record.name, rule.name.size()); change->rules.push_back(rule);
        }
        for (std::size_t index = 0; index < capacity; ++index)
            if (read(unsigned(index)).allocated) result.markedSlots.push_back(unsigned(index));
        result.searchCursor = int(cursor); result.change = std::move(change);
        out = std::move(result); return MMS_OK;
    });
}
}
#endif
