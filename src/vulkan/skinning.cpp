#include "skinning.hpp"
#include "device_view.hpp"
#include "core/skeleton.hpp"
#include "mikumikustudio/qdef_skinning.hpp"
#include "skin_spv.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace mikumikustudio::vulkan {

Skinning::Skinning(const std::string& device, bool allowSoftware, bool graphics)
    : compute_(mms_skin_spv, std::size(mms_skin_spv), device, graphics) {
    if (compute_.Software() && !allowSoftware)
        throw std::runtime_error("Vulkan device " + compute_.DeviceName() +
                                 " is software. Use --allow-software to run on it.");
}

Skinning::Skinning(DeviceView borrowed)
    : compute_(mms_skin_spv, std::size(mms_skin_spv), borrowed) {}

void Skinning::Deform(const core::Model& model, const std::vector<core::Matrix>& skin,
                      std::vector<core::Vec3>& positions, std::vector<core::Vec3>& normals) {
    const auto count = model.vertices.size();
    if (positions.size() != count || normals.size() != count || skin.size() != model.bones.size())
        throw std::invalid_argument("inconsistent skinning input sizes");
    if (!count) return;
    if (count > std::numeric_limits<std::uint32_t>::max() ||
        skin.size() > std::size_t(std::numeric_limits<std::int32_t>::max()))
        throw std::length_error("skinning input exceeds the shader index range");

    vertices_.resize(count);
    results_.resize(count);
    // Even an all-zero QDEF with no references needs a valid descriptor.
    bones_.resize(std::max<std::size_t>(skin.size(), 1));
    for (std::size_t i = 0; i < skin.size(); ++i) {
        const auto& matrix = skin[i];
        for (float x : matrix)
            if (!std::isfinite(x)) throw std::invalid_argument("non-finite skin matrix");
        auto& out = bones_[i];
        for (int j = 0; j < 4; ++j)
            std::copy_n(matrix.data() + 4*j, 4, out.rows[j].begin());
        affine::BoneAux aux;
        float rigid[4], qdef[4];
        core::RowRotation(rigid, matrix.data());
        affine::PrecomputeBone(matrix.data(), rigid, aux);
        std::copy_n(aux.rotation, 4, out.rotation.begin());
        // SDEF and QDEF have distinct quaternion sign conventions at a half turn.
        if (!affine::QdefRotation(matrix.data(), aux, qdef)) std::fill_n(qdef, 4, 0.f);
        for (int j = 0; j < 3; ++j) {
            std::copy_n(aux.stretch + 3*j, 3, out.stretch[j].begin());
            std::copy_n(aux.normalMatrix + 3*j, 3, out.normals[j].begin());
            out.stretch[j][3] = qdef[j];
        }
        out.normals[0][3] = (aux.flags & affine::kBoneFlagAffine) ? 1.f : 0.f;
        out.normals[1][3] = qdef[3];
    }
    using Type = mdl::PmxWeightType;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& source = model.vertices[i];
        const auto type = source.weightType;
        if (type > Type::qdef) throw std::invalid_argument("invalid vertex weight type");
        auto& target = vertices_[i];
        const int lanes = type == Type::bdef1 ? 1 : (type == Type::bdef2 || type == Type::sdef) ? 2 : 4;
        for (int j = 0; j < 4; ++j) {
            const auto index = j < lanes ? source.bone[j] : -1;
            const auto weight = j < lanes ? source.weight[j] : 0.f;
            const bool unused = index == -1 && !weight && lanes != 1;
            if (j < lanes && !unused && (index < 0 || std::size_t(index) >= skin.size()))
                throw std::invalid_argument("invalid vertex bone");
            if (!std::isfinite(weight)) throw std::invalid_argument("non-finite vertex weight");
            target.bones[j] = index;
            target.weights[j] = weight;
        }
        std::copy_n(positions[i].data(), 3, target.position.begin());
        target.position[3] = static_cast<float>(type);
        std::copy_n(source.normal, 3, target.normal.begin());
        if (type == Type::sdef) {
            std::copy_n(source.sdef.center, 3, target.center.begin());
            std::copy_n(source.sdef.r0Offset, 3, target.r0.begin());
            std::copy_n(source.sdef.r1Offset, 3, target.r1.begin());
        }
    }
    compute_.Run(vertices_.data(), count * sizeof(Vertex), bones_.data(), bones_.size() * sizeof(Bone),
                 results_.data(), count * sizeof(Result), static_cast<std::uint32_t>(count));
    for (const auto& item : results_)
        for (int c = 0; c < 3; ++c)
            if (!std::isfinite(item.position[c]) || !std::isfinite(item.normal[c]))
                throw std::runtime_error("non-finite Vulkan skinning result");
    for (std::size_t i = 0; i < count; ++i) {
        std::copy_n(results_[i].position.begin(), 3, positions[i].begin());
        std::copy_n(results_[i].normal.begin(), 3, normals[i].begin());
    }
}

} // namespace mikumikustudio::vulkan
