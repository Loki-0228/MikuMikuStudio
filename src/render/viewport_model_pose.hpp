#pragma once

#include "mikumikustudio/display_preview.hpp"
#include "../main/material_name_snapshot.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace mikumikustudio {

// Capture on the owner thread before publishing the frame. Readers need
// neither the live model nor the editor thread's display_preview state.
class ViewportModelPose {
    struct Names {
        std::array<std::wstring, 2> names;
        char native[sizeof(mdl::BoneRecord::name)]{};
        char english[sizeof(mdl::BoneRecord::nameEn)]{};
        bool legacy = true;

        // PMX stores authoritative Unicode names, even when the mirror in
        // the fixed fields is truncated. Both kinds of input can change in
        // place. Reuse the decoded pair only when its contents still match.
        template<class Record>
        void Capture(const Record& record, std::wstring (*decode)(const Record&, bool)) {
            static_assert(sizeof(record.name) == sizeof(native) && sizeof(record.nameEn) == sizeof(english));
            const auto* jp = record.jpText && *record.jpText ? record.jpText : nullptr;
            const auto* en = record.enText && *record.enText ? record.enText : nullptr;
            if (jp || en) {
                if (!legacy && std::wcscmp(names[0].c_str(), jp ? jp : en) == 0 &&
                    std::wcscmp(names[1].c_str(), en ? en : jp) == 0) return;
            } else if (legacy && std::memcmp(native, record.name, sizeof(native)) == 0 &&
                       std::memcmp(english, record.nameEn, sizeof(english)) == 0) {
                return;
            }
            names = {decode(record, false), decode(record, true)};
            legacy = !jp && !en;
            if (legacy) {
                std::memcpy(native, record.name, sizeof(native));
                std::memcpy(english, record.nameEn, sizeof(english));
            }
        }
        bool Matches(std::wstring_view name) const noexcept {
            return name == names[0] || name == names[1];
        }
    };

    std::vector<Names> boneNames_, morphNames_;
    std::vector<std::array<float, 16>> matrices_;
    std::vector<float> weights_;
    text_encoding::MaterialNameSnapshot materialNames_;

public:
    void Capture(const mdl::ModelRecord& model) {
        if ((model.boneCount && !model.boneTable) || (model.morphCount && !model.morphs) ||
            (display_preview::Active(model) && !display_preview::drawing->bones.empty() &&
             display_preview::drawing->bones.size() != model.boneCount))
            throw std::runtime_error("Incomplete viewport model pose");

        materialNames_ = text_encoding::CaptureMaterialNames(model);
        boneNames_.resize(model.boneCount);
        matrices_.resize(model.boneCount);
        const auto* bones = display_preview::Bones(model);
        for (std::uint32_t i = 0; i < model.boneCount; ++i) {
            boneNames_[i].Capture(model.boneTable[i], text_encoding::BoneName);
            // Row-major Translation(position) * matInit changes only row 3.
            const auto* p = bones[i].position;
            const auto* m = bones[i].matInit;
            auto& out = matrices_[i];
            std::memcpy(out.data(), m, 12 * sizeof(float));
            for (int c = 0; c < 4; ++c)
                out[12 + c] = p[0] * m[c] + p[1] * m[4 + c] + p[2] * m[8 + c] + m[12 + c];
        }
        morphNames_.resize(model.morphCount);
        weights_.resize(model.morphCount);
        for (std::uint32_t i = 0; i < model.morphCount; ++i) {
            morphNames_[i].Capture(model.morphs[i], text_encoding::MorphName);
            weights_[i] = model.morphs[i].value;
        }
    }

    const wchar_t* MaterialName(std::uint32_t index) const noexcept {
        if (!materialNames_ || index >= materialNames_->size()) return L"";
        const auto& pair = (*materialNames_)[index];
        return (pair[0].empty() ? pair[1] : pair[0]).c_str();
    }

    const float* Matrix(std::uint32_t bone) const noexcept {
        return bone < matrices_.size() ? matrices_[bone].data() : nullptr;
    }

    bool Find(std::wstring_view name, const float*& matrix, float& morph) const noexcept {
        if (name.empty()) return false;
        // Preserve the original order across languages and duplicate names.
        for (std::size_t i = 0; i < boneNames_.size(); ++i) {
            if (!boneNames_[i].Matches(name)) continue;
            matrix = matrices_[i].data();
            return true;
        }
        for (std::size_t i = 0; i < morphNames_.size(); ++i) {
            if (!morphNames_[i].Matches(name)) continue;
            matrix = nullptr;
            morph = weights_[i];
            return true;
        }
        return false;
    }
};

} // namespace mikumikustudio
