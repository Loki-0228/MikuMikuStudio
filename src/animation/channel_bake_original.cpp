#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/channel_bake.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/model_layout.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/ui_language.hpp"
#include <algorithm>
#include <cstdint>
#include <set>

static_assert(MMD_ORIGINAL_PROFILE, "Original channel bake provider must not enter the full build");

namespace mikumikustudio::channel_bake {
namespace {

const wchar_t* Text(MMDApp& app, const wchar_t* ja, const wchar_t* en, const wchar_t* zh) {
    return app.EnglishUI() == kUiChinese ? zh : app.EnglishUI() == kUiEnglish ? en : ja;
}

template <class Key>
int TrackMaxFrame(const Key* keys, std::size_t capacity, std::size_t head = 0) {
    int last = 0;
    if (!keys || head >= capacity) return last;
    std::size_t cur = head;
    for (std::size_t visited = 0; visited < capacity && cur < capacity; ++visited) {
        const int f = static_cast<int>(std::min<std::uint32_t>(
            keys[cur].frame, static_cast<std::uint32_t>(frame_limits::maximum)));
        if (f > last) last = f;
        const std::size_t next = keys[cur].next;
        if (!next || next == cur) break;
        cur = next;
    }
    return last;
}

int ModelLastFrame(const unsigned char* raw) {
    if (!raw) return 0;
    const auto& m = *mdl::Mdl(raw);
    int last = 0;
    const std::size_t boneCap = mdl::BoneKeyCapacity(m);
    for (std::uint32_t b = 0; b < std::min<std::size_t>(m.boneCount, boneCap); ++b)
        last = std::max(last, TrackMaxFrame(m.boneKeys, boneCap, b));
    const std::size_t morphCap = mdl::MorphKeyCapacity(m);
    for (std::uint32_t mo = 0; mo < std::min<std::size_t>(m.morphCount, morphCap); ++mo)
        last = std::max(last, TrackMaxFrame(m.morphKeys, morphCap, mo));
    last = std::max(last, TrackMaxFrame(m.displayKeys, mdl::KeyPoolCapacity(m.displayKeys), 0));
    return last;
}

}  // namespace

struct Plan::Impl {
    std::vector<int> bones;
    bool hasBones = false;
};

Plan::Plan() = default;
Plan::~Plan() = default;
Plan::Plan(Plan&&) noexcept = default;
Plan& Plan::operator=(Plan&&) noexcept = default;
bool Plan::Valid() const noexcept { return static_cast<bool>(impl_); }

bool Selection::Empty() const { return choices.empty(); }
bool Selection::Has(Kind kind, int slot) const { return Find(kind, slot) != nullptr; }
const Choice* Selection::Find(Kind kind, int slot) const {
    for (const auto& c : choices)
        if (c.kind == kind && c.slot == slot) return &c;
    return nullptr;
}
Choice& Selection::Touch(Kind kind, int slot, std::size_t fieldCount) {
    for (auto& c : choices) {
        if (c.kind == kind && c.slot == slot) {
            if (!c.fields.empty() && c.fields.size() < fieldCount)
                c.fields.resize(fieldCount, true);
            return c;
        }
    }
    Choice c;
    c.kind = kind;
    c.slot = slot;
    if (fieldCount > 0) c.fields.assign(fieldCount, true);
    choices.push_back(std::move(c));
    return choices.back();
}
void Selection::SetField(Kind kind, int slot, std::size_t field, bool on) {
    for (auto& c : choices) {
        if (c.kind == kind && c.slot == slot) {
            if (field >= c.fields.size()) c.fields.resize(field + 1, true);
            c.fields[field] = on;
            return;
        }
    }
}
void Selection::Remove(Kind kind, int slot) {
    choices.erase(std::remove_if(choices.begin(), choices.end(), [&](const Choice& c) {
        return c.kind == kind && c.slot == slot;
    }), choices.end());
}
bool Selection::Active(Kind kind, int slot) const {
    const Choice* c = Find(kind, slot);
    if (!c) return false;
    if (c->fields.empty()) return true;
    return std::any_of(c->fields.begin(), c->fields.end(), [](bool v) { return v; });
}

Scope CurrentScope(MMDApp& app) {
    return app.CameraMode() != 0 ? Scope::Scene : Scope::Model;
}

Error Enumerate(MMDApp& app, Scope scope, std::vector<Group>& groups, std::wstring& message) {
    groups.clear();
    message.clear();
    if (scope != Scope::Model) return Error::None;
    unsigned char* raw = app.SelectedModel();
    if (!raw) return Error::Unavailable;
    const auto& m = *mdl::Mdl(raw);
    if (!m.boneTable || m.boneCount == 0) return Error::None;
    Group bones;
    bones.kind = Kind::Bones;
    bones.slot = 0;
    bones.label = Text(app, L"ボーン", L"Bones", L"骨骼");
    const bool useEn = UiUsesEnglishNames(app.EnglishUI());
    bones.fields.reserve(m.boneCount);
    for (std::uint32_t i = 0; i < m.boneCount; ++i) {
        Field f;
        f.id = std::to_wstring(i);
        f.label = text_encoding::BoneLabel(m.boneTable[i], useEn);
        if (f.label.empty()) f.label = L"#" + std::to_wstring(i);
        bones.fields.push_back(std::move(f));
    }
    groups.push_back(std::move(bones));
    return Error::None;
}

void DefaultSelection(MMDApp&, Scope scope, const std::vector<Group>& groups, Selection& selection) {
    selection.choices.clear();
    if (scope == Scope::Model) {
        for (const auto& g : groups)
            if (g.kind == Kind::Bones) selection.Touch(Kind::Bones, 0, g.fields.size());
    }
}

std::wstring Summary(MMDApp& app, Scope scope, const std::vector<Group>& groups,
                     const Selection& selection) {
    if (scope != Scope::Model)
        return Text(app, L"全モデル物理", L"All models physics", L"全场景物理");
    const Choice* c = selection.Find(Kind::Bones, 0);
    if (!c) return Text(app, L"未選択", L"None", L"未选择");
    if (c->coverage == Coverage::Selected)
        return Text(app, L"選択ボーン", L"Selected bones", L"所选骨骼");
    if (c->coverage == Coverage::Explicit)
        return std::to_wstring(c->indices.size()) + Text(app, L" ボーン", L" bones", L" 个骨骼");
    std::size_t count = 0;
    for (const auto& g : groups)
        if (g.kind == Kind::Bones) count = g.fields.size();
    return count ? (Text(app, L"全ボーン", L"All bones", L"全部骨骼")) : Text(app, L"未選択", L"None", L"未选择");
}

int LastFrame(MMDApp& app, Scope scope) {
    if (scope == Scope::Model) return ModelLastFrame(app.SelectedModel());
    int last = 0;
    last = std::max(last, TrackMaxFrame(app.CameraKeys(), mdl::KeyPoolCapacity(app.CameraKeys())));
    last = std::max(last, TrackMaxFrame(app.LightKeys(), mdl::KeyPoolCapacity(app.LightKeys())));
    last = std::max(last, TrackMaxFrame(app.ShadowKeys(), mdl::KeyPoolCapacity(app.ShadowKeys())));
    last = std::max(last, TrackMaxFrame(app.GravityKeys(), mdl::KeyPoolCapacity(app.GravityKeys())));
    for (int slot = 0; slot < 255; ++slot)
        if (app.AccessorySlot(slot))
            last = std::max(last, TrackMaxFrame(app.AccessoryKeys(slot),
                                                mdl::KeyPoolCapacity(app.AccessoryKeys(slot))));
    return last;
}

int SceneLastFrame(MMDApp& app) {
    int last = std::max(static_cast<int>(app.LastRegisteredFrame()), LastFrame(app, Scope::Scene));
    for (int slot = 0; slot < kModelSlotCount; ++slot)
        if (auto* raw = app.ModelSlot(slot))
            last = std::max(last, ModelLastFrame(raw));
    return last;
}

Error ResolveBones(MMDApp& app, const Selection& selection, std::vector<int>& bones,
                   std::wstring& message) {
    bones.clear();
    message.clear();
    const Choice* choice = selection.Find(Kind::Bones, 0);
    if (!choice) return Error::None;
    unsigned char* raw = app.SelectedModel();
    if (!raw) return Error::Unavailable;
    const auto& m = *mdl::Mdl(raw);
    if (choice->coverage == Coverage::Whole) {
        bones.reserve(m.boneCount);
        for (std::uint32_t i = 0; i < m.boneCount; ++i) bones.push_back(static_cast<int>(i));
        return Error::None;
    }
    if (choice->coverage == Coverage::Selected) {
        if (!m.boneSelection) return Error::None;
        for (std::uint32_t i = 0; i < m.boneCount; ++i)
            if (m.boneSelection[i]) bones.push_back(static_cast<int>(i));
        return Error::None;
    }
    std::set<int> unique;
    for (int idx : choice->indices) {
        if (idx < 0 || static_cast<std::uint32_t>(idx) >= m.boneCount) return Error::InvalidRequest;
        unique.insert(idx);
    }
    bones.assign(unique.begin(), unique.end());
    return Error::None;
}

Error Prepare(MMDApp& app, const Request& request, Plan& plan, std::wstring& message) {
    Discard(plan);
    message.clear();
    if (request.firstFrame < 0 || request.lastFrame < request.firstFrame ||
        request.lastFrame > frame_limits::maximum || request.step < 1)
        return Error::InvalidRequest;
    std::vector<int> bones;
    const Error resolved = ResolveBones(app, request.selection, bones, message);
    if (resolved != Error::None) return resolved;
    auto impl = std::make_unique<Plan::Impl>();
    impl->hasBones = request.selection.Has(Kind::Bones, 0);
    impl->bones = std::move(bones);
    plan.impl_ = std::move(impl);
    return Error::None;
}

Error Commit(MMDApp&, Plan&, std::wstring&) { return Error::None; }
bool Rollback(MMDApp&, Plan&) noexcept { return true; }

bool PreparedBones(const Plan& plan, std::vector<int>& bones) {
    if (!plan.impl_ || !plan.impl_->hasBones) return false;
    bones = plan.impl_->bones;
    return true;
}

void Discard(Plan& plan) noexcept { plan.impl_.reset(); }

const wchar_t* ErrorText(MMDApp& app, Error error) {
    switch (error) {
    case Error::InvalidRequest:
        return Text(app, L"焼き込み設定が無効です。", L"Invalid bake settings.", L"烧录参数无效。");
    case Error::Unavailable:
        return Text(app, L"対象モデルがありません。", L"Target model is unavailable.", L"当前没有可烧录的目标模型。");
    case Error::NoSelection:
        return Text(app, L"焼き込むチャンネルが選択されていません。", L"No bake channels selected.", L"未选择要烧录的通道。");
    default:
        return Text(app, L"焼き込みに失敗しました。", L"Baking failed.", L"烧录失败。");
    }
}

}  // namespace mikumikustudio::channel_bake
