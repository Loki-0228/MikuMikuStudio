#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "../plugins/localization_service.hpp"

#include <unordered_map>

namespace mikumikustudio::text_encoding {
namespace {
struct NameEntry {
    const wchar_t* japanese;
    const wchar_t* english;
    const wchar_t* alias;
};

constexpr NameEntry kBones[] = {
#include "bone_name_dictionary.inc"
};
constexpr NameEntry kMorphs[] = {
#include "morph_name_dictionary.inc"
};

std::wstring FoldEnglish(std::wstring text) {
    // Independent of the process locale. Do not normalize Japanese names or
    // invent matches for custom suffixes, punctuation, and full-width digits.
    for (auto& ch : text)
        if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
    return text;
}

struct Dictionary {
    std::unordered_map<std::wstring, const NameEntry*> japanese;
    std::unordered_map<std::wstring, const NameEntry*> english;
    std::unordered_map<std::wstring, const NameEntry*> foldedEnglish;

    template <std::size_t N>
    explicit Dictionary(const NameEntry (&entries)[N]) {
        for (const auto& entry : entries) {
            // First definition wins when the supplied dictionary has duplicate
            // names. Japanese spellings take precedence over English aliases.
            japanese.emplace(entry.japanese, &entry);
            for (const auto* name : {entry.english, entry.alias}) {
                if (!*name) continue;
                english.emplace(name, &entry);
                foldedEnglish.emplace(FoldEnglish(name), &entry);
            }
        }
    }

    const NameEntry* Find(const std::wstring& name) const {
        auto found = japanese.find(name);
        if (found != japanese.end()) return found->second;
        found = english.find(name);
        if (found != english.end()) return found->second;
        found = foldedEnglish.find(FoldEnglish(name));
        return found != foldedEnglish.end() ? found->second : nullptr;
    }
};

const Dictionary& Bones() { static const Dictionary dictionary(kBones); return dictionary; }
const Dictionary& Morphs() { static const Dictionary dictionary(kMorphs); return dictionary; }

const NameEntry* Find(const Dictionary& dictionary, const std::wstring& preferred,
                      const std::wstring& alternate) {
    const auto* entry = dictionary.Find(preferred);
    return entry ? entry : dictionary.Find(alternate);
}

std::wstring Label(const NameEntry* entry, const std::wstring& original, bool english) {
    return entry ? (english ? entry->english : entry->japanese) : original;
}

bool TryRuleTableLabel(const char* scopeId, const std::wstring& preferred,
                       const std::wstring& alternate, std::wstring& out) {
    auto& loc = plugins::GlobalLocalizationService();
    auto tryOne = [&](const std::wstring& candidate) -> bool {
        if (candidate.empty()) return false;
        try {
            const std::string utf8 = plugins::Utf8(candidate);
            std::string translated;
            if (!loc.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, scopeId,
                                        MMS_I18N_KIND_READ_VALUE, utf8, translated)) {
                return false;
            }
            out = plugins::Wide(translated);
            return true;
        } catch (...) {
            return false;
        }
    };
    if (tryOne(preferred)) return true;
    if (alternate != preferred && tryOne(alternate)) return true;
    return false;
}
}

std::wstring BoneLabel(const mdl::BoneRecord& bone, bool english) {
    const auto original = BoneName(bone, english);
    if (!gModelNameAutoTranslation) return original;
    const auto alternate = BoneName(bone, !english);
    std::wstring ruled;
    if (TryRuleTableLabel("mms.model.bone", original, alternate, ruled)) return ruled;
    return Label(Find(Bones(), original, alternate), original, english);
}

std::wstring MorphLabel(const mdl::MorphRecord& morph, bool english) {
    const auto original = MorphName(morph, english);
    if (!gModelNameAutoTranslation) return original;
    const auto alternate = MorphName(morph, !english);
    std::wstring ruled;
    if (TryRuleTableLabel("mms.model.morph", original, alternate, ruled)) return ruled;
    return Label(Find(Morphs(), original, alternate), original, english);
}

std::wstring DisplayGroupLabel(const mdl::DisplayGroup& group, bool english) {
    const auto original = DisplayGroupName(group, english);
    if (!gModelNameAutoTranslation) return original;
    const auto alternate = DisplayGroupName(group, !english);
    std::wstring ruled;
    if (TryRuleTableLabel("mms.model.group", original, alternate, ruled)) return ruled;
    const auto* entry = Find(Bones(), original, alternate);
    if (!entry) entry = Find(Morphs(), original, alternate);
    return Label(entry, original, english);
}

std::wstring MaterialLabel(const mdl::ModelRecord& model, std::size_t index, bool english) {
    return MaterialTextLabel(MaterialName(model, index, false), MaterialName(model, index, true), english);
}
std::wstring MaterialTextLabel(const std::wstring& native, const std::wstring& alternateName, bool english) {
    const auto& preferred = english ? alternateName : native;
    const auto& alternate = english ? native : alternateName;
    const auto& original = preferred.empty() ? alternate : preferred;
    if (!gModelNameAutoTranslation) return original;
    std::wstring ruled;
    if (TryRuleTableLabel("mms.model.material", original, alternate, ruled)) return ruled;
    const auto* entry = Find(Bones(), original, alternate);
    if (!entry) entry = Find(Morphs(), original, alternate);
    return Label(entry, original, english);
}
}
