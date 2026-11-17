#define NOMINMAX
#include "mikumikustudio/bone_euler_order.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/pmm_extension.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <utility>

namespace mikumikustudio::bone_euler {
namespace {
struct ModelOrders {
    const mdl::BoneRecord* bones;
    std::map<int, Order> orders;
};
std::map<const unsigned char*, ModelOrders> modelOrders;

const mdl::ModelRecord* ValidModel(const unsigned char* model, int bone) noexcept {
    if (build_profile::original || !model || bone < 0) return nullptr;
    const auto* record = mdl::Mdl(model);
    return record->boneTable && unsigned(bone) < record->boneCount ? record : nullptr;
}

std::string Key(unsigned slot) {
    return "org.mikudancestudio.model." + std::to_string(slot) + ".boneEulerOrder.v1";
}
constexpr std::size_t kNameSize = sizeof(mdl::BoneRecord::name);
constexpr std::size_t kItemSize = 5 + kNameSize;
constexpr double kPi = 3.14159265358979323846;
constexpr int kSign[] = {1, -1, -1};
}

Order Get(const unsigned char* model, int bone) noexcept {
    const auto* record = ValidModel(model, bone);
    if (!record) return kDefault;
    const auto entry = modelOrders.find(model);
    if (entry == modelOrders.end() || entry->second.bones != record->boneTable) return kDefault;
    const auto order = entry->second.orders.find(bone);
    return order == entry->second.orders.end() ? kDefault : order->second;
}

bool Set(const unsigned char* model, int bone, Order order) noexcept {
    const auto* record = ValidModel(model, bone);
    if (!record) return order == kDefault;
    if (unsigned(order) >= kAxes.size()) return false;
    auto entry = modelOrders.find(model);
    if (entry != modelOrders.end() && entry->second.bones != record->boneTable) {
        modelOrders.erase(entry);
        entry = modelOrders.end();
    }
    if (order == kDefault) {
        if (entry != modelOrders.end()) {
            entry->second.orders.erase(bone);
            if (entry->second.orders.empty()) modelOrders.erase(entry);
        }
        return true;
    }
    try {
        modelOrders.try_emplace(model, ModelOrders{record->boneTable, {}}).first->second.orders[bone] = order;
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

void Forget(const unsigned char* model) noexcept { modelOrders.erase(model); }
void Reset() noexcept { modelOrders.clear(); }

void Capture(const MMDApp& app, pmm_extension::Document& doc) {
    for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
        const auto* model = app.ModelSlot(slot);
        const auto* record = ValidModel(model, 0);
        const auto entry = modelOrders.find(model);
        std::vector<std::uint8_t> bytes;
        if (record && entry != modelOrders.end() && entry->second.bones == record->boneTable) {
            for (const auto& pair : entry->second.orders) {
                const unsigned bone = pair.first;
                if (bone >= record->boneCount) continue;
                for (int shift = 0; shift < 32; shift += 8) bytes.push_back(std::uint8_t(bone >> shift));
                bytes.push_back(std::uint8_t(pair.second));
                const auto* name = record->boneTable[bone].name;
                bytes.insert(bytes.end(), name, name + kNameSize);
            }
        }
        if (bytes.empty()) pmm_extension::Erase(doc, Key(slot));
        else pmm_extension::Set(doc, Key(slot), std::move(bytes));
    }
}

void Load(const MMDApp& app, const pmm_extension::Document& doc) {
    Reset();
    for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
        const auto* model = app.ModelSlot(slot);
        const auto* record = ValidModel(model, 0);
        const auto* entry = record ? pmm_extension::Find(doc, Key(slot)) : nullptr;
        if (!entry || entry->value.size() % kItemSize != 0) continue;
        for (std::size_t i = 0; i < entry->value.size(); i += kItemSize) {
            const std::uint8_t* item = entry->value.data() + i;
            unsigned bone = 0;
            for (int b = 0; b < 4; ++b) bone |= unsigned(item[b]) << (8 * b);
            if (bone < record->boneCount && item[4] < kAxes.size() &&
                !std::memcmp(record->boneTable[bone].name, item + 5, kNameSize))
                Set(model, int(bone), Order(item[4]));
        }
    }
}

std::array<float, 3> Degrees(const d3dx::D3DXMATRIXF& matrix, Order order) noexcept {
    const auto& axes = kAxes[unsigned(order)];
    // Relabel (first, middle, last) as (Z, X, Y). An odd permutation
    // reverses rotation signs, since an axis of rotation is an axial vector.
    const int p[] = {axes[1], axes[2], axes[0]};
    const int parity = (p[0] + 1) % 3 == p[1] ? 1 : -1;
    const auto m = [&](int row, int col) { return double(matrix.m[p[row]][p[col]]); };
    const double cosine = std::hypot(m(2, 0), m(2, 2));
    const double x = std::atan2(-m(2, 1), cosine);
    const double y = cosine > 1e-6 ? std::atan2(m(2, 0), m(2, 2)) : std::atan2(-m(0, 2), m(0, 0));
    const double z = cosine > 1e-6 ? std::atan2(m(0, 1), m(1, 1)) : 0;
    std::array<float, 3> degrees{};
    const double angles[] = {x, y, z};
    for (int i = 0; i < 3; ++i)
        degrees[p[i]] = float(angles[i] * parity * kSign[p[i]] * 180 / kPi);
    return degrees;
}

bool Compose(Order order, const std::array<float, 3>& degrees, float* out) noexcept {
    auto& math = d3dx::Get();
    if (!math.Load()) return false;
    const auto& axes = kAxes[unsigned(order)];
    const auto apply = [&](int axis, d3dx::D3DXMATRIXF& target) {
        const float angle = float(double(degrees[axis]) * kSign[axis] * kPi / 180);
        switch (axis) {
        case 0: math.rotX(&target, angle); break;
        case 1: math.rotY(&target, angle); break;
        case 2: math.rotZ(&target, angle); break;
        }
    };
    for (float value : degrees) if (!std::isfinite(value)) return false;
    d3dx::D3DXMATRIXF rotation{}, axisMatrix{};
    apply(axes[0], rotation);
    for (int i = 1; i < 3; ++i) {
        apply(axes[i], axisMatrix);
        math.multiply(&rotation, &rotation, &axisMatrix);
    }
    math.quatFromMatrix(out, &rotation);
    return true;
}

} // namespace mikumikustudio::bone_euler
