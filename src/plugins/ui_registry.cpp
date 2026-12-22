#include "ui_registry.hpp"
#include "ui_property_value.hpp"
#include "ui_property_refresh.hpp"
#include "json.hpp"
#include <array>
#include <charconv>
#include <commctrl.h>
#include <cmath>
#include <limits>
#include <set>

namespace mikumikustudio::plugins {
// This token exists only while the accepted store stage calls the descriptor.
// It cannot be copied into another callback or used after that exact scope.
struct PropertyStageFrame {
    UiRegistry* registry;
    const PropertyRecord* record;
    UiClient* owner;
    MmsHandle transaction;
    unsigned depth;
    std::string id;
    PropertyStageFrame(UiRegistry* r, const std::shared_ptr<PropertyRecord>& p, MmsHandle t, unsigned d, std::string identifier)
        : registry(r), record(p.get()), owner(p->owner), transaction(t), depth(d), id(std::move(identifier)) {}
    PropertyStageFrame(const PropertyStageFrame&) = delete;
    PropertyStageFrame& operator=(const PropertyStageFrame&) = delete;
};
namespace {
template<class T, class F> MmsSpan CopySpan(Arena& arena, MmsSpan in, F copy) {
    if (in.count == 0) return {nullptr, 0, sizeof(T), 1};
    if (!in.data || in.count > 4096 || in.stride < sizeof(T) || in.stride > 65536 || in.recordVersion != 1 || in.count > SIZE_MAX / in.stride)
        throw std::invalid_argument("invalid span");
    auto bytes = std::make_unique<unsigned char[]>(size_t(in.count) * sizeof(T)); auto* out = reinterpret_cast<T*>(bytes.get());
    for (size_t i = 0; i < in.count; ++i) {
        T item; std::memcpy(&item, static_cast<const unsigned char*>(in.data) + i * in.stride, sizeof(item));
        if (item.h.size < sizeof(item) || item.h.size > in.stride || item.h.major != 1) throw std::invalid_argument("invalid span record");
        out[i] = copy(item); out[i].h = Header<T>();
    }
    arena.blocks.push_back(std::move(bytes)); return {out, in.count, sizeof(T), 1};
}
bool Null(MmsObjectRef target) { return !target.id.lo && !target.id.hi && !target.generation; }
struct Callback { unsigned& depth; explicit Callback(unsigned& n): depth(n) { ++depth; } ~Callback() { --depth; } };
template<class T> auto ByHandle(std::map<std::string, std::shared_ptr<T>>& records, MmsHandle h) {
    return std::find_if(records.begin(), records.end(), [h](const auto& x) { return x.second->handle == h; });
}
bool IsMenu(uint32_t kind) { return kind == MMS_UI_MENU || kind == MMS_UI_MENU_ITEM || kind == MMS_UI_SEPARATOR; }
MmsUiLayoutHintsV1 InitialHints() { MmsUiLayoutHintsV1 h{}; h.h = Header<MmsUiLayoutHintsV1>(); return h; }
MmsResult ValidateHints(const MmsUiLayoutHintsV1* h) {
    if (!Valid(h) || h->flow > 4 || h->columns > 4096 || h->align > 3 || h->overflow > 3 || h->flags & ~7u) return MMS_E_ARGUMENT;
    for (const auto* values : {h->minimum, h->preferred, h->maximum, h->grow, h->shrink, h->gap})
        for (int axis = 0; axis < 2; ++axis) if (!std::isfinite(values[axis]) || values[axis] < 0 || values[axis] > 32768) return MMS_E_ARGUMENT;
    for (float value : h->padding) if (!std::isfinite(value) || value < 0 || value > 32768) return MMS_E_ARGUMENT;
    for (int axis = 0; axis < 2; ++axis) if (h->maximum[axis] && h->maximum[axis] < h->minimum[axis]) return MMS_E_ARGUMENT;
    return MMS_OK;
}
bool MenuOverflowAllowed(const MmsUiElementV1& element, const MmsUiLayoutHintsV1& hints,
                         const std::map<std::string, ElementRecord>& tree) {
    if (hints.overflow != MMS_UI_OVERFLOW_MENU) return true;
    const auto root = std::string("mms.toolbar.main.extensions");
    if (String(element.id) == root) return element.kind == MMS_UI_TOOLBAR;
    if (element.kind != MMS_UI_BUTTON && element.kind != MMS_UI_SEPARATOR && element.kind != MMS_UI_GROUP) return false;
    auto parent = String(element.parentId);
    for (size_t depth = 0; depth <= tree.size(); ++depth) {
        const auto found = tree.find(parent);
        if (found == tree.end()) return false;
        if (parent == root) return found->second.desc.kind == MMS_UI_TOOLBAR;
        if (found->second.desc.kind != MMS_UI_GROUP) return false;
        parent = String(found->second.desc.parentId);
    }
    return false;
}
bool MenuOverflowAllowed(const ElementRecord& element, const std::map<std::string, ElementRecord>& tree) {
    return MenuOverflowAllowed(element.desc, element.defaultHints, tree) &&
        MenuOverflowAllowed(element.desc, element.effectiveHints, tree);
}
void CloneElement(ElementRecord& e) {
    auto arena = std::make_shared<Arena>(); auto& d = e.desc;
    d.id = arena->Copy(d.id); d.ownerPlugin = arena->Copy(d.ownerPlugin); d.label = arena->Copy(d.label);
    d.parentId = arena->Copy(d.parentId); d.commandId = arena->Copy(d.commandId);
    d.propertyId = arena->Copy(d.propertyId); d.surfaceId = arena->Copy(d.surfaceId);
    e.arena = std::move(arena);
}
void ResetElement(ElementRecord& e) {
    CloneElement(e); e.desc.parentId = e.arena->Copy(Text(e.defaultParent));
    e.visible = true; e.width = e.height = 0; e.key = e.modifiers = e.scope = 0;
    e.dockEdge = MMS_DOCK_NONE; e.dockOrder = 0; e.dockWeight = 0.0f;
    e.order = e.handle; e.userOrder = e.userHints = false; e.effectiveHints = e.defaultHints;
}
constexpr const char* hintNames[] = {"flow", "columns", "order", "flags", "minimumWidth", "minimumHeight",
    "preferredWidth", "preferredHeight", "maximumWidth", "maximumHeight", "growWidth", "growHeight",
    "shrinkWidth", "shrinkHeight", "gapX", "gapY", "paddingLeft", "paddingTop", "paddingRight", "paddingBottom", "align", "overflow"};
std::array<double, 22> HintValues(const MmsUiLayoutHintsV1& h) {
    return {double(h.flow), double(h.columns), double(h.order), double(h.flags), h.minimum[0], h.minimum[1],
        h.preferred[0], h.preferred[1], h.maximum[0], h.maximum[1], h.grow[0], h.grow[1], h.shrink[0], h.shrink[1],
        h.gap[0], h.gap[1], h.padding[0], h.padding[1], h.padding[2], h.padding[3], double(h.align), double(h.overflow)};
}
void SetHint(MmsUiLayoutHintsV1& h, size_t n, double value) {
    if (!std::isfinite(value) || (n < 4 || n >= 20 ? std::floor(value) != value : false))
        throw std::invalid_argument("layout hint number");
    double maximum = n == 0 ? 4 : n == 1 ? 4096 : n == 2 ? INT32_MAX : n == 3 ? 7 : n >= 20 ? 3 : 32768;
    if (value < (n == 2 ? double(INT32_MIN) : 0) || value > maximum) throw std::invalid_argument("layout hint range");
    switch (n) {
    case 0: h.flow = uint32_t(value); break; case 1: h.columns = uint32_t(value); break;
    case 2: h.order = int32_t(value); break; case 3: h.flags = uint32_t(value); break;
    case 20: h.align = uint32_t(value); break; case 21: h.overflow = uint32_t(value); break;
    default:
        if (n < 6) h.minimum[n - 4] = float(value); else if (n < 8) h.preferred[n - 6] = float(value);
        else if (n < 10) h.maximum[n - 8] = float(value); else if (n < 12) h.grow[n - 10] = float(value);
        else if (n < 14) h.shrink[n - 12] = float(value); else if (n < 16) h.gap[n - 14] = float(value);
        else h.padding[n - 16] = float(value);
    }
}
Json Object() { Json j; j.kind = Json::Object; return j; }
Json TextJson(std::string value) { Json j; j.kind = Json::StringValue; j.text = std::move(value); return j; }
Json NumberJson(double value) {
    char buffer[64]; const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::general, std::numeric_limits<double>::max_digits10);
    if (result.ec != std::errc{}) throw std::invalid_argument("layout number");
    Json j; j.kind = Json::Number; j.text.assign(buffer, result.ptr); return j;
}
double Number(const Json& j) {
    if (j.kind != Json::Number) throw std::invalid_argument("layout number");
    double value = 0; const auto result = std::from_chars(j.text.data(), j.text.data() + j.text.size(), value);
    if (result.ec != std::errc{} || result.ptr != j.text.data() + j.text.size() || !std::isfinite(value)) throw std::invalid_argument("layout number");
    return value;
}
const Json* Member(const Json& object, const char* key) {
    if (object.kind != Json::Object) throw std::invalid_argument("layout object");
    const auto found = object.object.find(key); return found == object.object.end() ? nullptr : &found->second;
}
void FieldsOnly(const Json& object, std::initializer_list<const char*> fields) {
    if (object.kind != Json::Object) throw std::invalid_argument("layout object");
    for (const auto& [key, value] : object.object)
        if (std::none_of(fields.begin(), fields.end(), [&](const char* field) { return key == field; })) throw std::invalid_argument("unknown layout field");
}
void WriteJson(std::string& out, const Json& j) {
    if (j.kind == Json::StringValue) {
        out += '"';
        for (unsigned char c : j.text) {
            if (c == '"' || c == '\\') { out += '\\'; out += char(c); }
            else if (c < 32) { constexpr char hex[] = "0123456789abcdef"; out += "\\u00"; out += hex[c >> 4]; out += hex[c & 15]; }
            else out += char(c);
        }
        out += '"';
    } else if (j.kind == Json::Object) {
        out += '{'; bool first = true;
        for (const auto& [key, value] : j.object) { if (!first) out += ','; first = false; WriteJson(out, TextJson(key)); out += ':'; WriteJson(out, value); }
        out += '}';
    } else if (j.kind == Json::Array) {
        out += '['; bool first = true;
        for (const auto& value : j.array) { if (!first) out += ','; first = false; WriteJson(out, value); } out += ']';
    } else out += j.kind == Json::Null ? "null" : j.text;
}
Json HintOverrides(const MmsUiLayoutHintsV1& effective, const MmsUiLayoutHintsV1& defaults, bool order) {
    auto result = Object(); const auto a = HintValues(effective), b = HintValues(defaults);
    for (size_t n = 0; n < a.size(); ++n) if (a[n] != b[n] && (n != 2 || !order)) result.object.emplace(hintNames[n], NumberJson(a[n]));
    return result;
}
MmsResult ApplyHintOverrides(MmsUiLayoutHintsV1& hints, const Json& overrides) {
    if (overrides.kind != Json::Object) return MMS_E_ARGUMENT;
    for (const auto& [key, value] : overrides.object) {
        const auto at = std::find(std::begin(hintNames), std::end(hintNames), key);
        if (at == std::end(hintNames)) return MMS_E_ARGUMENT;
        SetHint(hints, size_t(at - std::begin(hintNames)), Number(value));
    }
    return ValidateHints(&hints);
}
std::string PreferencesJson(const std::map<std::string, Json>& entries) {
    if (entries.size() > 4096) throw std::invalid_argument("layout preference count");
    Json root = Object(), list; list.kind = Json::Array;
    for (const auto& [id, entry] : entries) list.array.push_back(entry);
    root.object.emplace("schemaVersion", NumberJson(1)); root.object.emplace("elements", std::move(list));
    std::string result; WriteJson(result, root);
    // Keep writer output within the reader's byte, node and nesting bounds.
    Json::Parse(result); return result;
}
MmsResult PreferenceGraph(const std::map<std::string, Json>& entries) {
    std::set<std::tuple<uint32_t, uint32_t, uint32_t>> shortcuts;
    for (const auto& [id, p] : entries) {
        if (const auto* value = Member(p, "shortcut"))
            if (value->array[0].UInt() && !shortcuts.emplace(value->array[0].UInt(), value->array[1].UInt(), value->array[2].UInt()).second) return MMS_E_CONFLICT;
        std::set<std::string> visited{id}; auto at = &p;
        while (const auto* parent = Member(*at, "parent")) {
            const auto name = parent->String(); if (!visited.insert(name).second) return MMS_E_ARGUMENT;
            const auto next = entries.find(name); if (next == entries.end()) break; at = &next->second;
        }
    }
    return MMS_OK;
}
bool EqualValue(const MmsValue& a, const MmsValue& b) {
    if (a.type != b.type || a.components != b.components) return false;
    switch (a.type) {
    case MMS_VALUE_EMPTY: return true;
    case MMS_VALUE_BOOL: case MMS_VALUE_UINT: return a.value.unsignedValue == b.value.unsignedValue;
    case MMS_VALUE_INT: return a.value.signedValue == b.value.signedValue;
    case MMS_VALUE_NUMBER: return a.value.number == b.value.number;
    case MMS_VALUE_VECTOR: for (unsigned n = 0; n < a.components; ++n) if (a.value.vector[n] != b.value.vector[n]) return false; return true;
    case MMS_VALUE_TEXT: return String(a.value.text) == String(b.value.text);
    case MMS_VALUE_ID: return a.value.id.lo == b.value.id.lo && a.value.id.hi == b.value.id.hi;
    case MMS_VALUE_BYTES: return a.value.bytes.bytes == b.value.bytes.bytes && (!a.value.bytes.bytes || std::memcmp(a.value.bytes.data, b.value.bytes.data, size_t(a.value.bytes.bytes)) == 0);
    default: return false;
    }
}
bool Range(const MmsValue& value, const MmsValue& bound, bool lower) {
    if (bound.type == MMS_VALUE_EMPTY) return true;
    if (value.type != bound.type || value.components != bound.components) return false;
    switch (value.type) {
    case MMS_VALUE_INT: return lower ? value.value.signedValue >= bound.value.signedValue : value.value.signedValue <= bound.value.signedValue;
    case MMS_VALUE_UINT: case MMS_VALUE_BOOL: return lower ? value.value.unsignedValue >= bound.value.unsignedValue : value.value.unsignedValue <= bound.value.unsignedValue;
    case MMS_VALUE_NUMBER: return lower ? value.value.number >= bound.value.number : value.value.number <= bound.value.number;
    case MMS_VALUE_VECTOR:
        for (unsigned i = 0; i < value.components; ++i) if (lower ? value.value.vector[i] < bound.value.vector[i] : value.value.vector[i] > bound.value.vector[i]) return false;
        return true;
    default: return false;
    }
}
bool Fits(const MmsValue& value, uint32_t type, uint32_t components, const MmsValue& minimum, const MmsValue& maximum, MmsSpan choices) {
    if (value.type != type || value.components != components || !Range(value, minimum, true) || !Range(value, maximum, false)) return false;
    if (!choices.count) return true;
    for (size_t i = 0; i < choices.count; ++i) {
        const auto& choice = *reinterpret_cast<const MmsChoiceV1*>(static_cast<const unsigned char*>(choices.data) + choices.stride * i);
        if (EqualValue(value, choice.value)) return true;
    }
    return false;
}
MmsResult ValidateWritableProperty(const MmsPropertyInfoV1& info) {
    if (info.valueType == MMS_VALUE_VECTOR ? info.components < 1 || info.components > 4 : info.components != 0)
        return MMS_E_ARGUMENT;
    const auto validate = [&](const MmsValue& value, bool optional) -> MmsResult {
        if (value.type == MMS_VALUE_EMPTY)
            return optional && value.components == 0 ? MMS_OK : MMS_E_ARGUMENT;
        if (value.type != info.valueType || value.components != info.components) return MMS_E_ARGUMENT;
        UiPropertyValue copy;
        return UiPropertyValue::Copy(value, copy);
    };
    const bool numeric = info.valueType == MMS_VALUE_INT || info.valueType == MMS_VALUE_UINT ||
        info.valueType == MMS_VALUE_NUMBER || info.valueType == MMS_VALUE_VECTOR;
    if (!numeric && (info.minimum.type != MMS_VALUE_EMPTY || info.maximum.type != MMS_VALUE_EMPTY)) return MMS_E_ARGUMENT;
    if (const auto result = validate(info.minimum, true)) return result;
    if (const auto result = validate(info.maximum, true)) return result;
    if (info.minimum.type != MMS_VALUE_EMPTY && info.maximum.type != MMS_VALUE_EMPTY &&
        !Range(info.minimum, info.maximum, false)) return MMS_E_ARGUMENT;
    for (size_t i = 0; i < info.choices.count; ++i) {
        const auto& choice = *reinterpret_cast<const MmsChoiceV1*>(static_cast<const unsigned char*>(info.choices.data) + info.choices.stride * i);
        if (const auto result = validate(choice.value, false)) return result;
        if (!Fits(choice.value, info.valueType, info.components, info.minimum, info.maximum, {})) return MMS_E_ARGUMENT;
    }
    if (const auto result = validate(info.defaultValue, true)) return result;
    if (info.defaultValue.type != MMS_VALUE_EMPTY &&
        !Fits(info.defaultValue, info.valueType, info.components, info.minimum, info.maximum, info.choices)) return MMS_E_ARGUMENT;
    return MMS_OK;
}
bool SameArguments(MmsSpan a, MmsSpan b) {
    if (a.count != b.count) return false;
    for (size_t i = 0; i < a.count; ++i) {
        const auto& x = *reinterpret_cast<const MmsArgumentV1*>(static_cast<const unsigned char*>(a.data) + i * a.stride);
        const auto& y = *reinterpret_cast<const MmsArgumentV1*>(static_cast<const unsigned char*>(b.data) + i * b.stride);
        if (String(x.name) != String(y.name) || x.valueType != y.valueType || x.components != y.components) return false;
    }
    return true;
}
}
MmsString Arena::Copy(MmsString s) { strings.push_back(String(s)); return Text(strings.back()); }
MmsValue Arena::Copy(const MmsValue& v) {
    MmsValue r = v;
    if (v.type > MMS_VALUE_BYTES || (v.type == MMS_VALUE_VECTOR && (!v.components || v.components > 4))) throw std::invalid_argument("invalid value");
    if (v.type == MMS_VALUE_NUMBER && !std::isfinite(v.value.number)) throw std::invalid_argument("non-finite number");
    if (v.type == MMS_VALUE_VECTOR) for (unsigned n = 0; n < v.components; ++n) if (!std::isfinite(v.value.vector[n])) throw std::invalid_argument("non-finite vector");
    if (v.type == MMS_VALUE_BOOL && v.value.unsignedValue > 1) throw std::invalid_argument("invalid boolean");
    if (v.type == MMS_VALUE_TEXT) r.value.text = Copy(v.value.text);
    if (v.type == MMS_VALUE_BYTES) {
        if (v.value.bytes.bytes > 16 * 1024 * 1024 || (v.value.bytes.bytes && !v.value.bytes.data)) throw std::invalid_argument("invalid bytes");
        auto bytes = std::make_unique<unsigned char[]>(size_t(v.value.bytes.bytes));
        if (v.value.bytes.bytes) std::memcpy(bytes.get(), v.value.bytes.data, size_t(v.value.bytes.bytes));
        r.value.bytes.data = bytes.get(); blocks.push_back(std::move(bytes));
    }
    return r;
}
MmsSpan Arena::Choices(MmsSpan s) {
    return CopySpan<MmsChoiceV1>(*this, s, [&](auto c) { c.label = Copy(c.label); c.value = Copy(c.value); return c; });
}
MmsSpan Arena::Arguments(MmsSpan s) {
    std::set<std::string> names;
    return CopySpan<MmsArgumentV1>(*this, s, [&](auto a) {
        auto name = String(a.name);
        if (!ValidId(name) || !names.insert(name).second || a.valueType < MMS_VALUE_BOOL || a.valueType > MMS_VALUE_BYTES || a.reserved || a.flags > MMS_ARGUMENT_REQUIRED || a.components > 4)
            throw std::invalid_argument("invalid argument schema");
        a.name = Copy(a.name); a.defaultValue = Copy(a.defaultValue); a.minimum = Copy(a.minimum); a.maximum = Copy(a.maximum); a.choices = Choices(a.choices);
        for (size_t i = 0; i < a.choices.count; ++i) {
            const auto& choice = static_cast<const MmsChoiceV1*>(a.choices.data)[i];
            if (!Fits(choice.value, a.valueType, a.components, a.minimum, a.maximum, {})) throw std::invalid_argument("invalid choice");
        }
        if (a.defaultValue.type != MMS_VALUE_EMPTY && !Fits(a.defaultValue, a.valueType, a.components, a.minimum, a.maximum, a.choices)) throw std::invalid_argument("invalid default value");
        if (!(a.flags & MMS_ARGUMENT_REQUIRED) && a.defaultValue.type == MMS_VALUE_EMPTY) throw std::invalid_argument("optional argument needs default");
        return a;
    });
}
struct UiRegistry::Lease {
    const UiClient* owner = nullptr;
    unsigned kind = 0; // 1 snapshot, 2 value, 3 anchors, 4 layout
    Arena arena;
    std::vector<std::shared_ptr<CommandRecord>> commandOwners;
    std::vector<std::shared_ptr<PropertyRecord>> propertyOwners;
    std::vector<ElementRecord> elementOwners;
    std::vector<MmsCommandInfoV1> commands;
    std::vector<MmsPropertyInfoV1> properties;
    std::vector<MmsUiElementV1> elements;
    std::vector<MmsUiAnchorV1> anchors;
    std::vector<MmsUiLayoutItemV1> geometry;
};
struct UiRegistry::Layout {
    const UiClient* owner = nullptr;
    uint64_t revision;
    Arena arena; std::vector<MmsLayoutOpV1> operations;
    struct Hint { std::string id; uint64_t generation; MmsUiLayoutHintsV1 value; };
    std::vector<Hint> hints;
};
struct UiRegistry::View {
    std::shared_ptr<SurfaceRecord> surface;
    MmsHandle element = 0;
    uint64_t instance = 0;
    void* context = nullptr;
    HWND child = nullptr, parent = nullptr;
    MmsUiRectV1 bounds{};
    uint32_t dpi = 0;
    bool visible = false;
    // One subclass per mounted root. It observes destruction even between
    // region registrations, so an HWND reused by Windows is a new view.
    bool watching = false;
    bool hiding = false;
    RECT clientInParent{};
    bool ClientChanged() noexcept {
        RECT current{};
        if (!GetClientRect(child, &current)) return true;
        SetLastError(ERROR_SUCCESS);
        if (!MapWindowPoints(child, parent, reinterpret_cast<POINT*>(&current), 2) &&
            GetLastError() != ERROR_SUCCESS) return true;
        if (EqualRect(&current, &clientInParent)) return false;
        clientInParent = current;
        return true;
    }
    static LRESULT CALLBACK Window(HWND root, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
        auto& view = *reinterpret_cast<View*>(id);
        auto& registry = *reinterpret_cast<UiRegistry*>(data);
        if (msg == WM_NCDESTROY) {
            view.Unwatch();
            view.child = nullptr;
            registry.refresh_.InvalidateTarget(view.element);
            registry.input_->DetachPanel(root, view.instance);
            registry.RequestPresentation();
        } else {
            // A surface can consume WM_WINDOWPOSCHANGED without letting
            // DefWindowProc generate WM_MOVE or WM_SIZE.
            const bool position = msg == WM_WINDOWPOSCHANGED && lp;
            const bool hide = position && (reinterpret_cast<const WINDOWPOS*>(lp)->flags & SWP_HIDEWINDOW);
            const bool moved = position && view.ClientChanged();
            const bool request = (moved || hide) &&
                registry.refresh_.SuspendPanelGeometry(view.element, view.instance, hide && view.hiding && !moved);
            if (registry.input_->HasRegions() &&
                registry.input_->PanelMessage(root, view.element, view.instance, msg, wp, lp)) return 0;
            if (request) registry.RequestPresentation();
        }
        return DefSubclassProc(root, msg, wp, lp);
    }
    bool Watch(UiRegistry& registry) noexcept {
        ClientChanged();
        watching = SetWindowSubclass(child, Window, reinterpret_cast<UINT_PTR>(this),
                                     reinterpret_cast<DWORD_PTR>(&registry)) != FALSE;
        return watching;
    }
    void Unwatch() noexcept {
        if (watching) RemoveWindowSubclass(child, Window, reinterpret_cast<UINT_PTR>(this));
        watching = false;
    }
    ~View() { Unwatch(); }
};
void UiRegistry::PanelContainerChanged(HWND container) noexcept {
    // A moving scroll body changes both the origin and the input clip.
    // Its children need not receive any position notification themselves.
    bool request = false;
    for (const auto& [id, view] : views_) {
        if (view->child && IsChild(container, view->child))
            request |= refresh_.SuspendPanelGeometry(view->element, view->instance);
    }
    if (input_->Active()) input_->Validate();
    if (request) RequestPresentation();
}
struct UiRegistry::Preferences {
    std::map<std::string, Json> entries;
    std::string json = PreferencesJson(entries);
};
struct UiRegistry::StateProvider {
    MmsHandle handle = 0;
    uint64_t revision = 0;
    UiClient* owner = nullptr;
    MmsUiStateContentDescV1 desc{};
};
struct UiRegistry::StateBuilder {
    UiClient* owner = nullptr;
    uint32_t fields = 0;
    bool written = false;
    MmsResult failure = MMS_OK;
    std::shared_ptr<ButtonStateContent> candidate;
};
namespace {
constexpr uint32_t kStateTextFields = MMS_UI_STATE_LABEL | MMS_UI_STATE_DESCRIPTION | MMS_UI_STATE_DISABLED_REASON;
constexpr uint32_t kStateInputFields = MMS_UI_STATE_ENABLED | MMS_UI_STATE_READ_ONLY | MMS_UI_STATE_VISIBLE;
constexpr uint32_t kStateFields = kStateTextFields | kStateInputFields;
constexpr uint32_t kStateProviders = 128, kStateGlobalProviders = 4096;
constexpr uint64_t kStateFieldBytes = 4096, kStateOwnerBytes = 1024 * 1024, kStateGlobalBytes = 8 * 1024 * 1024;
bool StateReserve(std::atomic<uint64_t>& value, uint64_t amount, uint64_t maximum) noexcept {
    auto previous = value.load();
    do { if (previous > maximum || amount > maximum - previous) return false; }
    while (!value.compare_exchange_weak(previous, previous + amount));
    return true;
}
MmsResult StateCharge(const std::shared_ptr<ButtonStateContent>& value,
    const std::shared_ptr<StateContentBudget>& owner, const std::shared_ptr<StateContentBudget>& global) {
    value->help = value->description;
    if (!value->disabledReason.empty()) {
        if (!value->help.empty()) value->help += L"\n";
        value->help += value->disabledReason;
    }
    const uint64_t bytes = sizeof(ButtonStateContent) + sizeof(wchar_t) *
        (value->label.capacity() + value->description.capacity() + value->disabledReason.capacity() + value->help.capacity() + 4);
    value->owner = owner; value->global = global;
    if (!StateReserve(owner->bytes, bytes, kStateOwnerBytes)) return MMS_E_BUSY;
    if (!StateReserve(global->bytes, bytes, kStateGlobalBytes)) { owner->bytes.fetch_sub(bytes); return MMS_E_BUSY; }
    value->charge = bytes; return MMS_OK;
}
std::wstring StateText(MmsString text) {
    if (text.bytes > kStateFieldBytes) throw std::invalid_argument("state content string quota");
    return Wide(String(text));
}
std::wstring LegacyStateText(MmsString text) {
    // Existing commands were allowed larger reasons, and STATE previously
    // ignored them. Bound their optional display without rejecting old state.
    if (!text.data || !text.bytes || text.bytes > 1024 * 1024) return {};
    size_t count = size_t(std::min(text.bytes, kStateFieldBytes));
    while (count && count < text.bytes && (static_cast<unsigned char>(text.data[count]) & 0xc0) == 0x80) --count;
    if (std::memchr(text.data, 0, count) || (count && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data, int(count), nullptr, 0))) return {};
    return Wide(std::string_view(text.data, count));
}
bool StateSameRef(const MmsUiTargetRefV1& a, const MmsUiTargetRefV1& b) noexcept {
    return a.element == b.element && a.instanceGeneration == b.instanceGeneration && a.projectEpoch == b.projectEpoch;
}
}
UiRegistry::UiRegistry(std::function<void()> change, std::function<void(UiClient&, MmsResult)> finished):
    commandFinished_(std::move(finished)), refresh_(*this), preferences_(std::make_unique<Preferences>()), changed_(std::move(change)) {
    for (const auto& [id, label, kind] : {std::tuple<const char*, const char*, uint32_t>{"mms.menu.plugins", "插件", MMS_UI_MENU}, {"mms.toolbar.main.extensions", "插件工具栏", MMS_UI_TOOLBAR}, {"mms.workspace.tabs.extensions", "插件工作区", MMS_UI_GROUP}, {"mms.properties.main.extensions", "属性区扩展", MMS_UI_TOOLBAR}, {"mms.sidebar.left.extensions", "左侧扩展", MMS_UI_TOOLBAR}, {"mms.sidebar.right.extensions", "右侧扩展", MMS_UI_TOOLBAR}}) {
        ElementRecord e; e.handle = next_++; e.arena = std::make_shared<Arena>(); e.desc.h = Header<MmsUiElementV1>();
        e.desc.id = e.arena->Copy(Text(id)); e.desc.ownerPlugin = e.arena->Copy(Text("mms")); e.desc.label = e.arena->Copy(Text(label));
        e.desc.kind = kind; e.desc.capabilities = MMS_UI_CONTAINER | (kind == MMS_UI_MENU ? 0 : MMS_UI_LAYOUT); e.desc.generation = generation_++;
        e.defaultHints = e.effectiveHints = InitialHints(); elements.emplace(id, std::move(e));
    }
    catalog_ = std::make_unique<UiCatalog>(*this);
    input_ = std::make_unique<UiInputRouter>(*this);
    paint_ = std::make_unique<UiPaintLayers>(*this);
}
UiRegistry::~UiRegistry() = default;
void UiRegistry::RecordLayoutHistory(const std::string& before) {
    if (before.empty()) return;
    layoutUndo_.push_back(before);
    while (layoutUndo_.size() > 32) layoutUndo_.pop_front();
    layoutRedo_.clear();
}
MmsResult UiRegistry::LayoutHistoryInfo(MmsUiLayoutHistoryInfoV1& out) const {
    out = {};
    out.h = Header<MmsUiLayoutHistoryInfoV1>();
    out.canUndo = layoutUndo_.empty() ? 0 : 1;
    out.canRedo = layoutRedo_.empty() ? 0 : 1;
    out.undoDepth = static_cast<uint32_t>(layoutUndo_.size());
    out.redoDepth = static_cast<uint32_t>(layoutRedo_.size());
    out.preferencesRevision = preferencesRevision_;
    return MMS_OK;
}
MmsResult UiRegistry::UndoLayout() {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (callbackDepth_) return MMS_E_BUSY;
    if (layoutUndo_.empty()) return MMS_E_NOT_READY;
    return ImportPreferencesImpl(layoutUndo_.back(), LayoutHistoryTransfer::Undo);
}
MmsResult UiRegistry::RedoLayout() {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (callbackDepth_) return MMS_E_BUSY;
    if (layoutRedo_.empty()) return MMS_E_NOT_READY;
    return ImportPreferencesImpl(layoutRedo_.back(), LayoutHistoryTransfer::Redo);
}
std::string UiRegistry::ExportPreferences() const {
    if (GetCurrentThreadId() != thread_) throw std::invalid_argument("layout preferences thread");
    return preferences_->json;
}
MmsResult UiRegistry::MergePreferences(std::map<std::string, ElementRecord>& tree,
    const std::map<std::string, Json>& entries, uint64_t& next, bool strict) const {
    for (auto it = tree.begin(); it != tree.end();) {
        if (it->second.layoutGroup) it = tree.erase(it);
        else { if (String(it->second.desc.ownerPlugin) != "mms") ResetElement(it->second); ++it; }
    }
    // Groups carry no plugin pointers. Their UI remains usable even if the
    // layout editor that created them is not installed in this session.
    std::set<std::string> pending;
    for (const auto& [id, entry] : entries) if (Member(entry, "groupLabel")) pending.insert(id);
    for (size_t pass = 0; pass <= entries.size() && !pending.empty(); ++pass) {
        bool progress = false;
        for (auto it = pending.begin(); it != pending.end();) {
            const auto& p = entries.at(*it); const auto parent = p.At("parent").String();
            if (!tree.count(parent)) { ++it; continue; }
            if (tree.count(*it) || commands.count(*it) || properties.count(*it) || surfaces.count(*it)) {
                if (strict) return MMS_E_CONFLICT; it = pending.erase(it); continue;
            }
            ElementRecord e; auto old = elements.find(*it);
            e.handle = old != elements.end() && old->second.layoutGroup ? old->second.handle : next++;
            e.arena = std::make_shared<Arena>(); e.layoutGroup = true;
            e.desc.h = Header<MmsUiElementV1>(); e.desc.kind = MMS_UI_GROUP;
            e.desc.capabilities = MMS_UI_MOVE | MMS_UI_HIDE | MMS_UI_RESIZE | MMS_UI_CONTAINER | MMS_UI_LAYOUT;
            e.desc.id = e.arena->Copy(Text(*it)); e.desc.ownerPlugin = e.arena->Copy(Text(p.At("owner").String()));
            e.desc.parentId = e.arena->Copy(Text(parent)); e.desc.label = e.arena->Copy(Text(p.At("groupLabel").String()));
            e.defaultParent = parent; e.defaultHints = e.effectiveHints = InitialHints(); e.order = e.handle;
            if (!Allowed(e.desc, tree)) { if (strict) return MMS_E_ARGUMENT; it = pending.erase(it); continue; }
            tree.emplace(*it, std::move(e)); it = pending.erase(it); progress = true;
        }
        if (!progress) break;
    }
    for (auto& [id, e] : tree) if (String(e.desc.ownerPlugin) != "mms" && !tree.count(String(e.desc.parentId))) {
        const char* anchor = IsMenu(e.desc.kind) ? "mms.menu.plugins" : e.desc.kind == MMS_UI_PANEL ? "mms.workspace.tabs.extensions" : "mms.toolbar.main.extensions";
        e.desc.parentId = e.arena->Copy(Text(anchor));
    }
    for (const auto& [id, p] : entries) {
        auto found = tree.find(id); if (found == tree.end()) continue;
        auto& e = found->second;
        if (e.nativeObserved) { if (strict) return MMS_E_UNSUPPORTED; continue; }
        if (String(e.desc.ownerPlugin) != p.At("owner").String() || e.desc.kind != p.At("kind").UInt()) {
            if (strict) return MMS_E_ARGUMENT; continue;
        }
        auto candidate = e; CloneElement(candidate);
        const auto apply = [&]() -> MmsResult {
            auto& d = candidate.desc;
            if (const auto* value = Member(p, "parent")) {
                if (!(d.capabilities & MMS_UI_MOVE)) return MMS_E_UNSUPPORTED;
                const auto parent = value->String();
                if (tree.count(parent)) d.parentId = candidate.arena->Copy(Text(parent));
            }
            if (const auto* value = Member(p, "order")) {
                // MOVE reindexes every sibling, including siblings without
                // MOVE. This ordinal records that relative placement; only
                // an explicit parent change needs the target's MOVE flag.
                candidate.order = value->UInt(); candidate.userOrder = true;
                candidate.effectiveHints.order = int32_t(candidate.order);
            }
            if (const auto* value = Member(p, "visible")) {
                if (!(d.capabilities & MMS_UI_HIDE)) return MMS_E_UNSUPPORTED;
                candidate.visible = value->text == "true";
            }
            if (const auto* value = Member(p, "hints")) {
                if (!(d.capabilities & MMS_UI_LAYOUT)) return MMS_E_UNSUPPORTED;
                const auto result = ApplyHintOverrides(candidate.effectiveHints, *value); if (result) return result;
                candidate.userHints = !value->object.empty();
            }
            if (const auto* value = Member(p, "size")) {
                if (!(d.capabilities & MMS_UI_RESIZE)) return MMS_E_UNSUPPORTED;
                candidate.width = float(Number(value->array[0])); candidate.height = float(Number(value->array[1]));
                if (candidate.width < candidate.effectiveHints.minimum[0] || candidate.height < candidate.effectiveHints.minimum[1]) return MMS_E_ARGUMENT;
            }
            if (const auto* value = Member(p, "shortcut")) {
                if (!(d.capabilities & MMS_UI_SHORTCUT) || !d.commandId.bytes) return MMS_E_UNSUPPORTED;
                candidate.key = value->array[0].UInt(); candidate.modifiers = value->array[1].UInt(); candidate.scope = value->array[2].UInt();
            }
            if (const auto* value = Member(p, "dock")) {
                if (!(d.capabilities & MMS_UI_DOCK)) return MMS_E_UNSUPPORTED;
                candidate.dockEdge = value->array[0].UInt();
                candidate.dockOrder = value->array[1].UInt();
                candidate.dockWeight = float(Number(value->array[2]));
            }
            return MMS_OK;
        };
        const auto result = apply(); if (result) { if (strict) return result; continue; }
        e = std::move(candidate);
    }
    std::set<std::tuple<uint32_t, uint32_t, uint32_t>> shortcuts;
    for (auto& [id, e] : tree) {
        if ((String(e.desc.ownerPlugin) != "mms" || e.layoutGroup) && !Allowed(e.desc, tree)) {
            if (strict) return MMS_E_ARGUMENT;
            CloneElement(e); e.desc.parentId = e.arena->Copy(Text(e.defaultParent));
            if (!Allowed(e.desc, tree)) e.desc.parentId = e.arena->Copy(Text(IsMenu(e.desc.kind) ? "mms.menu.plugins" : e.desc.kind == MMS_UI_PANEL ? "mms.workspace.tabs.extensions" : "mms.toolbar.main.extensions"));
        }
        if (e.key && !shortcuts.emplace(e.key, e.modifiers, e.scope).second) {
            if (strict) return MMS_E_CONFLICT; e.key = e.modifiers = e.scope = 0;
        }
    }
    // Restore invalid ancestor mounts first. A child may sort before its
    // group; checking overflow in the loop above would discard its otherwise
    // valid preference before the parent has returned to the toolbar.
    for (auto& [id, e] : tree) if (!MenuOverflowAllowed(e, tree)) {
        if (strict) return MMS_E_UNSUPPORTED;
        // Keep unresolved saved entries while using a supported runtime mount.
        if (!MenuOverflowAllowed(e.desc, e.defaultHints, tree)) {
            CloneElement(e); e.desc.parentId = e.arena->Copy(Text(e.defaultParent));
        }
        if (!MenuOverflowAllowed(e.desc, e.effectiveHints, tree)) e.effectiveHints.overflow = e.defaultHints.overflow;
        if (!MenuOverflowAllowed(e, tree)) return MMS_E_UNSUPPORTED;
    }
    return MMS_OK;
}
std::unique_ptr<UiRegistry::Preferences> UiRegistry::CapturePreferences(
    const std::map<std::string, ElementRecord>& tree, const std::map<std::string, Json>& retained) const {
    auto result = std::make_unique<Preferences>(); result->entries = retained;
    for (const auto& [id, e] : tree) {
        if (e.nativeObserved) { result->entries.erase(id); continue; }
        if (String(e.desc.ownerPlugin) == "mms" && !e.layoutGroup) continue;
        const auto previous = retained.find(id);
        if (previous != retained.end() && (previous->second.At("kind").UInt() != e.desc.kind || previous->second.At("owner").String() != String(e.desc.ownerPlugin))) continue;
        Json p = Object(); p.object.emplace("id", TextJson(id)); p.object.emplace("owner", TextJson(String(e.desc.ownerPlugin)));
        p.object.emplace("kind", NumberJson(e.desc.kind));
        if (e.layoutGroup) p.object.emplace("groupLabel", TextJson(String(e.desc.label)));
        if (e.layoutGroup || String(e.desc.parentId) != e.defaultParent) p.object.emplace("parent", TextJson(String(e.desc.parentId)));
        if (!Member(p, "parent") && previous != retained.end())
            if (const auto* parent = Member(previous->second, "parent"))
                if (!tree.count(parent->String())) p.object.emplace("parent", *parent);
        if (e.userOrder) p.object.emplace("order", NumberJson(double(e.order)));
        if (!e.visible) { Json visible; visible.kind = Json::Boolean; visible.text = "false"; p.object.emplace("visible", std::move(visible)); }
        if (e.width || e.height) { Json size; size.kind = Json::Array; size.array = {NumberJson(e.width), NumberJson(e.height)}; p.object.emplace("size", std::move(size)); }
        if (e.key || e.modifiers || e.scope) { Json shortcut; shortcut.kind = Json::Array; shortcut.array = {NumberJson(e.key), NumberJson(e.modifiers), NumberJson(e.scope)}; p.object.emplace("shortcut", std::move(shortcut)); }
        if (e.dockEdge != MMS_DOCK_NONE || e.dockOrder || e.dockWeight != 0.0f) { Json dock; dock.kind = Json::Array; dock.array = {NumberJson(e.dockEdge), NumberJson(e.dockOrder), NumberJson(e.dockWeight)}; p.object.emplace("dock", std::move(dock)); }
        if (e.userHints) { auto hints = HintOverrides(e.effectiveHints, e.defaultHints, e.userOrder); if (!hints.object.empty()) p.object.emplace("hints", std::move(hints)); }
        if (p.object.size() > 3) result->entries[id] = std::move(p); else result->entries.erase(id);
    }
    result->json = PreferencesJson(result->entries); return result;
}
MmsResult UiRegistry::ImportPreferences(std::string_view source) {
    return ImportPreferencesImpl(source, LayoutHistoryTransfer::None, false);
}
MmsResult UiRegistry::ValidatePreferences(std::string_view source) {
    return ImportPreferencesImpl(source, LayoutHistoryTransfer::None, true);
}
MmsResult UiRegistry::ImportPreferencesImpl(std::string_view source, LayoutHistoryTransfer transfer, bool dryRun) {
    return Boundary([&]() -> MmsResult {
        if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
        if (callbackDepth_) return MMS_E_BUSY;
        auto document = Json::Parse(source); FieldsOnly(document, {"schemaVersion", "elements"});
        if (document.At("schemaVersion").UInt() != 1) return MMS_E_VERSION;
        auto candidate = std::make_unique<Preferences>();
        const auto& list = document.At("elements").Items(); if (list.size() > 4096) return MMS_E_ARGUMENT;
        std::set<std::tuple<uint32_t, uint32_t, uint32_t>> shortcuts;
        for (auto p : list) {
            FieldsOnly(p, {"id", "owner", "kind", "groupLabel", "parent", "order", "visible", "size", "shortcut", "dock", "hints"});
            const auto id = p.At("id").String(), owner = p.At("owner").String(); const auto kind = p.At("kind").UInt();
            const bool group = Member(p, "groupLabel") != nullptr;
            if (!ValidId(id) || !ValidId(owner) || id.rfind(owner + ".", 0) != 0 || (owner == "mms" && !group) || kind < MMS_UI_MENU || kind > MMS_UI_GROUP) return MMS_E_ARGUMENT;
            if (group && (kind != MMS_UI_GROUP || p.At("groupLabel").String().size() > 4096 || !Member(p, "parent"))) return MMS_E_ARGUMENT;
            if (const auto* v = Member(p, "parent")) if (!ValidId(v->String()) || v->String() == id) return MMS_E_ARGUMENT;
            if (const auto* v = Member(p, "order")) if (!v->UInt() || v->UInt() > INT32_MAX) return MMS_E_ARGUMENT;
            if (const auto* v = Member(p, "visible")) if (v->kind != Json::Boolean) return MMS_E_ARGUMENT;
            if (const auto* v = Member(p, "size")) {
                if (v->Items().size() != 2) return MMS_E_ARGUMENT;
                for (const auto& number : v->array) if (Number(number) <= 0 || Number(number) > 32768) return MMS_E_ARGUMENT;
            }
            if (const auto* v = Member(p, "shortcut")) {
                if (v->Items().size() != 3 || v->array[0].UInt() > 255 || v->array[1].UInt() > 7 || v->array[2].UInt() > 1) return MMS_E_ARGUMENT;
                if (v->array[0].UInt() && !shortcuts.emplace(v->array[0].UInt(), v->array[1].UInt(), v->array[2].UInt()).second) return MMS_E_CONFLICT;
            }
            if (const auto* v = Member(p, "dock")) {
                if (v->Items().size() != 3 || v->array[0].UInt() > MMS_DOCK_BOTTOM || v->array[1].UInt() > uint32_t(INT32_MAX)) return MMS_E_ARGUMENT;
                const double weight = Number(v->array[2]);
                if (!std::isfinite(weight) || weight < 0.0 || weight > 1000.0) return MMS_E_ARGUMENT;
            }
            if (const auto* v = Member(p, "hints")) {
                auto hints = InitialHints(); const auto result = ApplyHintOverrides(hints, *v); if (result) return result;
                if (Member(p, "order") && Member(*v, "order")) return MMS_E_ARGUMENT;
            }
            if (!candidate->entries.emplace(id, std::move(p)).second) return MMS_E_CONFLICT;
        }
        // Validate dormant parent graphs too, before any of those plugins load.
        if (const auto result = PreferenceGraph(candidate->entries)) return result;
        auto tree = elements; auto next = next_; const auto result = MergePreferences(tree, candidate->entries, next, true); if (result) return result;
        if (dryRun) return MMS_OK;
        candidate->json = PreferencesJson(candidate->entries);
        const bool changed = candidate->json != preferences_->json;
        // Reserve the inverse before publishing. No callbacks or potentially
        // throwing work may separate this transfer from the preference swap.
        // Changed observers then see matching preferences and history, and may
        // reenter without invalidating an outer operation's pending stack edit.
        if (transfer != LayoutHistoryTransfer::None) {
            auto& from = transfer == LayoutHistoryTransfer::Undo ? layoutUndo_ : layoutRedo_;
            auto& to = transfer == LayoutHistoryTransfer::Undo ? layoutRedo_ : layoutUndo_;
            to.push_back(preferences_->json);
            while (to.size() > 32) to.pop_front();
            from.pop_back();
        }
        RevokeAllLayoutPreviews();
        for (auto& [id, e] : tree) if (!e.nativeObserved) e.desc.generation = generation_++;
        elements.swap(tree); preferences_.swap(candidate); next_ = next;
        if (changed) ++preferencesRevision_;
        Changed(); return MMS_OK;
    });
}
MmsResult UiRegistry::Check(UiClient& c, bool mutate) const {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (mutate && (callbackDepth_ || c.stopping)) return c.stopping ? MMS_E_NOT_READY : MMS_E_BUSY;
    return MMS_OK;
}
bool UiRegistry::Own(UiClient& c, MmsString id, MmsString owner) const {
    const auto s = String(id);
    // Reserved for host-owned observations even for an internal UiClient.
    return ValidId(s) && s != "mms.catalog" && s.rfind("mms.catalog.", 0) != 0 &&
        String(owner) == c.id && s.rfind(c.id + ".", 0) == 0;
}
bool UiRegistry::Exists(const std::string& id) const { return commands.count(id) || elements.count(id) || properties.count(id) || surfaces.count(id); }
void UiRegistry::Changed() { ++revision_; refresh_.SyncTopology(); if (changed_) try { changed_(); } catch (...) {} }
void UiRegistry::RequestPresentation() noexcept { if (changed_) try { changed_(); } catch (...) {} }
MmsResult UiRegistry::Command(UiClient& c, const MmsCommandDescV1* input, MmsHandle* out, MmsHandle replace) {
    auto check = Check(c, true); if (check) return check;
    if (!input || input->info.h.size < sizeof(*input) || input->info.h.major != 1 || input->info.h.minor != 0 || !out || !Own(c, input->info.id, input->info.ownerPlugin) ||
        !input->getState || !input->invoke || input->info.reserved || (input->info.flags & ~7u)) return MMS_E_ARGUMENT;
    if (input->info.flags & (MMS_COMMAND_EDIT | MMS_COMMAND_OBJECT)) return MMS_E_NOT_READY;
    if ((input->info.flags & MMS_COMMAND_INVOKE_ONLY) && input->info.arguments.count) return MMS_E_ARGUMENT;
    const auto id = String(input->info.id); auto found = commands.find(id);
    if (replace ? found == commands.end() || found->second->handle != replace : Exists(id)) return replace ? MMS_E_NOT_FOUND : MMS_E_CONFLICT;
    if (replace && found->second->owner != &c) return MMS_E_ARGUMENT;
    auto r = std::make_shared<CommandRecord>(); r->owner = &c; r->handle = replace ? replace : next_++; r->arena = std::make_shared<Arena>(); r->desc = *input;
    auto& d = r->desc.info; d.h = Header<MmsCommandDescV1>();
    d.id = r->arena->Copy(d.id); d.ownerPlugin = r->arena->Copy(d.ownerPlugin); d.label = r->arena->Copy(d.label); d.description = r->arena->Copy(d.description); d.arguments = r->arena->Arguments(d.arguments);
    if (replace && (found->second->desc.context != input->context || !SameArguments(found->second->desc.info.arguments, d.arguments))) return MMS_E_ARGUMENT;
    commands[id] = r; *out = r->handle; Changed(); return MMS_OK;
}
bool UiRegistry::Allowed(const MmsUiElementV1& e, const std::map<std::string, ElementRecord>& tree) const {
    auto p = tree.find(String(e.parentId)); if (p == tree.end() || !(p->second.desc.capabilities & MMS_UI_CONTAINER)) return false;
    std::set<std::string> visited{String(e.id)};
    while (p != tree.end()) {
        auto id = p->first; if (!visited.insert(id).second) return false;
        if (id == "mms.menu.plugins") return IsMenu(e.kind);
        if (NativeControlAnchor(id)) return e.kind == MMS_UI_BUTTON || e.kind == MMS_UI_SEPARATOR || e.kind == MMS_UI_GROUP || e.kind == MMS_UI_INPUT;
        if (id == "mms.workspace.tabs.extensions") return e.kind == MMS_UI_PANEL;
        if (p->second.desc.kind != MMS_UI_MENU && p->second.desc.kind != MMS_UI_GROUP) return false;
        p = tree.find(String(p->second.desc.parentId));
    }
    return false;
}
MmsResult UiRegistry::Element(UiClient& c, const MmsUiElementV1* input, MmsHandle* out, MmsHandle replace) {
    auto check = Check(c, true); if (check) return check;
    if (!Valid(input) || !out || !Own(c, input->id, input->ownerPlugin) || input->kind < MMS_UI_MENU || input->kind > MMS_UI_GROUP || (input->capabilities & ~127u)) return MMS_E_ARGUMENT;
    if (input->kind == MMS_UI_INPUT) {
        if (!input->propertyId.bytes || input->commandId.bytes || input->surfaceId.bytes ||
            (input->capabilities & (MMS_UI_SHORTCUT | MMS_UI_CONTAINER))) return MMS_E_ARGUMENT;
        const auto property = properties.find(String(input->propertyId));
        if (property == properties.end()) return MMS_E_NOT_FOUND;
        if (property->second->owner != &c) return MMS_E_ARGUMENT;
        const auto& info = property->second->desc.info;
        if (info.valueType == MMS_VALUE_VECTOR ? info.components < 1 || info.components > 4 : info.components != 0)
            return MMS_E_ARGUMENT;
    } else if (input->propertyId.bytes) return MMS_E_NOT_READY;
    if (input->kind == MMS_UI_PANEL) {
        auto surface = surfaces.find(String(input->surfaceId));
        if (surface == surfaces.end()) return MMS_E_NOT_FOUND;
        if (surface->second->owner != &c) return MMS_E_ARGUMENT;
        if (!(surface->second->desc.flags & MMS_SURFACE_MULTIPLE_VIEWS))
            for (const auto& [id, e] : elements) if (e.handle != replace && String(e.desc.surfaceId) == surface->first) return MMS_E_BUSY;
    } else if (input->surfaceId.bytes) return MMS_E_ARGUMENT;
    if ((input->kind == MMS_UI_MENU || input->kind == MMS_UI_GROUP) != !!(input->capabilities & MMS_UI_CONTAINER)) return MMS_E_ARGUMENT;
    if ((input->capabilities & MMS_UI_DOCK) && (input->kind == MMS_UI_MENU || input->kind == MMS_UI_MENU_ITEM)) return MMS_E_UNSUPPORTED;
    if ((input->capabilities & MMS_UI_LAYOUT) && (input->kind == MMS_UI_MENU || input->kind == MMS_UI_MENU_ITEM)) return MMS_E_UNSUPPORTED;
    const auto id = String(input->id); auto old = elements.find(id);
    if (replace ? old == elements.end() || old->second.handle != replace : Exists(id)) return replace ? MMS_E_NOT_FOUND : MMS_E_CONFLICT;
    if (replace && old->second.owner != &c) return MMS_E_ARGUMENT;
    if ((input->kind == MMS_UI_BUTTON || input->kind == MMS_UI_MENU_ITEM) && !commands.count(String(input->commandId))) return MMS_E_NOT_FOUND;
    if (!Allowed(*input, elements)) return MMS_E_ARGUMENT;
    ElementRecord r; if (replace) r = old->second;
    r.owner = &c;
    r.handle = replace ? replace : next_++; r.arena = std::make_shared<Arena>(); r.desc = *input; r.desc.h = Header<MmsUiElementV1>();
    auto& d = r.desc; d.id = r.arena->Copy(d.id); d.ownerPlugin = r.arena->Copy(d.ownerPlugin); d.parentId = r.arena->Copy(d.parentId); d.label = r.arena->Copy(d.label);
    d.commandId = r.arena->Copy(d.commandId); d.propertyId = r.arena->Copy(d.propertyId); d.surfaceId = r.arena->Copy(d.surfaceId); d.generation = generation_++;
    r.defaultParent = String(d.parentId); if (!replace) { r.order = r.handle; r.defaultHints = InitialHints(); r.defaultHints.order = int32_t(r.order); r.effectiveHints = r.defaultHints; }
    auto tree = elements; tree[id] = std::move(r); auto next = next_;
    if (!MenuOverflowAllowed(tree.at(id), tree)) return MMS_E_UNSUPPORTED;
    auto merged = MergePreferences(tree, preferences_->entries, next, false); if (merged) return merged;
    for (auto& [key, element] : tree) if (!element.nativeObserved) element.desc.generation = generation_++;
    // Descriptor replacement keeps its handle, so invalidate dependent previews
    // explicitly. Rebuilding storage for unchanged registrations is not replacement.
    if (replace) { RevokeLayoutPreviewFields(replace, 15, MMS_LAYOUT_SESSION_TARGET_CHANGED); ForgetStateContent(replace); refresh_.InvalidateTarget(replace); DestroyView(id); }
    ReconcileLayoutPreviews(tree);
    elements.swap(tree); next_ = next; *out = elements[id].handle; Changed(); return MMS_OK;
}
MmsResult UiRegistry::Property(UiClient& c, const MmsPropertyDescV1* input, MmsHandle* out, MmsHandle replace) {
    auto check = Check(c, true); if (check) return check;
    if (!input || input->info.h.size < sizeof(*input) || input->info.h.major != 1 || input->info.h.minor != 0 || !out || !Own(c, input->info.id, input->info.ownerPlugin) ||
        !input->read || !input->releaseValue || input->info.reserved || input->info.flags & ~15u || input->info.valueType < 1 || input->info.valueType > 8 || input->info.components > 4) return MMS_E_ARGUMENT;
    if (input->info.flags & (MMS_PROPERTY_OBJECT | MMS_PROPERTY_ANIMATABLE)) return MMS_E_NOT_READY;
    const bool writable = !(input->info.flags & MMS_PROPERTY_READ_ONLY);
    if (writable && (!(input->info.flags & MMS_PROPERTY_UNDOABLE) || !input->stage)) return MMS_E_NOT_READY;
    const auto id = String(input->info.id); auto found = properties.find(id);
    if (replace ? found == properties.end() || found->second->handle != replace : Exists(id)) return replace ? MMS_E_NOT_FOUND : MMS_E_CONFLICT;
    if (replace && found->second->owner != &c) return MMS_E_ARGUMENT;
    if (nextPropertyGeneration_ == UINT64_MAX) return MMS_E_BUSY;
    auto r = std::make_shared<PropertyRecord>(); r->owner = &c; r->handle = replace ? replace : next_++; r->arena = std::make_shared<Arena>(); r->desc = *input;
    r->registrationGeneration = nextPropertyGeneration_;
    auto& d = r->desc.info; d.h = Header<MmsPropertyDescV1>(); d.id = r->arena->Copy(d.id); d.ownerPlugin = r->arena->Copy(d.ownerPlugin); d.label = r->arena->Copy(d.label); d.unit = r->arena->Copy(d.unit);
    d.defaultValue = r->arena->Copy(d.defaultValue); d.minimum = r->arena->Copy(d.minimum); d.maximum = r->arena->Copy(d.maximum); d.choices = r->arena->Choices(d.choices);
    if (writable) if (const auto result = ValidateWritableProperty(d)) return result;
    if (replace && (found->second->desc.context != input->context || found->second->desc.info.valueType != d.valueType || found->second->desc.info.components != d.components)) return MMS_E_ARGUMENT;
    properties[id] = r; ++nextPropertyGeneration_;
    if (replace) refresh_.PropertyRefresh().InvalidateProperty(replace);
    *out = r->handle; Changed(); return MMS_OK;
}
MmsResult UiRegistry::Remove(UiClient& c, MmsHandle handle) {
    auto check = Check(c); if (check) return check; if (callbackDepth_) return MMS_E_BUSY;
    for (auto it = elements.begin(); it != elements.end(); ++it) if (it->second.handle == handle) {
        if (it->second.nativeObserved) return MMS_E_UNSUPPORTED;
        if (it->second.owner != &c) return MMS_E_ARGUMENT;
        for (const auto& [id, e] : elements) if (!e.nativeObserved && String(e.desc.parentId) == it->first) return MMS_E_BUSY;
        RevokeLayoutPreviewFields(handle, 15, MMS_LAYOUT_SESSION_TARGET_CHANGED);
        ReconcileParentPreviews(elements);
        ForgetStateContent(handle); refresh_.InvalidateTarget(handle);
        DestroyView(it->first);
        elements.erase(it); Changed(); return MMS_OK;
    }
    auto command = ByHandle(commands, handle);
    if (command != commands.end()) {
        if (command->second->owner != &c) return MMS_E_ARGUMENT;
        for (const auto& [id, e] : elements) if (String(e.desc.commandId) == command->first) return MMS_E_BUSY;
        commands.erase(command); Changed(); return MMS_OK;
    }
    auto property = ByHandle(properties, handle);
    if (property != properties.end()) {
        if (property->second->owner != &c) return MMS_E_ARGUMENT;
        for (const auto& [id, e] : elements) if (String(e.desc.propertyId) == property->first) return MMS_E_BUSY;
        refresh_.PropertyRefresh().InvalidateProperty(handle);
        properties.erase(property); Changed(); return MMS_OK;
    }
    return MMS_E_NOT_FOUND;
}
MmsResult UiRegistry::Snapshot(UiClient& c, uint32_t flags, MmsUiSnapshotV1* out) {
    auto check = Check(c); if (check) return check; if (!Valid(out) || flags) return MMS_E_ARGUMENT;
    auto lease = std::make_unique<Lease>(); lease->owner = &c; lease->kind = 1;
    for (const auto& [id, r] : commands) { lease->commandOwners.push_back(r); auto d = r->desc.info; d.h = Header<MmsCommandInfoV1>(); lease->commands.push_back(d); }
    for (const auto& [id, r] : properties) { lease->propertyOwners.push_back(r); auto d = r->desc.info; d.h = Header<MmsPropertyInfoV1>(); lease->properties.push_back(d); }
    for (const auto& [id, r] : elements) if (!r.nativeObserved) { lease->elementOwners.push_back(r); lease->elements.push_back(r.desc); }
    const MmsHandle handle = next_++;
    MmsUiSnapshotV1 result{Header<MmsUiSnapshotV1>(), handle, revision_,
        {lease->commands.data(), lease->commands.size(), sizeof(MmsCommandInfoV1), 1},
        {lease->elements.data(), lease->elements.size(), sizeof(MmsUiElementV1), 1},
        {lease->properties.data(), lease->properties.size(), sizeof(MmsPropertyInfoV1), 1}};
    leases_.emplace(handle, std::move(lease)); *out = result; return MMS_OK;
}
void UiRegistry::Release(UiClient& c, MmsHandle h, unsigned kind) {
    if (Check(c)) return; auto it = leases_.find(h); if (it != leases_.end() && it->second->owner == &c && it->second->kind == kind) leases_.erase(it);
}
MmsResult UiRegistry::State(UiClient& c, MmsString id, MmsObjectRef target, MmsCommandStateV1* out, MmsHandle* handle) {
    auto check = Check(c); if (check) return check; if (!Valid(out) || !handle || !Null(target)) return MMS_E_ARGUMENT;
    auto found = commands.find(String(id)); if (found == commands.end()) return MMS_E_NOT_FOUND;
    auto record = found->second; if (record->owner->stopping) return MMS_E_NOT_READY;
    MmsCommandStateV1 state{}; state.h = Header<MmsCommandStateV1>();
    Callback guard(callbackDepth_); auto result = record->desc.getState(record->desc.context, target, &state);
    if (result) return result; if (!Valid(&state) || state.enabled > 1 || state.checked > 1 || state.visible > 1 || state.reserved) return MMS_E_FAILED;
    auto lease = std::make_unique<Lease>(); lease->kind = 2; lease->owner = &c; state.disabledReason = lease->arena.Copy(state.disabledReason); state.h = Header<MmsCommandStateV1>();
    auto h = state.disabledReason.bytes ? next_++ : 0; if (h) leases_.emplace(h, std::move(lease)); *out = state; *handle = h; return MMS_OK;
}
MmsResult UiRegistry::WithReadOnlyCallback(const std::function<MmsResult()>& callback) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!callback) return MMS_E_ARGUMENT;
    Callback guard(callbackDepth_);
    return Boundary(callback);
}
MmsResult UiRegistry::WithReadOnlyCallback(MmsResult (*callback)(void*), void* context) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!callback) return MMS_E_ARGUMENT;
    Callback guard(callbackDepth_);
    return Boundary([&] { return callback(context); });
}
bool UiRegistry::IsPropertyCurrent(const std::string& id, const PropertyRecord* record, const UiClient* owner) const noexcept {
    if (GetCurrentThreadId() != thread_ || !record || !owner || owner->registry != this || owner->stopping) return false;
    const auto found = properties.find(id);
    return found != properties.end() && found->second.get() == record && record->owner == owner;
}
bool UiRegistry::IsPropertyStageCurrent(const PropertyStageFrame& frame) const noexcept {
    return GetCurrentThreadId() == thread_ && propertyStage_ == &frame && frame.registry == this &&
        frame.transaction && callbackDepth_ == frame.depth && IsPropertyCurrent(frame.id, frame.record, frame.owner);
}
MmsResult UiRegistry::WithPropertyStage(const std::shared_ptr<PropertyRecord>& record, MmsHandle transaction,
        const std::function<MmsResult(const PropertyStageFrame&)>& callback) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (propertyStage_) return MMS_E_BUSY;
    if (!record || !record->owner || !transaction || !callback) return MMS_E_ARGUMENT;
    if (record->owner->stopping) return MMS_E_NOT_READY;
    return Boundary([&]() -> MmsResult {
        std::string id = String(record->desc.info.id);
        if (!IsPropertyCurrent(id, record.get(), record->owner)) return MMS_E_STALE;
        Callback guard(callbackDepth_);
        PropertyStageFrame frame(this, record, transaction, callbackDepth_, std::move(id));
        propertyStage_ = &frame;
        struct Clear { const PropertyStageFrame*& value; ~Clear() { value = nullptr; } } clear{propertyStage_};
        return callback(frame);
    });
}
bool UiRegistry::IsPropertyInputCurrent(const PropertyInputSnapshot& snapshot) const noexcept {
    if (GetCurrentThreadId() != thread_ || !snapshot.property || !snapshot.element ||
        !IsPropertyCurrent(snapshot.propertyId, snapshot.property.get(), snapshot.property->owner)) return false;
    const auto found = elements.find(snapshot.elementId);
    if (found == elements.end()) return false;
    const auto& desc = found->second.desc;
    const auto equal = [](MmsString text, const std::string& expected) noexcept {
        return text.bytes == expected.size() && (!text.bytes || (text.data && !std::memcmp(text.data, expected.data(), expected.size())));
    };
    return found->second.handle == snapshot.element && desc.kind == MMS_UI_INPUT &&
        equal(desc.propertyId, snapshot.propertyId) && found->second.owner == snapshot.property->owner;
}
bool UiRegistry::IsPropertyInputTargetCurrent(MmsHandle handle, const PropertyRecord* property) const noexcept {
    if (!property || !property->owner || property->owner->stopping) return false;
    const auto current = std::find_if(properties.begin(), properties.end(), [&](const auto& item) { return item.second.get() == property; });
    if (current == properties.end()) return false;
    const auto element = std::find_if(elements.begin(), elements.end(), [&](const auto& item) { return item.second.handle == handle; });
    const auto equal = [](MmsString a, const std::string& b) noexcept {
        return a.bytes == b.size() && (!a.bytes || (a.data && !std::memcmp(a.data, b.data(), b.size())));
    };
    return element != elements.end() && element->second.desc.kind == MMS_UI_INPUT &&
        equal(element->second.desc.propertyId, current->first) && element->second.owner == property->owner;
}
MmsResult UiRegistry::CapturePropertyInput(const std::string& id, PropertyInputSnapshot& out) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    return Boundary([&]() -> MmsResult {
        const auto element = elements.find(id);
        if (element == elements.end()) return MMS_E_NOT_FOUND;
        if (element->second.desc.kind != MMS_UI_INPUT) return MMS_E_ARGUMENT;
        PropertyInputSnapshot snapshot;
        snapshot.elementId = id; snapshot.element = element->second.handle;
        snapshot.propertyId = String(element->second.desc.propertyId);
        const auto property = properties.find(snapshot.propertyId);
        if (property == properties.end()) return MMS_E_NOT_FOUND;
        snapshot.property = property->second;
        auto* owner = snapshot.property->owner;
        if (!owner || owner->stopping) return MMS_E_NOT_READY;
        if (!IsPropertyInputCurrent(snapshot)) return MMS_E_STALE;
        uint64_t before = 0;
        const auto revisionResult = propertyInputRevision_ ? propertyInputRevision_(*owner, before) : MMS_E_NOT_READY;
        if (revisionResult && revisionResult != MMS_E_NOT_READY) return revisionResult;
        MmsValue value{}; MmsHandle lease = 0;
        struct ReleaseValue {
            UiRegistry& registry; UiClient& client; MmsHandle& handle;
            ~ReleaseValue() { registry.Release(client, handle, 2); }
        } release{*this, *owner, lease};
        if (const auto result = Read(*owner, Text(snapshot.propertyId), {}, &value, &lease)) return result;
        if (const auto result = UiPropertyValue::Copy(value, snapshot.value)) return result;
        if (!IsPropertyInputCurrent(snapshot)) return MMS_E_STALE;
        if (!revisionResult) {
            uint64_t after = 0;
            const auto result = propertyInputRevision_(*owner, after);
            if (result) return result;
            if (!before || after != before) return MMS_E_STALE;
            snapshot.sceneRevision = before;
            snapshot.editable = propertyInputEdit_ && !(snapshot.property->desc.info.flags & MMS_PROPERTY_READ_ONLY) &&
                snapshot.property->desc.stage;
        }
        out = std::move(snapshot); return MMS_OK;
    });
}
MmsResult UiRegistry::CommitPropertyInput(const PropertyInputSnapshot& snapshot, const MmsValue& value) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (callbackDepth_) return MMS_E_BUSY;
    const auto intent = snapshot.intent;
    const auto intended = [&]() noexcept { return !intent || intent->load(std::memory_order_acquire); };
    std::string changedProperty;
    UiClient* changedOwner = nullptr;
    uint64_t changedRevision = 0;
    const auto result = Boundary([&]() -> MmsResult {
        if (!intended() || !IsPropertyInputCurrent(snapshot)) return MMS_E_STALE;
        if (!snapshot.editable || !snapshot.sceneRevision || !propertyInputEdit_ || !propertyInputRevision_)
            return MMS_E_NOT_READY;
        const auto visible = [&]() noexcept {
            const auto element = elements.find(snapshot.elementId);
            return element != elements.end() && ControlVisibility(element->second) == ControlLayoutVisibility::Visible;
        };
        // Apply publishes effective visibility before native controls refresh.
        if (!visible()) return MMS_E_NOT_READY;
        const auto& info = snapshot.property->desc.info;
        changedProperty = String(info.id);
        changedRevision = snapshot.sceneRevision;
        if (value.type != info.valueType || value.components != info.components) return MMS_E_ARGUMENT;
        UiPropertyValue owned;
        if (const auto result = UiPropertyValue::Copy(value, owned)) return result;
        const auto staged = owned.View();
        if (!Fits(staged, info.valueType, info.components, info.minimum, info.maximum, info.choices)) return MMS_E_ARGUMENT;
        if (!intended()) return MMS_E_STALE;
        PropertyInputSnapshot fresh;
        const auto captured = CapturePropertyInput(snapshot.elementId, fresh);
        if (!intended()) return MMS_E_STALE;
        if (captured) return captured;
        if (!fresh.editable) return MMS_E_NOT_READY;
        if (!IsPropertyInputCurrent(snapshot) || fresh.sceneRevision != snapshot.sceneRevision || !fresh.value.Equals(snapshot.value))
            return MMS_E_STALE;
        if (!visible()) return MMS_E_NOT_READY;
        if (owned.Equals(fresh.value)) return MMS_OK;
        auto* owner = snapshot.property->owner;
        changedOwner = owner;
        Callback guard(callbackDepth_); invoking_ = owner;
        struct Clear { UiClient*& value; ~Clear() { value = nullptr; } } clear{invoking_};
        if (!intended()) return MMS_E_STALE;
        // This is a host-owned edit, not a failed plugin command. The bridge
        // cancels only the transaction it creates; commandFinished_ is not run.
        return propertyInputEdit_(*owner, snapshot, staged);
    });
    if (result == MMS_OK && changedOwner && !changedProperty.empty() && propertyChanged_) {
        uint64_t revision = changedRevision;
        if (changedOwner && propertyInputRevision_) {
            MmsResult queried = MMS_E_FAILED;
            queried = Boundary([&] { return propertyInputRevision_(*changedOwner, revision); });
            if (queried != MMS_OK) revision = changedRevision;
        }
        try {
            propertyChanged_(changedProperty, revision);
        } catch (...) {
        }
    }
    return result;
}
MmsResult UiRegistry::WithElementState(MmsHandle handle, const std::function<MmsResult(const MmsCommandStateV1&)>& apply) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (callbackDepth_) return MMS_E_BUSY;
    auto element = std::find_if(elements.begin(), elements.end(), [&](const auto& e) { return e.second.handle == handle; });
    if (element == elements.end()) return MMS_E_STALE;
    const bool panel = element->second.desc.kind == MMS_UI_PANEL;
    const bool menu = element->second.desc.kind == MMS_UI_MENU;
    if (element->second.desc.kind != MMS_UI_BUTTON && element->second.desc.kind != MMS_UI_MENU_ITEM && !panel && !menu) return MMS_E_UNSUPPORTED;
    auto found = commands.find(String(element->second.desc.commandId));
    if (found == commands.end()) {
        if ((!panel && !menu) || element->second.desc.commandId.bytes) return MMS_E_NOT_FOUND;
        const MmsCommandStateV1 state{Header<MmsCommandStateV1>(),1,0,element->second.visible?1u:0u,0,{}};
        Callback guard(callbackDepth_); return apply(state);
    }
    auto record = found->second;
    if (record->owner->stopping) return MMS_E_NOT_READY;
    Callback guard(callbackDepth_);
    MmsCommandStateV1 state{}; state.h = Header<MmsCommandStateV1>();
    const auto result = record->desc.getState(record->desc.context, {}, &state);
    if (result) return result;
    if (!Valid(&state) || state.enabled > 1 || state.checked > 1 || state.visible > 1 || state.reserved) return MMS_E_FAILED;
    return apply(state);
}
MmsResult UiRegistry::StateContentCaps(UiClient& client, MmsUiStateContentCapabilitiesV1* out) {
    if (const auto check = Check(client)) return check;
    if (!Valid(out)) return MMS_E_ARGUMENT;
    if (client.stopping) return MMS_E_NOT_READY;
    *out = {Header<MmsUiStateContentCapabilitiesV1>(), refresh_.HasStateContent() ? kStateFields : 0,
        kStateProviders, kStateFieldBytes, kStateOwnerBytes, kStateGlobalBytes};
    return MMS_OK;
}
MmsResult UiRegistry::StateContentProvider(UiClient& client, const MmsUiStateContentDescV1* desc, MmsHandle* out, MmsHandle replace) {
    if (const auto check = Check(client, true)) return check;
    if (!Valid(desc) || !out || !desc->prepare || !desc->fields || (desc->fields & ~kStateFields) || desc->reserved) return MMS_E_ARGUMENT;
    if (const auto check = refresh_.CheckStateContentTarget(client, desc->target)) return check;
    const auto element = std::find_if(elements.begin(), elements.end(), [&](const auto& item) { return item.second.handle == desc->target.element; });
    if (element == elements.end()) return MMS_E_STALE;
    if (element->second.owner != &client) return MMS_E_ARGUMENT;
    if ((desc->fields & kStateInputFields) && element->second.desc.kind != MMS_UI_INPUT) return MMS_E_UNSUPPORTED;
    if ((element->second.desc.kind == MMS_UI_MENU || element->second.desc.kind == MMS_UI_MENU_ITEM) &&
        (desc->fields & ~MMS_UI_STATE_LABEL)) return MMS_E_UNSUPPORTED;
    auto old = stateProviders_.find(replace);
    if (replace && (old == stateProviders_.end() || old->second->owner != &client)) return MMS_E_NOT_FOUND;
    if (replace && old->second->desc.target.element != desc->target.element) return MMS_E_ARGUMENT;
    const auto existing = stateProviderElements_.find(desc->target.element);
    if (existing != stateProviderElements_.end() && existing->second != replace) return MMS_E_CONFLICT;
    if (!replace) {
        if (stateProviders_.size() >= kStateGlobalProviders ||
            std::count_if(stateProviders_.begin(), stateProviders_.end(), [&](const auto& item) { return item.second->owner == &client; }) >= kStateProviders)
            return MMS_E_BUSY;
    }
    if (!next_ || next_ == UINT64_MAX) return MMS_E_MEMORY;
    auto candidate = std::make_shared<StateProvider>();
    candidate->owner = &client; candidate->handle = replace ? replace : next_; candidate->revision = next_;
    candidate->desc = *desc; candidate->desc.h = Header<MmsUiStateContentDescV1>();
    // All allocations precede publication and old-ticket invalidation.
    auto providers = stateProviders_; auto targets = stateProviderElements_;
    providers[candidate->handle] = candidate; targets[desc->target.element] = candidate->handle;
    stateProviders_.swap(providers); stateProviderElements_.swap(targets); ++next_;
    refresh_.SetStateProviderRevision(desc->target.element, candidate->revision);
    *out = candidate->handle; return MMS_OK;
}
void UiRegistry::ForgetStateContent(MmsHandle element) noexcept {
    const auto found = stateProviderElements_.find(element);
    if (found == stateProviderElements_.end()) return;
    stateProviders_.erase(found->second); stateProviderElements_.erase(found);
    refresh_.SetStateProviderRevision(element, 0);
}
MmsResult UiRegistry::RemoveStateContentProvider(UiClient& client, MmsHandle handle) {
    if (const auto check = Check(client)) return check;
    if (callbackDepth_) return MMS_E_BUSY;
    const auto found = stateProviders_.find(handle);
    if (found == stateProviders_.end() || found->second->owner != &client) return MMS_E_NOT_FOUND;
    ForgetStateContent(found->second->desc.target.element); return MMS_OK;
}
MmsResult UiRegistry::WriteStateContent(UiClient& client, MmsHandle handle, const MmsUiStateContentV1* content) {
    if (const auto check = Check(client)) return check;
    auto found = stateBuilders_.find(handle);
    if (found == stateBuilders_.end() || found->second->owner != &client || !callbackDepth_) return MMS_E_NOT_FOUND;
    auto& builder = *found->second;
    if (builder.failure) return builder.failure;
    if (builder.written) return builder.failure = MMS_E_CONFLICT;
    builder.written = true;
    // Poison an invalid/failed write, even when the plugin ignores its result.
    return builder.failure = Boundary([&]() -> MmsResult {
        if (client.stopping) return MMS_E_NOT_READY;
        if (!Valid(content) || content->reserved || (content->fields & ~builder.fields) ||
            (!(content->fields & MMS_UI_STATE_LABEL) && content->label.bytes) ||
            (!(content->fields & MMS_UI_STATE_DESCRIPTION) && content->description.bytes) ||
            (!(content->fields & MMS_UI_STATE_DISABLED_REASON) && content->disabledReason.bytes)) return MMS_E_ARGUMENT;
        auto next = std::make_shared<ButtonStateContent>();
        next->fields = content->fields;
        next->input = builder.candidate->input;
        if ((content->fields & kStateInputFields) && (!next->input || content->h.size < sizeof(MmsUiInputStateContentV1))) return MMS_E_ARGUMENT;
        if (next->input && content->h.size >= sizeof(MmsUiInputStateContentV1)) {
            const auto& input = *reinterpret_cast<const MmsUiInputStateContentV1*>(content);
            if (input.reserved || input.enabled > 1 || input.readOnly > 1 || input.visible > 1 ||
                (!(content->fields & MMS_UI_STATE_ENABLED) && input.enabled) ||
                (!(content->fields & MMS_UI_STATE_READ_ONLY) && input.readOnly) ||
                (!(content->fields & MMS_UI_STATE_VISIBLE) && input.visible)) return MMS_E_ARGUMENT;
            next->enabled = !(content->fields & MMS_UI_STATE_ENABLED) || input.enabled;
            next->readOnly = (content->fields & MMS_UI_STATE_READ_ONLY) && input.readOnly;
            next->visible = !(content->fields & MMS_UI_STATE_VISIBLE) || input.visible;
        }
        next->label = content->fields & MMS_UI_STATE_LABEL ? StateText(content->label) :
            next->input ? builder.candidate->label : std::wstring{};
        next->description = content->fields & MMS_UI_STATE_DESCRIPTION ? StateText(content->description) : builder.candidate->description;
        next->disabledReason = content->fields & MMS_UI_STATE_DISABLED_REASON ? StateText(content->disabledReason) : builder.candidate->disabledReason;
        if (const auto check = StateCharge(next, builder.candidate->owner, stateContentGlobal_)) return check;
        builder.candidate = std::move(next); return MMS_OK;
    });
}
MmsResult UiRegistry::WithElementStateContent(const MmsUiTargetRefV1& target, uint64_t providerRevision,
    const std::function<MmsResult(const MmsCommandStateV1&, const std::shared_ptr<const ButtonStateContent>&)>& apply) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (callbackDepth_) return MMS_E_BUSY;
    const auto prepare = [&](const MmsCommandStateV1& state, const std::shared_ptr<PropertyRecord>& property,
                             bool baselineReadOnly) -> MmsResult {
        auto element = std::find_if(elements.begin(), elements.end(), [&](const auto& e) { return e.second.handle == target.element; });
        if (element == elements.end()) return MMS_E_STALE;
        const auto elementId = element->first;
        const auto command = commands.find(String(element->second.desc.commandId));
        const bool panel = element->second.desc.kind == MMS_UI_PANEL;
        const bool menu = element->second.desc.kind == MMS_UI_MENU || element->second.desc.kind == MMS_UI_MENU_ITEM;
        if (!property && command == commands.end() && ((!panel && !menu) || element->second.desc.commandId.bytes)) return MMS_E_STALE;
        const auto* owner = element->second.owner;
        if (!owner || owner->stopping) return MMS_E_NOT_READY;
        const auto entry = stateProviderElements_.find(target.element);
        std::shared_ptr<StateProvider> provider;
        if (entry != stateProviderElements_.end()) provider = stateProviders_.at(entry->second);
        if (providerRevision != (provider ? provider->revision : 0)) return MMS_E_STALE;
        if (provider && (provider->owner != owner || !StateSameRef(provider->desc.target, target))) return MMS_E_STALE;
        if (provider) if (const auto check = refresh_.CheckStateContentTarget(*owner, target)) return check;
        auto& budget = stateContentOwners_[owner]; if (!budget) budget = std::make_shared<StateContentBudget>();
        auto baseline = std::make_shared<ButtonStateContent>();
        baseline->input = bool(property);
        if (property) {
            baseline->label = LegacyStateText(element->second.desc.label.bytes ? element->second.desc.label : property->desc.info.label);
        } else if (command != commands.end()) baseline->description = LegacyStateText(command->second->desc.info.description);
        baseline->disabledReason = LegacyStateText(state.disabledReason);
        if (const auto check = StateCharge(baseline, budget, stateContentGlobal_)) return check;
        StateBuilder builder; builder.owner = provider ? provider->owner : nullptr;
        builder.fields = provider ? provider->desc.fields : 0; builder.candidate = std::move(baseline);
        if (provider) {
            if (!next_ || next_ == UINT64_MAX) return MMS_E_MEMORY;
            const auto handle = next_++;
            stateBuilders_.emplace(handle, &builder);
            struct Guard { UiRegistry& registry; MmsHandle handle; ~Guard() { registry.stateBuilders_.erase(handle); } } guard{*this, handle};
            const auto result = Boundary([&] { return provider->desc.prepare(provider->desc.context, &target, handle); });
            if (result) return result;
            if (builder.failure) return builder.failure;
            if (!builder.written) return MMS_E_FAILED;
            if (provider->owner->stopping) return MMS_E_NOT_READY;
        }
        auto effective = state;
        if (property) {
            const auto current = elements.find(elementId);
            if (current == elements.end() || current->second.handle != target.element ||
                current->second.desc.kind != MMS_UI_INPUT || String(current->second.desc.propertyId) != String(property->desc.info.id) ||
                current->second.owner != property->owner ||
                !IsPropertyCurrent(String(property->desc.info.id), property.get(), property->owner)) return MMS_E_STALE;
            builder.candidate->enabled = state.enabled && builder.candidate->enabled;
            builder.candidate->visible = state.visible && builder.candidate->visible;
            builder.candidate->readOnly = baselineReadOnly || builder.candidate->readOnly;
            effective.enabled = builder.candidate->enabled; effective.visible = builder.candidate->visible;
        } else if (panel || menu) {
            const auto current = elements.find(elementId);
            if (current == elements.end() || current->second.handle != target.element ||
                (menu ? current->second.desc.kind != MMS_UI_MENU && current->second.desc.kind != MMS_UI_MENU_ITEM : current->second.desc.kind != MMS_UI_PANEL))
                return MMS_E_STALE;
            // PANEL providers remain text-only. Availability is still the
            // original command state intersected with registered visibility.
            builder.candidate->enabled = state.enabled != 0;
            builder.candidate->visible = state.visible && current->second.visible;
            effective.visible = builder.candidate->visible;
            builder.candidate->checked = menu && state.checked;
            if (panel) effective.checked = 0;
        }
        return apply(effective, builder.candidate);
    };
    const auto found = std::find_if(elements.begin(), elements.end(), [&](const auto& item) { return item.second.handle == target.element; });
    if (found == elements.end()) return MMS_E_STALE;
    if (found->second.desc.kind != MMS_UI_INPUT)
        return WithElementState(target.element, [&](const auto& state) { return prepare(state, {}, false); });
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (callbackDepth_) return MMS_E_BUSY;
    const auto property = properties.find(String(found->second.desc.propertyId));
    if (property == properties.end()) return MMS_E_NOT_FOUND;
    auto record = property->second;
    if (!record->owner || record->owner->stopping) return MMS_E_NOT_READY;
    if (found->second.owner != record->owner) return MMS_E_ARGUMENT;
    const bool visible = found->second.visible;
    Callback guard(callbackDepth_);
    uint64_t revision = 0;
    const auto revisionResult = propertyInputRevision_ ? propertyInputRevision_(*record->owner, revision) : MMS_E_NOT_READY;
    if (revisionResult && revisionResult != MMS_E_NOT_READY) return revisionResult;
    const bool readOnly = revisionResult || !revision || !propertyInputEdit_ ||
        (record->desc.info.flags & MMS_PROPERTY_READ_ONLY) || !record->desc.stage;
    MmsCommandStateV1 state{Header<MmsCommandStateV1>(), 1, 0, visible ? 1u : 0u, 0, {}};
    return prepare(state, record, readOnly);
}
MmsUiRefreshStateContentApiV1 UiRegistry::StateContentApi(UiClient& client) {
    MmsUiRefreshStateContentApiV1 api{}; api.h = Header<MmsUiRefreshStateContentApiV1>(); api.context = &client;
#define STATE_CONTENT_CALL(body) auto& c = *static_cast<UiClient*>(p); return Boundary([&]() -> MmsResult { body; })
    api.getCapabilities = [](void* p, MmsUiStateContentCapabilitiesV1* out) { STATE_CONTENT_CALL(return c.registry->StateContentCaps(c, out)); };
    api.registerProvider = [](void* p, const MmsUiStateContentDescV1* desc, MmsHandle* out) { STATE_CONTENT_CALL(return c.registry->StateContentProvider(c, desc, out)); };
    api.updateProvider = [](void* p, MmsHandle handle, const MmsUiStateContentDescV1* desc) { STATE_CONTENT_CALL(MmsHandle out; return c.registry->StateContentProvider(c, desc, &out, handle)); };
    api.unregisterProvider = [](void* p, MmsHandle handle) { STATE_CONTENT_CALL(return c.registry->RemoveStateContentProvider(c, handle)); };
    api.writePrepared = [](void* p, MmsHandle handle, const MmsUiStateContentV1* content) { STATE_CONTENT_CALL(return c.registry->WriteStateContent(c, handle, content)); };
#undef STATE_CONTENT_CALL
    return api;
}
MmsResult UiRegistry::Invoke(UiClient& c, MmsString id, MmsObjectRef target, MmsSpan args) {
    auto check = Check(c, true); if (check) return check; auto found = commands.find(String(id)); if (found == commands.end()) return MMS_E_NOT_FOUND;
    if (input_->Completing() || input_->Busy()) return MMS_E_BUSY;
    auto record = found->second;
    if (record->owner->stopping) return MMS_E_NOT_READY;
    if (!Null(target)) return MMS_E_ARGUMENT;
    if (args.count && (!args.data || args.count > 4096 || args.stride < sizeof(MmsNamedValue) || args.stride > 65536 || args.recordVersion != 1)) return MMS_E_ARGUMENT;
    std::map<std::string, const MmsArgumentV1*> schema;
    auto declared = record->desc.info.arguments;
    for (size_t i = 0; i < declared.count; ++i) { auto* a = reinterpret_cast<const MmsArgumentV1*>(static_cast<const unsigned char*>(declared.data) + i * declared.stride); schema.emplace(String(a->name), a); }
    Arena arena; std::vector<MmsNamedValue> values; std::set<std::string> supplied;
    for (size_t i = 0; i < args.count; ++i) {
        MmsNamedValue v; std::memcpy(&v, static_cast<const unsigned char*>(args.data) + i * args.stride, sizeof(v));
        auto name = String(v.name); auto s = schema.find(name);
        if (s == schema.end() || !supplied.insert(name).second || s->second->valueType != v.value.type || s->second->components != v.value.components) return MMS_E_ARGUMENT;
        v.name = arena.Copy(v.name); v.value = arena.Copy(v.value);
        if (!Fits(v.value, s->second->valueType, s->second->components, s->second->minimum, s->second->maximum, s->second->choices)) return MMS_E_ARGUMENT;
        values.push_back(v);
    }
    for (const auto& [name, s] : schema) if (!supplied.count(name)) {
        if (s->flags & MMS_ARGUMENT_REQUIRED) return MMS_E_ARGUMENT;
        values.push_back({arena.Copy(s->name), arena.Copy(s->defaultValue)});
    }
    MmsCommandStateV1 state{}; state.h = Header<MmsCommandStateV1>(); MmsHandle lease = 0;
    auto result = State(c, id, target, &state, &lease); Release(c, lease, 2);
    if (result) return result; if (!state.enabled || !state.visible) return MMS_E_NOT_READY;
    {
        Callback guard(callbackDepth_);
        invoking_ = record->owner;
        invokingCommand_ = true;
        struct Clear {
            UiRegistry& registry;
            ~Clear() { registry.invoking_ = nullptr; registry.invokingCommand_ = false; }
        } clear{*this};
        result = Boundary([&] { return record->desc.invoke(record->desc.context, target,
            {values.data(), values.size(), sizeof(MmsNamedValue), 1}, 0); });
    }
    result = input_->FinishEditorCommand(*record->owner, result);
    if (commandFinished_) commandFinished_(*record->owner, result);
    return result;
}
MmsResult UiRegistry::Read(UiClient& c, MmsString id, MmsObjectRef target, MmsValue* out, MmsHandle* handle) {
    auto check = Check(c); if (check) return check; if (!out || !handle || !Null(target)) return MMS_E_ARGUMENT;
    auto found = properties.find(String(id)); if (found == properties.end()) return MMS_E_NOT_FOUND; auto record = found->second;
    if (record->owner->stopping) return MMS_E_NOT_READY;
    Callback guard(callbackDepth_); MmsValue value{}; MmsHandle providerLease = 0;
    std::unique_ptr<Lease> lease;
    // Stage the copied value before releasing the provider's borrowed bytes.
    // Boundary covers read, validation and allocation so every path reaches
    // the single release attempt below, including a throwing provider read.
    auto result = Boundary([&]() -> MmsResult {
        const auto read = record->desc.read(record->desc.context, target, &value, &providerLease);
        if (read) return read;
        if (value.type != record->desc.info.valueType || value.components != record->desc.info.components) return MMS_E_FAILED;
        lease = std::make_unique<Lease>(); lease->owner = &c; lease->kind = 2; value = lease->arena.Copy(value);
        return MMS_OK;
    });
    if (providerLease) {
        const auto released = Boundary([&] { record->desc.releaseValue(record->desc.context, providerLease); return MMS_OK; });
        if (released != MMS_OK) {
            // A throwing provider cannot prove that its borrowed resources or
            // callbacks are gone. Keep its context and DLL resident.
            record->owner->unsafeToUnload = true;
            return MMS_E_FAILED;
        }
    }
    if (result) return result;
    auto h = next_++; leases_.emplace(h, std::move(lease)); *out = value; *handle = h; return MMS_OK;
}
MmsResult UiRegistry::Stage(UiClient& c, MmsHandle transaction, MmsString id, MmsObjectRef target, const MmsValue* value) {
    auto check = Check(c); if (check) return check;
    if (c.stopping) return MMS_E_NOT_READY;
    const auto found = properties.find(String(id)); if (found == properties.end()) return MMS_E_NOT_FOUND;
    auto record = found->second;
    if (record->owner != &c) return MMS_E_ARGUMENT;
    if (!Null(target)) return MMS_E_ARGUMENT;
    const auto& info = record->desc.info;
    if ((info.flags & MMS_PROPERTY_READ_ONLY) || !record->desc.stage || !propertyStageBridge_) return MMS_E_NOT_READY;
    if (!transaction || !value) return MMS_E_ARGUMENT;
    if (value->type != info.valueType || value->components != info.components) return MMS_E_ARGUMENT;
    UiPropertyValue copy;
    if (const auto result = UiPropertyValue::Copy(*value, copy)) return result;
    const auto owned = copy.View();
    if (!Fits(owned, info.valueType, info.components, info.minimum, info.maximum, info.choices)) return MMS_E_ARGUMENT;
    // Authorization belongs to the store bridge. It needs the original
    // command/task depth; only WithPropertyStage enters the read-only scope.
    return propertyStageBridge_(c, transaction, record, target, owned);
}
MmsResult UiRegistry::Begin(UiClient& c, uint64_t revision, MmsHandle* out) {
    auto check = Check(c, true); if (check) return check; if (!out) return MMS_E_ARGUMENT; if (revision != revision_) return MMS_E_STALE;
    auto t = std::make_unique<Layout>(); t->owner = &c; t->revision = revision; auto h = next_++; layouts_.emplace(h, std::move(t)); *out = h; return MMS_OK;
}
MmsResult UiRegistry::Apply(UiClient& c, MmsHandle h, const MmsLayoutOpV1* op) {
    auto check = Check(c, true); if (check) return check; if (!Valid(op) || op->flags) return MMS_E_ARGUMENT;
    auto found = layouts_.find(h); if (found == layouts_.end() || found->second->owner != &c) return MMS_E_NOT_FOUND;
    if (op->operation < 1 || op->operation > 8) return MMS_E_ARGUMENT;
    if (found->second->operations.size() >= 4096) return MMS_E_ARGUMENT;
    auto copy = *op; auto& t = *found->second; copy.elementId = t.arena.Copy(copy.elementId); copy.parentId = t.arena.Copy(copy.parentId); copy.beforeId = t.arena.Copy(copy.beforeId);
    if (op->operation == MMS_LAYOUT_CREATE_GROUP) copy.value.groupLabel = t.arena.Copy(copy.value.groupLabel);
    t.operations.push_back(copy); return MMS_OK;
}
MmsResult UiRegistry::Commit(UiClient& c, MmsHandle h, MmsHandle preview) {
    auto check = Check(c, true); if (check) return check; auto found = layouts_.find(h);
    if (found == layouts_.end() || found->second->owner != &c) return MMS_E_NOT_FOUND;
    auto transaction = std::move(found->second); layouts_.erase(found); if (transaction->revision != revision_) return MMS_E_STALE;
    auto tree = elements;
    auto retained = preferences_->entries;
    auto insertBefore = [&](const std::string& id, MmsString before) -> MmsResult {
        auto& e = tree.at(id); const auto parent = String(e.desc.parentId), sibling = String(before);
        if (e.nativeObserved) return MMS_E_UNSUPPORTED;
        if (!sibling.empty()) { auto at = tree.find(sibling); if (at == tree.end() || at->second.nativeObserved || sibling == id || String(at->second.desc.parentId) != parent) return MMS_E_ARGUMENT; }
        std::vector<std::string> children;
        for (const auto& [key, item] : tree) if (!item.nativeObserved && key != id && String(item.desc.parentId) == parent) children.push_back(key);
        std::stable_sort(children.begin(), children.end(), [&](const auto& a, const auto& b) { return tree.at(a).effectiveHints.order < tree.at(b).effectiveHints.order; });
        children.insert(sibling.empty() ? children.end() : std::find(children.begin(), children.end(), sibling), id);
        uint64_t order = 0; for (const auto& key : children) { auto& item = tree.at(key); item.order = ++order; item.effectiveHints.order = int32_t(order); item.userOrder = true; }
        return MMS_OK;
    };
    for (const auto& op : transaction->operations) {
        const auto id = String(op.elementId);
        if (op.operation == MMS_LAYOUT_CREATE_GROUP) {
            if (op.expectedGeneration || !Own(c, op.elementId, Text(c.id))) return MMS_E_ARGUMENT;
            if (String(op.value.groupLabel).size() > 4096) return MMS_E_ARGUMENT;
            if (Exists(id) || tree.count(id)) return MMS_E_CONFLICT;
            ElementRecord e; e.handle = next_++; e.arena = std::make_shared<Arena>(); e.layoutGroup = true;
            e.desc.h = Header<MmsUiElementV1>(); e.desc.kind = MMS_UI_GROUP;
            e.desc.capabilities = MMS_UI_MOVE | MMS_UI_HIDE | MMS_UI_RESIZE | MMS_UI_CONTAINER | MMS_UI_LAYOUT;
            e.defaultHints = e.effectiveHints = InitialHints();
            e.desc.id = e.arena->Copy(op.elementId); e.desc.ownerPlugin = e.arena->Copy(Text(c.id));
            e.desc.parentId = e.arena->Copy(op.parentId); e.desc.label = e.arena->Copy(op.value.groupLabel);
            e.defaultParent = String(op.parentId); e.order = e.handle;
            if (!Allowed(e.desc, tree)) return MMS_E_ARGUMENT;
            tree.emplace(id, std::move(e)); auto result = insertBefore(id, op.beforeId); if (result) return result;
            continue;
        }
        if (op.operation == MMS_LAYOUT_RESTORE && id.empty()) {
            if (op.expectedGeneration) return MMS_E_ARGUMENT;
            retained.clear();
            for (auto it = tree.begin(); it != tree.end();) {
                if (it->second.layoutGroup) it = tree.erase(it);
                else { if (String(it->second.desc.ownerPlugin) != "mms") ResetElement(it->second); ++it; }
            }
            for (auto& [key, e] : tree) if (String(e.desc.ownerPlugin) != "mms" && !tree.count(String(e.desc.parentId)))
                e.desc.parentId = e.arena->Copy(Text(IsMenu(e.desc.kind) ? "mms.menu.plugins" : e.desc.kind == MMS_UI_PANEL ? "mms.workspace.tabs.extensions" : "mms.toolbar.main.extensions"));
            continue;
        }
        auto it = tree.find(id); if (it == tree.end()) return MMS_E_NOT_FOUND;
        auto original = elements.find(id); if (original == elements.end() || original->second.desc.generation != op.expectedGeneration) return MMS_E_STALE;
        auto& e = it->second;
        if (e.nativeObserved) return MMS_E_UNSUPPORTED;
        if (String(e.desc.ownerPlugin) == "mms" && !e.layoutGroup) return MMS_E_UNSUPPORTED;
        switch (op.operation) {
        case MMS_LAYOUT_MOVE: {
            if (!(e.desc.capabilities & MMS_UI_MOVE)) return MMS_E_UNSUPPORTED;
            // New strings belong to a fresh arena; the original snapshots retain theirs.
            auto arena = std::make_shared<Arena>();
            e.desc.parentId = arena->Copy(op.parentId);
            // Keep the original arena alive through the transaction lease until
            // commit; copy the remaining strings into the new owner as well.
            e.desc.id = arena->Copy(e.desc.id); e.desc.ownerPlugin = arena->Copy(e.desc.ownerPlugin); e.desc.label = arena->Copy(e.desc.label);
            e.desc.commandId = arena->Copy(e.desc.commandId); e.desc.propertyId = arena->Copy(e.desc.propertyId); e.desc.surfaceId = arena->Copy(e.desc.surfaceId); e.arena = arena;
            // Internal preview batches validate their final graph below. A
            // legal two-group exchange can have a cyclic intermediate order.
            if (!preview && !Allowed(e.desc, tree)) return MMS_E_ARGUMENT;
            if (auto prior = retained.find(id); prior != retained.end()) prior->second.object.erase("parent");
            // A Parent-only preview preserves independent ordering. Explicit
            // Order previews stage hints below; public MOVE still inserts.
            if (preview) break;
            auto result = insertBefore(id, op.beforeId); if (result) return result; break;
        }
        case MMS_LAYOUT_REMOVE_GROUP:
            if (!e.layoutGroup || String(e.desc.ownerPlugin) != c.id) return MMS_E_ARGUMENT;
            for (const auto& [key, child] : tree) if (!child.nativeObserved && String(child.desc.parentId) == id) return MMS_E_BUSY;
            retained.erase(id);
            for (auto& [key, p] : retained) if (const auto* parent = Member(p, "parent")) if (parent->String() == id) {
                if (Member(p, "groupLabel")) p.object["parent"] = TextJson("mms.toolbar.main.extensions");
                else p.object.erase("parent");
            }
            tree.erase(it); break;
        case MMS_LAYOUT_VISIBLE: if (!(e.desc.capabilities & MMS_UI_HIDE)) return MMS_E_UNSUPPORTED; if (op.value.visible > 1) return MMS_E_ARGUMENT; e.visible = op.value.visible != 0; break;
        case MMS_LAYOUT_SIZE:
            if (!(e.desc.capabilities & MMS_UI_RESIZE)) return MMS_E_UNSUPPORTED;
            if (!std::isfinite(op.value.size.width) || !std::isfinite(op.value.size.height) || op.value.size.width <= 0 || op.value.size.height <= 0 || op.value.size.width > 32768 || op.value.size.height > 32768) return MMS_E_ARGUMENT;
            if (op.value.size.width < e.effectiveHints.minimum[0] || op.value.size.height < e.effectiveHints.minimum[1]) return MMS_E_ARGUMENT;
            e.width = op.value.size.width; e.height = op.value.size.height; break;
        case MMS_LAYOUT_DOCK:
            if (!(e.desc.capabilities & MMS_UI_DOCK)) return MMS_E_UNSUPPORTED;
            if (op.value.dock.edge > MMS_DOCK_BOTTOM || op.value.dock.order > uint32_t(INT32_MAX) ||
                !std::isfinite(op.value.dock.weight) || op.value.dock.weight < 0.0f || op.value.dock.weight > 1000.0f)
                return MMS_E_ARGUMENT;
            e.dockEdge = op.value.dock.edge;
            e.dockOrder = op.value.dock.order;
            e.dockWeight = op.value.dock.weight;
            break;
        case MMS_LAYOUT_SHORTCUT:
            if (!(e.desc.capabilities & MMS_UI_SHORTCUT) || !e.desc.commandId.bytes) return MMS_E_UNSUPPORTED;
            if (op.value.shortcut.virtualKey > 255 || op.value.shortcut.modifiers > 7 || op.value.shortcut.scope > 1 || op.value.shortcut.reserved) return MMS_E_ARGUMENT;
            e.key = op.value.shortcut.virtualKey; e.modifiers = op.value.shortcut.modifiers; e.scope = op.value.shortcut.scope; break;
        case MMS_LAYOUT_RESTORE: retained.erase(id); ResetElement(e); break;
        default: return MMS_E_UNSUPPORTED;
        }
    }
    for (const auto& hint : transaction->hints) {
        auto original = elements.find(hint.id), it = tree.find(hint.id);
        if (original == elements.end() || it == tree.end() || original->second.desc.generation != hint.generation) return MMS_E_STALE;
        if (!(it->second.desc.capabilities & MMS_UI_LAYOUT)) return MMS_E_UNSUPPORTED;
        it->second.effectiveHints = hint.value; it->second.userHints = true; it->second.userOrder = false;
    }
    std::set<std::tuple<uint32_t, uint32_t, uint32_t>> shortcuts;
    for (const auto& [id, e] : tree) {
        if ((String(e.desc.ownerPlugin) != "mms" || e.layoutGroup) && !Allowed(e.desc, tree)) return MMS_E_ARGUMENT;
        if (!MenuOverflowAllowed(e, tree)) return MMS_E_UNSUPPORTED;
        // Hints are staged after SIZE operations. Validate their final state
        // together so every committed preference document can be imported.
        if ((e.width || e.height) &&
            (e.width < e.effectiveHints.minimum[0] || e.height < e.effectiveHints.minimum[1])) return MMS_E_ARGUMENT;
        if (e.key && !shortcuts.emplace(e.key, e.modifiers, e.scope).second) return MMS_E_CONFLICT;
    }
    // Collect explicit intent before the nonthrowing publication phase. A
    // same-value persistent write must still supersede its temporary field.
    struct PreviewConflict { MmsHandle target; uint32_t fields, reason; };
    std::vector<PreviewConflict> previewConflicts;
    bool resetPreviews = false;
    for (const auto& op : transaction->operations) {
        if (op.operation == MMS_LAYOUT_RESTORE && !op.elementId.bytes) { resetPreviews = true; continue; }
        const auto target = elements.find(String(op.elementId));
        if (target == elements.end()) continue;
        const unsigned fields = op.operation == MMS_LAYOUT_VISIBLE ? PreviewVisible :
            op.operation == MMS_LAYOUT_SIZE ? PreviewSize :
            op.operation == MMS_LAYOUT_MOVE ? uint32_t(preview ? PreviewParent : PreviewOrder | PreviewParent) :
            op.operation == MMS_LAYOUT_RESTORE || op.operation == MMS_LAYOUT_REMOVE_GROUP ? 15u : 0u;
        if (fields) previewConflicts.push_back({target->second.handle, fields,
            op.operation == MMS_LAYOUT_REMOVE_GROUP ? MMS_LAYOUT_SESSION_TARGET_CHANGED : MMS_LAYOUT_SESSION_PERSISTENT_EDIT});
    }
    for (const auto& hint : transaction->hints) {
        const auto target = elements.find(hint.id);
        // An internal Order preview stages a full hints record only to reuse
        // validation/history. It does not claim an independent Size preview.
        if (target != elements.end()) previewConflicts.push_back({target->second.handle,
            uint32_t(preview ? PreviewOrder : PreviewSize | PreviewOrder), MMS_LAYOUT_SESSION_PERSISTENT_EDIT});
    }
    auto preferences = CapturePreferences(tree, retained);
    if (const auto result = PreferenceGraph(preferences->entries)) return result;
    const bool preferenceChange = preferences->json != preferences_->json;
    // History allocation must succeed before any visible state is published.
    // The following generation updates and swaps cannot allocate or call out.
    if (preferenceChange) RecordLayoutHistory(preferences_->json);
    // Publish preview termination and persistent state together, before any
    // observer can reenter. An unsuccessful preparation never revokes fields.
    if (preview) {
        const auto session = layoutPreviews_.find(preview);
        if (session != layoutPreviews_.end()) {
            session->second.info.state = LayoutPreviewState::Committed;
            ++session->second.info.revision;
        }
    }
    if (resetPreviews) RevokeAllLayoutPreviews();
    for (const auto& conflict : previewConflicts) RevokeLayoutPreviewFields(conflict.target, conflict.fields, conflict.reason);
    ReconcileLayoutPreviews(tree, preview);
    for (auto& [id, e] : tree) if (!e.nativeObserved) e.desc.generation = generation_++;
    elements.swap(tree); preferences_.swap(preferences); if (preferenceChange) ++preferencesRevision_;
    Changed();
    if (layoutChanged_) try { layoutChanged_(revision_); } catch (...) {}
    return MMS_OK;
}
bool UiRegistry::HasLeases(const UiClient& c) const { if (c.unsafeToUnload || catalog_->HasLeases(c)) return true; for (const auto& [h, lease] : leases_) if (lease->owner == &c) return true; return false; }
void UiRegistry::Retire(UiClient& c) {
    c.inputActive = false;
    input_->Retire(c);
    paint_->Retire(c);
    RevokeLayoutPreviews(c);
    for (auto it = layoutPreviews_.begin(); it != layoutPreviews_.end();)
        if (it->second.owner == &c) it = layoutPreviews_.erase(it); else ++it;
    refresh_.PropertyRefresh().Retire(c);
    for (auto it = layouts_.begin(); it != layouts_.end();) if (it->second->owner == &c) it = layouts_.erase(it); else ++it;
    const auto registrations = [&] { return elements.size() + commands.size() + properties.size() + surfaces.size(); };
    const auto before = registrations();
    for (auto it = elements.begin(); it != elements.end();) {
        if (it->second.owner != &c) { ++it; continue; }
        ForgetStateContent(it->second.handle);
        refresh_.InvalidateTarget(it->second.handle);
        DestroyView(it->first);
        it = elements.erase(it);
    }
    for (auto it = commands.begin(); it != commands.end();) if (it->second->owner == &c) it = commands.erase(it); else ++it;
    for (auto it = properties.begin(); it != properties.end();) {
        if (it->second->owner == &c) {
            refresh_.PropertyRefresh().InvalidateProperty(it->second->handle); it = properties.erase(it);
        } else ++it;
    }
    for (auto it = surfaces.begin(); it != surfaces.end();) if (it->second->owner == &c) it = surfaces.erase(it); else ++it;
    stateContentOwners_.erase(&c);
    // An empty client retiring must not stale a live editor in an unrelated
    // panel. Revoking an applied layout preview already publishes its change.
    if (registrations() != before) Changed();
}
MmsUiApiV1 UiRegistry::Api(UiClient& client) {
    // Each context carries its own owner; no plugin can forge another owner by
    // filling in a public descriptor. Exceptions never cross the C boundary.
    MmsUiApiV1 a{}; a.h = Header<MmsUiApiV1>(); a.context = &client;
#define UI_BEGIN auto& c = *static_cast<UiClient*>(p); auto& r = *c.registry; return Boundary([&]() -> MmsResult
    a.registerCommand = [](void* p, const MmsCommandDescV1* d, MmsHandle* h) { UI_BEGIN { return r.Command(c, d, h); }); };
    a.registerElement = [](void* p, const MmsUiElementV1* d, MmsHandle* h) { UI_BEGIN { return r.Element(c, d, h); }); };
    a.registerProperty = [](void* p, const MmsPropertyDescV1* d, MmsHandle* h) { UI_BEGIN { return r.Property(c, d, h); }); };
    a.updateCommand = [](void* p, MmsHandle h, const MmsCommandDescV1* d) { UI_BEGIN { MmsHandle out; return r.Command(c, d, &out, h); }); };
    a.updateElement = [](void* p, MmsHandle h, const MmsUiElementV1* d) { UI_BEGIN { MmsHandle out; return r.Element(c, d, &out, h); }); };
    a.updateProperty = [](void* p, MmsHandle h, const MmsPropertyDescV1* d) { UI_BEGIN { MmsHandle out; return r.Property(c, d, &out, h); }); };
    a.unregisterItem = [](void* p, MmsHandle h) { UI_BEGIN { return r.Remove(c, h); }); };
    a.acquireSnapshot = [](void* p, uint32_t f, MmsUiSnapshotV1* out) { UI_BEGIN { return r.Snapshot(c, f, out); }); };
    a.releaseSnapshot = [](void* p, MmsHandle h) { auto& c = *static_cast<UiClient*>(p); c.registry->Release(c, h, 1); };
    a.getCommandState = [](void* p, MmsString id, MmsObjectRef t, MmsCommandStateV1* out, MmsHandle* h) { UI_BEGIN { return r.State(c, id, t, out, h); }); };
    a.invoke = [](void* p, MmsString id, MmsObjectRef t, MmsSpan v) { UI_BEGIN { return r.Invoke(c, id, t, v); }); };
    a.readProperty = [](void* p, MmsString id, MmsObjectRef t, MmsValue* out, MmsHandle* h) { UI_BEGIN { return r.Read(c, id, t, out, h); }); };
    a.releaseValue = [](void* p, MmsHandle h) { auto& c = *static_cast<UiClient*>(p); c.registry->Release(c, h, 2); };
    a.stageProperty = [](void* p, MmsHandle t, MmsString id, MmsObjectRef target, const MmsValue* value) { UI_BEGIN { return r.Stage(c, t, id, target, value); }); };
    a.beginLayout = [](void* p, uint64_t rev, MmsHandle* out) { UI_BEGIN { return r.Begin(c, rev, out); }); };
    a.applyLayout = [](void* p, MmsHandle h, const MmsLayoutOpV1* op) { UI_BEGIN { return r.Apply(c, h, op); }); };
    a.commitLayout = [](void* p, MmsHandle h) { UI_BEGIN { return r.Commit(c, h); }); };
    a.cancelLayout = [](void* p, MmsHandle h) { auto& c = *static_cast<UiClient*>(p); auto& r = *c.registry; if (r.Check(c)) return; auto it = r.layouts_.find(h); if (it != r.layouts_.end() && it->second->owner == &c) r.layouts_.erase(it); };
#undef UI_BEGIN
    return a;
}
MmsResult UiRegistry::DefaultHints(UiClient& c, MmsString id, const MmsUiLayoutHintsV1* hints) {
    auto check = Check(c, true); if (check) return check; check = ValidateHints(hints); if (check) return check;
    auto it = elements.find(String(id)); if (it == elements.end()) return MMS_E_NOT_FOUND;
    if (it->second.nativeObserved) return MMS_E_UNSUPPORTED;
    // Preference-backed groups retain their stable owner across reloads.
    if (it->second.layoutGroup ? String(it->second.desc.ownerPlugin) != c.id : it->second.owner != &c)
        return MMS_E_ARGUMENT;
    if (!(it->second.desc.capabilities & MMS_UI_LAYOUT)) return MMS_E_UNSUPPORTED;
    if (!MenuOverflowAllowed(it->second.desc, *hints, elements)) return MMS_E_UNSUPPORTED;
    // A plugin can replace its defaults, but cannot silently drop an existing
    // user override when the new minimum makes that override invalid.
    auto effective = *hints;
    float width = it->second.width, height = it->second.height;
    if (const auto preference = preferences_->entries.find(String(id)); preference != preferences_->entries.end() &&
        preference->second.At("owner").String() == c.id && preference->second.At("kind").UInt() == it->second.desc.kind) {
        if (const auto* overrides = Member(preference->second, "hints")) {
            check = ApplyHintOverrides(effective, *overrides); if (check) return check;
        }
        if (const auto* size = Member(preference->second, "size")) {
            width = float(Number(size->array[0])); height = float(Number(size->array[1]));
        }
    }
    if ((width || height) && (width < effective.minimum[0] || height < effective.minimum[1])) return MMS_E_ARGUMENT;
    auto tree = elements; auto& element = tree.at(String(id));
    element.defaultHints = *hints; element.defaultHints.h = Header<MmsUiLayoutHintsV1>();
    auto next = next_; check = MergePreferences(tree, preferences_->entries, next, false); if (check) return check;
    for (auto& [key, e] : tree) if (!e.nativeObserved) e.desc.generation = generation_++;
    RevokeLayoutPreviewFields(it->second.handle, PreviewSize | PreviewOrder);
    ReconcileLayoutPreviews(tree);
    elements.swap(tree); next_ = next; Changed(); return MMS_OK;
}
MmsResult UiRegistry::StageHints(UiClient& c, MmsHandle h, MmsString id, uint64_t generation, const MmsUiLayoutHintsV1* hints) {
    auto check = Check(c, true); if (check) return check; check = ValidateHints(hints); if (check) return check;
    auto t = layouts_.find(h); if (t == layouts_.end() || t->second->owner != &c) return MMS_E_NOT_FOUND;
    if (const auto element = elements.find(String(id)); element != elements.end() && element->second.nativeObserved) return MMS_E_UNSUPPORTED;
    if (t->second->hints.size() >= 4096) return MMS_E_ARGUMENT;
    auto value = *hints; value.h = Header<MmsUiLayoutHintsV1>(); t->second->hints.push_back({String(id), generation, value}); return MMS_OK;
}
bool UiRegistry::PublishGeometry(const std::map<std::string, Geometry>& input, uint64_t revision) {
    if (GetCurrentThreadId() != thread_ || revision != revision_) return false;
    std::map<std::string, MmsUiLayoutItemV1> candidate;
    for (const auto& [id, e] : elements) if (e.desc.capabilities & MMS_UI_LAYOUT) {
        auto it = input.find(id); if (it == input.end()) return false;
        const auto& g = it->second;
        for (float v : {g.x, g.y, g.width, g.height}) if (!std::isfinite(v)) return false;
        if (g.width < 0 || g.height < 0) return false;
        MmsUiLayoutItemV1 item{}; item.h = Header<MmsUiLayoutItemV1>(); item.elementId = e.desc.id; item.generation = e.desc.generation;
        item.defaults = e.defaultHints; item.effective = EffectiveLayout(e).hints;
        item.rect[0] = g.x; item.rect[1] = g.y; item.rect[2] = g.width; item.rect[3] = g.height; item.visible = g.visible; item.overflowed = g.overflowed;
        item.dockEdge = e.dockEdge; item.dockOrder = e.dockOrder; item.dockWeight = e.dockWeight; item.dockReserved = 0;
        candidate.emplace(id, item);
    }
    bool changed = geometryUiRevision_ != revision || candidate.size() != geometry_.size();
    if (!changed) for (const auto& [id, value] : candidate) {
        auto prior = geometry_.find(id);
        if (prior == geometry_.end() || std::memcmp(value.rect, prior->second.rect, sizeof(value.rect)) ||
            value.visible != prior->second.visible || value.overflowed != prior->second.overflowed ||
            value.dockEdge != prior->second.dockEdge || value.dockOrder != prior->second.dockOrder ||
            std::memcmp(&value.dockWeight, &prior->second.dockWeight, sizeof(value.dockWeight))) { changed = true; break; }
    }
    geometry_.swap(candidate); geometryUiRevision_ = revision; geometryReady_ = true;
    if (changed) ++geometryRevision_; return true;
}
MmsResult UiRegistry::CheckVisibilityPublication(MmsHandle handle) const noexcept {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    for (const auto& [id, e] : elements) if (e.handle == handle) {
        if (e.nativeObserved) return MMS_E_UNSUPPORTED;
        if (!(e.desc.capabilities & MMS_UI_LAYOUT)) return MMS_OK;
        return geometryReady_ && geometryUiRevision_ == revision_ && geometry_.count(id) ? MMS_OK : MMS_E_NOT_READY;
    }
    return MMS_E_STALE;
}
MmsResult UiRegistry::PublishVisibility(MmsHandle handle, bool visible) noexcept {
    if (const auto result = CheckVisibilityPublication(handle)) return result;
    for (const auto& [id, e] : elements) if (e.handle == handle && (e.desc.capabilities & MMS_UI_LAYOUT)) {
        auto& item = geometry_.find(id)->second;
        if (bool(item.visible) != visible) { item.visible = visible; ++geometryRevision_; }
        break;
    }
    return MMS_OK;
}
MmsResult UiRegistry::LayoutSnapshot(UiClient& c, MmsUiLayoutSnapshotV1* out) {
    auto check = Check(c); if (check) return check; if (!Valid(out)) return MMS_E_ARGUMENT;
    if (!geometryReady_ || geometryUiRevision_ != revision_) return MMS_E_NOT_READY;
    auto lease = std::make_unique<Lease>(); lease->owner = &c; lease->kind = 4;
    for (const auto& [id, item] : geometry_) { auto copy = item; copy.elementId = lease->arena.Copy(Text(id)); lease->geometry.push_back(copy); }
    MmsHandle h = next_++; MmsUiLayoutSnapshotV1 result{Header<MmsUiLayoutSnapshotV1>(), h, revision_, geometryRevision_, {lease->geometry.data(), lease->geometry.size(), sizeof(MmsUiLayoutItemV1), 1}};
    leases_.emplace(h, std::move(lease)); *out = result; return MMS_OK;
}
MmsUiLayoutApiV1 UiRegistry::LayoutApi(UiClient& client) {
    MmsUiLayoutApiV1 a{}; a.h = Header<MmsUiLayoutApiV1>(); a.context = &client;
    a.setDefaultHints = [](void* p, MmsString id, const MmsUiLayoutHintsV1* h) { return Boundary([&] { auto& c = *static_cast<UiClient*>(p); return c.registry->DefaultHints(c, id, h); }); };
    a.stageHints = [](void* p, MmsHandle t, MmsString id, uint64_t g, const MmsUiLayoutHintsV1* h) { return Boundary([&] { auto& c = *static_cast<UiClient*>(p); return c.registry->StageHints(c, t, id, g, h); }); };
    a.acquireSnapshot = [](void* p, MmsUiLayoutSnapshotV1* out) { return Boundary([&] { auto& c = *static_cast<UiClient*>(p); return c.registry->LayoutSnapshot(c, out); }); };
    a.releaseSnapshot = [](void* p, MmsHandle h) { auto& c = *static_cast<UiClient*>(p); c.registry->Release(c, h, 4); };
    a.queryHistory = [](void* p, MmsUiLayoutHistoryInfoV1* out) { return Boundary([&]() -> MmsResult {
        auto& c = *static_cast<UiClient*>(p); auto& r = *c.registry; auto check = r.Check(c); if (check) return check;
        if (!out) return MMS_E_ARGUMENT; return r.LayoutHistoryInfo(*out); }); };
    a.undo = [](void* p) { return Boundary([&] { auto& c = *static_cast<UiClient*>(p); return c.registry->UndoLayout(); }); };
    a.redo = [](void* p) { return Boundary([&] { auto& c = *static_cast<UiClient*>(p); return c.registry->RedoLayout(); }); };
    return a;
}
MmsUiSurfaceApiV1 UiRegistry::SurfaceApi(UiClient& client) {
    MmsUiSurfaceApiV1 a{}; a.h = Header<MmsUiSurfaceApiV1>(); a.context = &client;
    a.acquireAnchors = [](void* p, MmsSpan* out, MmsHandle* handle) { return Boundary([&]() -> MmsResult {
        auto& c = *static_cast<UiClient*>(p); auto& r = *c.registry; auto check = r.Check(c); if (check) return check; if (!out || !handle) return MMS_E_ARGUMENT;
        auto lease = std::make_unique<Lease>(); lease->owner = &c; lease->kind = 3;
        for (const auto& [id, e] : r.elements) if (!e.nativeObserved && String(e.desc.ownerPlugin) == "mms") {
            MmsUiAnchorV1 anchor{}; anchor.h = Header<MmsUiAnchorV1>(); anchor.id = lease->arena.Copy(e.desc.id); anchor.label = lease->arena.Copy(e.desc.label);
            anchor.allowedKinds = id == "mms.menu.plugins" ? (1ull << MMS_UI_MENU) | (1ull << MMS_UI_MENU_ITEM) | (1ull << MMS_UI_SEPARATOR) : id == "mms.workspace.tabs.extensions" ? (1ull << MMS_UI_PANEL) : (1ull << MMS_UI_BUTTON) | (1ull << MMS_UI_SEPARATOR) | (1ull << MMS_UI_GROUP) | (1ull << MMS_UI_INPUT);
            if (id == "mms.workspace.tabs.extensions") anchor.flags = MMS_ANCHOR_NATIVE_CHILD;
            lease->anchors.push_back(anchor);
        }
        MmsSpan span{lease->anchors.data(), lease->anchors.size(), sizeof(MmsUiAnchorV1), 1}; auto h = r.next_++; r.leases_.emplace(h, std::move(lease)); *out = span; *handle = h; return MMS_OK;
    }); };
    a.releaseAnchors = [](void* p, MmsHandle h) { auto& c = *static_cast<UiClient*>(p); c.registry->Release(c, h, 3); };
    a.registerSurface = [](void* p, const MmsUiSurfaceDescV1* d, MmsHandle* out) { return Boundary([&] { auto& c = *static_cast<UiClient*>(p); return c.registry->Surface(c, d, out); }); };
    a.unregisterSurface = [](void* p, MmsHandle h) { return Boundary([&] { auto& c = *static_cast<UiClient*>(p); return c.registry->RemoveSurface(c, h); }); };
    return a;
}
MmsResult UiRegistry::Surface(UiClient& c, const MmsUiSurfaceDescV1* d, MmsHandle* out) {
    auto check = Check(c, true); if (check) return check;
    if (!Valid(d) || !out || !Own(c, d->id, Text(c.id)) || d->flags & ~MMS_SURFACE_MULTIPLE_VIEWS || d->reserved ||
        !d->createView || !d->resizeView || !d->showView || !d->focusView || !d->destroyView) return MMS_E_ARGUMENT;
    for (auto size : {d->minimumWidth, d->minimumHeight, d->preferredWidth, d->preferredHeight})
        if (!std::isfinite(size) || size < 0 || size > 32768) return MMS_E_ARGUMENT;
    if ((d->preferredWidth && d->preferredWidth < d->minimumWidth) || (d->preferredHeight && d->preferredHeight < d->minimumHeight)) return MMS_E_ARGUMENT;
    auto id = String(d->id); if (surfaces.count(id) || Exists(id)) return MMS_E_CONFLICT;
    auto r = std::make_shared<SurfaceRecord>(); r->owner = &c; r->handle = next_++; r->arena = std::make_shared<Arena>(); r->desc = *d; r->desc.h = Header<MmsUiSurfaceDescV1>(); r->desc.id = r->arena->Copy(d->id);
    surfaces.emplace(id, r); *out = r->handle; Changed(); return MMS_OK;
}
MmsResult UiRegistry::RemoveSurface(UiClient& c, MmsHandle h) {
    auto check = Check(c); if (check) return check; if (callbackDepth_) return MMS_E_BUSY;
    auto it = ByHandle(surfaces, h); if (it == surfaces.end()) return MMS_E_NOT_FOUND; if (it->second->owner != &c) return MMS_E_ARGUMENT;
    for (const auto& [id, e] : elements) if (String(e.desc.surfaceId) == it->first) return MMS_E_BUSY;
    surfaces.erase(it); Changed(); return MMS_OK;
}
void UiRegistry::DestroyView(const std::string& element) {
    auto found = views_.find(element); if (found == views_.end()) return;
    refresh_.InvalidateTarget(found->second->element);
    auto view = std::move(found->second);
    views_.erase(found);
    view->Unwatch();
    input_->DetachPanel(view->child, view->instance);
    Callback guard(callbackDepth_);
    // A throwing plugin cannot leave an entry that will be destroyed twice.
    auto result = Boundary([&] { view->surface->desc.destroyView(view->context); return MMS_OK; });
    if (result != MMS_OK || IsWindow(view->child)) view->surface->owner->unsafeToUnload = true;
}
void UiRegistry::DestroyViews() { while (!views_.empty()) DestroyView(views_.begin()->first); }
uint64_t UiRegistry::NewPresentationInstance() {
    if (GetCurrentThreadId() != thread_) throw std::invalid_argument("UI presentation thread");
    if (nextPresentation_ == std::numeric_limits<uint64_t>::max()) throw std::overflow_error("UI presentation identity exhausted");
    return nextPresentation_++;
}
bool UiRegistry::ExistingSurface(const std::string& id, SurfacePresentation& out) const noexcept {
    out = {};
    if (GetCurrentThreadId() != thread_) return false;
    const auto found = views_.find(id), end = views_.end();
    if (found == end) return false;
    const auto element = elements.find(id);
    const auto& view = *found->second;
    if (element == elements.end() || element->second.handle != view.element || element->second.desc.kind != MMS_UI_PANEL ||
        view.surface->owner->stopping || !IsWindow(view.child) || GetParent(view.child) != view.parent ||
        GetWindowThreadProcessId(view.child, nullptr) != thread_) return false;
    out = {view.child, view.instance, view.visible, view.bounds, view.dpi, view.surface->owner};
    return true;
}
MmsResult UiRegistry::ShowSurface(const std::string& id, HWND parent, const MmsUiRectV1& bounds, uint32_t dpi, bool visible,
    bool deferFailureSuspension) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    bool duplicateRoot = false;
    const auto result = Boundary([&]() -> MmsResult {
        auto element = elements.find(id); if (element == elements.end() || element->second.desc.kind != MMS_UI_PANEL) return MMS_E_NOT_FOUND;
        auto surface = surfaces.find(String(element->second.desc.surfaceId)); if (surface == surfaces.end()) return MMS_E_NOT_FOUND;
        if (surface->second->owner->stopping) return MMS_E_NOT_READY;
        if (!IsWindow(parent) || GetWindowThreadProcessId(parent, nullptr) != thread_ || dpi < 48 || dpi > 960) return MMS_E_ARGUMENT;
        auto found = views_.find(id);
        if (found != views_.end() && (!found->second->child || found->second->parent != parent)) {
            DestroyView(id);
            found = views_.end();
        }
        if (found == views_.end()) {
            if (!visible) return MMS_OK;
            auto v = std::make_unique<View>(); v->surface = surface->second; v->parent = parent; v->bounds = bounds; v->dpi = dpi;
            v->element = element->second.handle; v->instance = NewPresentationInstance();
            MmsUiMountV1 mount{Header<MmsUiMountV1>(), Text(id), reinterpret_cast<uintptr_t>(parent), bounds, dpi, 0}; uintptr_t child = 0;
            // Allocate the map node before invoking plugin code. Once create
            // succeeds no allocation can strand a live view outside the map.
            auto inserted = views_.emplace(id, std::move(v)).first;
            auto& created = *inserted->second;
            Callback guard(callbackDepth_);
            auto r = Boundary([&] { return created.surface->desc.createView(created.surface->desc.context, &mount, &created.context, &child); });
            created.child = reinterpret_cast<HWND>(child);
            if (r != MMS_OK) { views_.erase(inserted); return r; }
            // An input source can belong to only one live view. A second
            // factory returning that HWND cannot safely destroy it on failure.
            if (created.child && std::any_of(views_.begin(), views_.end(), [&](const auto& entry) {
                    return entry.second.get() != &created && entry.second->child == created.child;
                })) {
                created.surface->owner->unsafeToUnload = true;
                views_.erase(inserted);
                duplicateRoot = true;
                return MMS_E_CONFLICT;
            }
            if (!created.context || !IsWindow(created.child) || GetParent(created.child) != parent || !(GetWindowLongPtrW(created.child, GWL_STYLE) & WS_CHILD) || GetWindowThreadProcessId(created.child, nullptr) != thread_) {
                if (created.context) DestroyView(id); else views_.erase(inserted);
                return MMS_E_FAILED;
            }
            if (!created.Watch(*this)) { DestroyView(id); return MMS_E_FAILED; }
            found = inserted;
        }
        auto* expected = found->second.get();
        const auto retained = expected->surface;
        const HWND child = expected->child;
        const auto instance = expected->instance, handle = expected->element;
        const auto current = [&]() {
            const auto live = views_.find(id); const auto e = elements.find(id);
            return live != views_.end() && live->second.get() == expected &&
                live->second->instance == instance && live->second->child == child &&
                live->second->surface == retained && e != elements.end() && e->second.handle == handle &&
                e->second.desc.kind == MMS_UI_PANEL && !retained->owner->stopping &&
                IsWindow(child) && GetParent(child) == parent && GetWindowThreadProcessId(child, nullptr) == thread_;
        };
        const auto fail = [&](MmsResult result) {
            if (!deferFailureSuspension) { SuspendGeometry(); refresh_.SuspendTargets(); } return result;
        };
        const auto actualBoundsMatch = [&]() {
            RECT actual{};
            if (!GetWindowRect(child, &actual)) return false;
            SetLastError(ERROR_SUCCESS);
            if (!MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&actual), 2) && GetLastError() != ERROR_SUCCESS) return false;
            return actual.left == bounds.x && actual.top == bounds.y &&
                int64_t(actual.right) - actual.left == bounds.width && int64_t(actual.bottom) - actual.top == bounds.height;
        };
        Callback guard(callbackDepth_);
        if (!current()) return fail(MMS_E_STALE);
        const auto applyVisibility = [&]() -> MmsResult {
            if (expected->visible != visible || bool(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) != visible) {
                expected->hiding = !visible;
                const auto result = Boundary([&] { return refresh_.WithLayoutProvider(*retained->owner, [&] {
                    retained->desc.showView(expected->context, visible ? 1 : 0); return MMS_OK;
                }); });
                if (auto it = views_.find(id); it != views_.end() && it->second.get() == expected)
                    expected->hiding = false;
                if (result) return fail(result);
                if (!current()) return fail(MMS_E_STALE);
                if (bool(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) != visible) return fail(MMS_E_FAILED);
                expected->visible = visible;
            }
            return MMS_OK;
        };
        // Hiding an existing page cannot depend on a resize callback succeeding.
        // Preserve the established hidden-page size/DPI notifications, but hide
        // first so their failure cannot leave the previous page visible.
        if (!visible) if (const auto result = applyVisibility()) return result;
        // A callback may have moved/hidden its HWND before throwing. Cached
        // metadata alone cannot decide whether a later layout must repair it.
        if (std::memcmp(&expected->bounds, &bounds, sizeof(bounds)) || expected->dpi != dpi || !actualBoundsMatch()) {
            const auto result = Boundary([&] { return refresh_.WithLayoutProvider(*retained->owner, [&] {
                retained->desc.resizeView(expected->context, &bounds, dpi); return MMS_OK;
            }); });
            if (result) return fail(result);
            if (!current()) return fail(MMS_E_STALE);
            if (!actualBoundsMatch()) return fail(MMS_E_FAILED);
            // A misbehaving resize must not undo the completed hide. Report
            // failure instead of hiding it again and advertising success.
            if (!visible && (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)) return fail(MMS_E_FAILED);
            expected->bounds = bounds; expected->dpi = dpi;
        }
        if (!visible) return MMS_OK;
        return applyVisibility();
    });
    if (result && !duplicateRoot && !deferFailureSuspension) { SuspendGeometry(); refresh_.SuspendTargets(); }
    return result;
}
MmsResult UiRegistry::FocusSurface(const std::string& id) {
    return Boundary([&]() -> MmsResult { if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
        auto found = views_.find(id); if (found == views_.end() || !found->second->visible) return MMS_E_NOT_READY; if (found->second->surface->owner->stopping) return MMS_E_NOT_READY;
        Callback guard(callbackDepth_); return found->second->surface->desc.focusView(found->second->context);
    });
}
}
