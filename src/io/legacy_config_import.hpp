#pragma once

#include "../render/legacy_mme_assignment_text.hpp"
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mikumikustudio::legacy_config {

// Matches sdk/mms/include/mms/format_provider.h loss flag values without
// requiring Windows or host ABI headers in standalone/cross-platform builds.
inline constexpr std::uint32_t kLossNone = 0u;
inline constexpr std::uint32_t kLossPartial = 1u;
inline constexpr std::uint32_t kLossUnsupportedFeature = 2u;

inline constexpr std::size_t kMaxConfigBytes = 16u * 1024u * 1024u;

enum class ConfigFormat : std::uint8_t {
    Unknown = 0,
    Emm,
    Emd,
    Vmm,
    Vem,
};

enum class ImportStatus : std::uint8_t {
    Ok = 0,
    UnsupportedFormat,
    InvalidInput,
    TooLarge,
    UnsupportedVersion,
};

struct ProbeResult {
    ConfigFormat format = ConfigFormat::Unknown;
    bool supported = false;
    std::uint32_t confidence = 0;
    std::uint32_t lossFlags = kLossNone;
    std::string reason;
};

struct ObjectBinding {
    std::string key;
    std::string path;
};

struct EffectAssignment {
    std::string objectKey; // "PmdN", "AcsN", or "Default"
    std::int32_t subsetIndex = -1; // -1 means whole object
    bool visibilityFlag = false;   // true for ".show" rows
    std::string value;
};

struct OffscreenEffectSection {
    std::string targetName; // text after "Effect@"
    std::string owner;      // optional "Owner" entry
    std::vector<EffectAssignment> assignments;
};

struct EmdEntry {
    std::string section;
    std::string key;
    std::string value;
};

struct Diagnostic {
    std::size_t line = 0;
    std::string message;
};

struct VmmTargetRef {
    std::uint32_t kind = 0; // Matches mmv::TargetKind (0 = WholeModel, etc.)
    std::uint32_t modelSlot = 0;
    std::uint32_t elementIndex = 0;
    bool includeChildren = false;
    std::string elementName; // UTF-8
};

struct VmmLayerSpec {
    std::uint32_t layer = 0;
    bool enabled = true;
    std::string scriptPath; // UTF-8
    std::string entryPoint;
    float params[16]{};
    std::vector<VmmTargetRef> targets;
};

struct ImportCandidate {
    ImportStatus status = ImportStatus::InvalidInput;
    ConfigFormat format = ConfigFormat::Unknown;
    std::uint32_t lossFlags = kLossNone;
    bool crlf = false;
    std::vector<EmdEntry> infoEntries;
    std::vector<ObjectBinding> objects;
    std::vector<EffectAssignment> effects;
    std::vector<OffscreenEffectSection> offscreenSections;
    std::vector<EmdEntry> emdEntries;
    std::uint32_t vmmVersion = 0;
    std::vector<VmmLayerSpec> vmmLayers;
    std::uint32_t vemVersion = 0;
    std::vector<VmmLayerSpec> vemLayers;
    std::vector<std::string> unknownSections;
    std::vector<Diagnostic> diagnostics;
    // Raw source bytes retained for lossless rejection/unknown-data preservation.
    std::string preservedSource;
};

namespace detail {

namespace emm = native_mesh::legacy_mme_assignment_text::detail;

inline std::string LowerAsciiCopy(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (char c : value) out.push_back(emm::LowerAscii(c));
    return out;
}

inline std::string_view FileExtension(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    const auto name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 == name.size()) return {};
    return name.substr(dot);
}

inline bool ParseNonNegativeInt(std::string_view digits, std::int32_t& out) noexcept {
    if (!emm::Digits(digits) || digits.size() > 9) return false;
    std::uint64_t value = 0;
    for (char c : digits) value = value * 10u + static_cast<std::uint64_t>(c - '0');
    if (value > 0x7FFFFFFFu) return false;
    out = static_cast<std::int32_t>(value);
    return true;
}

inline std::string Unquote(std::string_view value) {
    value = emm::Trim(value);
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
        value = value.substr(1, value.size() - 2);
    return std::string(value);
}

inline bool ContainsNul(std::string_view bytes) noexcept {
    return bytes.find('\0') != std::string_view::npos;
}

inline bool IsSectionHeader(std::string_view trimmed, std::string_view& outName) noexcept {
    if (trimmed.size() < 2 || trimmed.front() != '[' || trimmed.back() != ']') return false;
    outName = emm::Trim(trimmed.substr(1, trimmed.size() - 2));
    return !outName.empty();
}

inline bool IsOffscreenHeader(std::string_view sectionName, std::string_view& outTarget) noexcept {
    constexpr std::string_view kPrefix = "Effect@";
    if (sectionName.size() <= kPrefix.size()) return false;
    if (!emm::Equal(sectionName.substr(0, kPrefix.size()), kPrefix)) return false;
    outTarget = emm::Trim(sectionName.substr(kPrefix.size()));
    return !outTarget.empty();
}

inline bool ParseEffectKey(std::string_view lhs,
                           std::string& outObjectKey,
                           std::int32_t& outSubset,
                           bool& outShow) {
    outSubset = -1;
    outShow = false;
    if (emm::Equal(lhs, std::string_view("Default"))) {
        outObjectKey = "Default";
        return true;
    }
    if (emm::Equal(lhs, std::string_view("Default.show"))) {
        outObjectKey = "Default";
        outShow = true;
        return true;
    }

    const auto bracket = lhs.find('[');
    const auto dot = lhs.find('.');
    std::size_t split = lhs.size();
    if (bracket != std::string_view::npos && bracket < split) split = bracket;
    if (dot != std::string_view::npos && dot < split) split = dot;

    const auto key = lhs.substr(0, split);
    if (!emm::ObjectKey(key)) return false;

    auto suffix = lhs.substr(split);
    if (!emm::EffectSuffix(suffix)) return false;
    if (!suffix.empty() && suffix.front() == '[') {
        const auto close = suffix.find(']');
        if (close == std::string_view::npos) return false;
        if (!ParseNonNegativeInt(suffix.substr(1, close - 1), outSubset)) return false;
        suffix.remove_prefix(close + 1);
    }
    if (emm::Equal(suffix, std::string_view(".show"))) outShow = true;
    outObjectKey.assign(key);
    return true;
}

inline bool HasDuplicateObjectKey(const std::vector<ObjectBinding>& objects,
                                  std::string_view key) noexcept {
    for (const auto& item : objects) {
        if (emm::Equal(std::string_view(item.key), key)) return true;
    }
    return false;
}

inline bool HasDuplicateOffscreen(const std::vector<OffscreenEffectSection>& sections,
                                  std::string_view target) noexcept {
    for (const auto& item : sections) {
        if (emm::Equal(std::string_view(item.targetName), target)) return true;
    }
    return false;
}

inline std::vector<std::string_view> SplitPipe(std::string_view text) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    for (;;) {
        const auto pos = text.find('|', start);
        if (pos == std::string_view::npos) {
            parts.push_back(text.substr(start));
            break;
        }
        parts.push_back(text.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

inline bool ParseUint32Strict(std::string_view text, std::uint32_t& out) noexcept {
    if (text.empty()) return false;
    std::uint64_t val = 0;
    for (char ch : text) {
        if (ch < '0' || ch > '9') return false;
        val = val * 10u + static_cast<std::uint64_t>(ch - '0');
        if (val > 0xFFFFFFFFULL) return false;
    }
    out = static_cast<std::uint32_t>(val);
    return true;
}

inline bool ParseFloatStrict(std::string_view text, float& out) {
    if (text.empty()) return false;
    if (text.front() == ' ' || text.front() == '\t') return false;
    std::string buf(text);
    errno = 0;
    char* end = nullptr;
    const float val = std::strtof(buf.c_str(), &end);
    if (errno == ERANGE || end != buf.c_str() + buf.size()) return false;
    if (!std::isfinite(val)) return false;
    out = val;
    return true;
}

} // namespace detail

inline ConfigFormat IdentifyFormat(std::string_view path) noexcept {
    const auto ext = detail::LowerAsciiCopy(detail::FileExtension(path));
    if (ext == ".emm") return ConfigFormat::Emm;
    if (ext == ".emd") return ConfigFormat::Emd;
    if (ext == ".vmm") return ConfigFormat::Vmm;
    if (ext == ".vem") return ConfigFormat::Vem;
    return ConfigFormat::Unknown;
}

inline ProbeResult ProbePath(std::string_view path) {
    ProbeResult result;
    result.format = IdentifyFormat(path);
    switch (result.format) {
        case ConfigFormat::Emm:
            result.supported = true;
            result.confidence = 90;
            result.lossFlags = kLossPartial;
            result.reason = "Explicit EMM inspection supported; unknown sections and runtime FX semantics are preserved as diagnostics.";
            break;
        case ConfigFormat::Emd:
            result.supported = true;
            result.confidence = 85;
            result.lossFlags = kLossPartial;
            result.reason = "Explicit EMD inspection supported; target object binding requires an active scene transaction.";
            break;
        case ConfigFormat::Vmm:
            result.supported = true;
            result.confidence = 85;
            result.lossFlags = kLossPartial;
            result.reason = "MMV.Deformer VMM inspection supported (v2-v4 Layer/Target schema); legacy binary VMM preserves raw bytes.";
            break;
        case ConfigFormat::Vem:
            result.supported = true;
            result.confidence = 80;
            result.lossFlags = kLossPartial;
            result.reason = "MMV.Preset VEM inspection supported (v1 single-model preset); binary/unknown VEM preserves raw bytes.";
            break;
        case ConfigFormat::Unknown:
        default:
            result.supported = false;
            result.confidence = 0;
            result.lossFlags = kLossUnsupportedFeature;
            result.reason = "Unrecognized legacy configuration extension.";
            break;
    }
    return result;
}

// Prepares an explicit, side-effect-free import candidate from in-memory bytes.
// Callers must never auto-overwrite source files or auto-apply effects without
// explicit user confirmation and a transactional commit.
inline ImportCandidate PrepareFromBytes(std::string_view path, std::string_view rawBytes) {
    ImportCandidate candidate;
    candidate.format = IdentifyFormat(path);
    if (candidate.format == ConfigFormat::Unknown) {
        candidate.status = ImportStatus::UnsupportedFormat;
        candidate.lossFlags = kLossUnsupportedFeature;
        candidate.diagnostics.push_back({0, "Unsupported configuration format extension."});
        return candidate;
    }
    if (rawBytes.size() > kMaxConfigBytes) {
        candidate.status = ImportStatus::TooLarge;
        candidate.lossFlags = kLossUnsupportedFeature;
        candidate.diagnostics.push_back({0, "Configuration exceeds maximum allowed size (16 MiB)."});
        return candidate;
    }
    if (rawBytes.empty()) {
        candidate.status = ImportStatus::InvalidInput;
        candidate.lossFlags = kLossNone;
        candidate.diagnostics.push_back({0, "Configuration content is empty."});
        return candidate;
    }

    // Preserve raw source for lossless rollback / unknown-data retention.
    candidate.preservedSource.assign(rawBytes);

    if (candidate.format == ConfigFormat::Vem) {
        if (rawBytes.find('\0') != std::string_view::npos) {
            candidate.status = ImportStatus::UnsupportedVersion;
            candidate.lossFlags = kLossUnsupportedFeature;
            candidate.diagnostics.push_back({0, "Binary or NUL-containing VEM is not an MMV.Preset text file; raw bytes preserved unchanged."});
            return candidate;
        }
        const auto doc = detail::emm::WithoutBom(rawBytes);
        bool sawHeader = false;
        bool sawVersion = false;
        std::size_t crlfCount = 0;
        std::size_t lfCount = 0;
        bool firstCrlf = false;
        for (std::size_t offset = 0, lineNo = 1; offset < doc.size(); ++lineNo) {
            const auto line = detail::emm::ReadLine(doc, offset);
            if (line.next > offset && doc[line.next - 1] == '\n') {
                const bool crlf = line.next - offset > 1 && doc[line.next - 2] == '\r';
                if (!lfCount && !crlfCount) firstCrlf = crlf;
                if (crlf) ++crlfCount;
                else ++lfCount;
            }
            const auto trimmed = detail::emm::Trim(line.text);
            offset = line.next;
            if (trimmed.empty()) continue;
            if (trimmed == "[MMV.Preset]") {
                sawHeader = true;
                continue;
            }
            if (trimmed.rfind("Version=", 0) == 0) {
                std::uint32_t ver = 0;
                if (!detail::ParseUint32Strict(trimmed.substr(8), ver) || ver != 1u) {
                    candidate.status = ImportStatus::UnsupportedVersion;
                    candidate.lossFlags = kLossUnsupportedFeature;
                    candidate.diagnostics.push_back({lineNo, "Unsupported MMV.Preset VEM Version=; raw bytes preserved unchanged."});
                    return candidate;
                }
                candidate.vemVersion = ver;
                sawVersion = true;
                continue;
            }
            if (trimmed.rfind("Target=", 0) == 0) {
                if (candidate.vemLayers.empty()) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Ignored orphan Target= before Layer= in VEM."});
                    continue;
                }
                const auto parts = detail::SplitPipe(trimmed.substr(7));
                if (parts.size() < 3 || parts.size() > 4) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Malformed Target= line in VEM."});
                    continue;
                }
                VmmTargetRef target;
                std::uint32_t kind = 0;
                if (!detail::ParseUint32Strict(parts[0], kind) || kind > 2u ||
                    !detail::ParseUint32Strict(parts[1], target.elementIndex)) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Invalid numeric field in VEM Target=."});
                    continue;
                }
                target.kind = kind;
                target.modelSlot = 0xFFFFFFFFu;
                target.includeChildren = (parts[2] != "0");
                if (parts.size() == 4) target.elementName.assign(parts[3]);
                candidate.vemLayers.back().targets.push_back(std::move(target));
                continue;
            }
            if (trimmed.rfind("Layer=", 0) == 0) {
                const auto parts = detail::SplitPipe(trimmed.substr(6));
                if (parts.size() < 4 || parts.size() > 20) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Malformed Layer= line in VEM."});
                    continue;
                }
                VmmLayerSpec spec;
                if (!detail::ParseUint32Strict(parts[0], spec.layer)) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Invalid layer index in VEM Layer=."});
                    continue;
                }
                spec.enabled = (parts[1] != "0");
                spec.scriptPath.assign(parts[2]);
                spec.entryPoint.assign(parts[3]);
                for (std::size_t i = 0; i < 16 && 4 + i < parts.size(); ++i) {
                    float val = 0.0f;
                    if (!detail::ParseFloatStrict(parts[4 + i], val)) {
                        candidate.lossFlags |= kLossPartial;
                        candidate.diagnostics.push_back({lineNo, "Invalid float parameter in VEM Layer=."});
                        val = 0.0f;
                    }
                    spec.params[i] = val;
                }
                candidate.vemLayers.push_back(std::move(spec));
                continue;
            }
            candidate.lossFlags |= kLossPartial;
            candidate.diagnostics.push_back({lineNo, "Ignored unrecognized line in VEM."});
        }
        candidate.crlf = crlfCount > lfCount || (crlfCount == lfCount && firstCrlf);
        if (!sawHeader || !sawVersion) {
            candidate.status = ImportStatus::UnsupportedVersion;
            candidate.lossFlags = kLossUnsupportedFeature;
            candidate.diagnostics.push_back({0, "Unrecognized VEM variant (missing [MMV.Preset] header or Version=1); raw bytes preserved unchanged."});
            return candidate;
        }
        candidate.status = ImportStatus::Ok;
        return candidate;
    }

    if (candidate.format == ConfigFormat::Vmm) {
        if (rawBytes.find('\0') != std::string_view::npos) {
            candidate.status = ImportStatus::UnsupportedVersion;
            candidate.lossFlags = kLossUnsupportedFeature;
            candidate.diagnostics.push_back({0, "Binary or NUL-containing VMM is not an MMV.Deformer text file; raw bytes preserved unchanged."});
            return candidate;
        }
        const auto doc = detail::emm::WithoutBom(rawBytes);
        bool sawHeader = false;
        std::size_t crlfCount = 0;
        std::size_t lfCount = 0;
        bool firstCrlf = false;
        for (std::size_t offset = 0, lineNo = 1; offset < doc.size(); ++lineNo) {
            const auto line = detail::emm::ReadLine(doc, offset);
            if (line.next > offset && doc[line.next - 1] == '\n') {
                const bool crlf = line.next - offset > 1 && doc[line.next - 2] == '\r';
                if (!lfCount && !crlfCount) firstCrlf = crlf;
                if (crlf) ++crlfCount;
                else ++lfCount;
            }
            offset = line.next;
            const auto trimmed = detail::emm::Trim(line.text);
            if (trimmed.empty() || trimmed.front() == ';' || trimmed.front() == '#') continue;
            std::string_view secName;
            if (detail::IsSectionHeader(trimmed, secName)) {
                if (detail::emm::Equal(secName, std::string_view("MMV.Deformer"))) {
                    sawHeader = true;
                } else {
                    candidate.unknownSections.emplace_back(secName);
                    candidate.lossFlags |= kLossPartial;
                }
                continue;
            }
            if (trimmed.rfind("Version=", 0) == 0) {
                std::uint32_t ver = 0;
                if (!detail::ParseUint32Strict(detail::emm::Trim(trimmed.substr(8)), ver)) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Invalid Version value in VMM."});
                } else {
                    candidate.vmmVersion = ver;
                }
                continue;
            }
            if (trimmed.rfind("Target=", 0) == 0) {
                if (candidate.vmmLayers.empty()) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Ignored orphan Target= line before any Layer= in VMM."});
                    continue;
                }
                const auto parts = detail::SplitPipe(trimmed.substr(7));
                if (parts.size() < 4) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Ignored malformed Target= line in VMM (expected >= 4 fields)."});
                    continue;
                }
                VmmTargetRef target;
                if (!detail::ParseUint32Strict(parts[0], target.kind) ||
                    !detail::ParseUint32Strict(parts[1], target.modelSlot) ||
                    !detail::ParseUint32Strict(parts[2], target.elementIndex)) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Ignored Target= line with invalid numeric fields in VMM."});
                    continue;
                }
                target.includeChildren = (parts[3] != "0");
                if (parts.size() >= 5) target.elementName.assign(parts[4]);
                candidate.vmmLayers.back().targets.push_back(std::move(target));
                continue;
            }
            if (trimmed.rfind("Layer=", 0) == 0) {
                const auto parts = detail::SplitPipe(trimmed.substr(6));
                if (parts.size() < 4) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Ignored malformed Layer= line in VMM (expected >= 4 fields)."});
                    continue;
                }
                VmmLayerSpec spec;
                std::uint32_t legacySlot = 0xFFFFFFFFu;
                if (!detail::ParseUint32Strict(parts[0], spec.layer) ||
                    !detail::ParseUint32Strict(parts[1], legacySlot)) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Ignored Layer= line with invalid layer/slot in VMM."});
                    continue;
                }
                spec.enabled = (parts[2] != "0");
                spec.scriptPath.assign(parts[3]);
                if (parts.size() >= 5) spec.entryPoint.assign(parts[4]);
                for (std::size_t i = 0; i < 16 && 5 + i < parts.size(); ++i) {
                    float val = 0.0f;
                    if (!detail::ParseFloatStrict(parts[5 + i], val)) {
                        candidate.lossFlags |= kLossPartial;
                        candidate.diagnostics.push_back({lineNo, "Invalid float parameter in VMM Layer=."});
                        val = 0.0f;
                    }
                    spec.params[i] = val;
                }
                if (legacySlot != 0xFFFFFFFFu) {
                    VmmTargetRef legacyTarget;
                    legacyTarget.kind = 0u; // WholeModel
                    legacyTarget.modelSlot = legacySlot;
                    spec.targets.push_back(std::move(legacyTarget));
                }
                candidate.vmmLayers.push_back(std::move(spec));
                continue;
            }
            candidate.lossFlags |= kLossPartial;
            candidate.diagnostics.push_back({lineNo, "Ignored unrecognized line in VMM."});
        }
        candidate.crlf = crlfCount > lfCount || (crlfCount == lfCount && firstCrlf);
        if (!sawHeader && candidate.vmmLayers.empty()) {
            candidate.status = ImportStatus::UnsupportedVersion;
            candidate.lossFlags = kLossUnsupportedFeature;
            candidate.diagnostics.push_back({0, "Unrecognized VMM variant (missing [MMV.Deformer] header and Layer= records); raw bytes preserved unchanged."});
            return candidate;
        }
        candidate.status = ImportStatus::Ok;
        return candidate;
    }

    if (detail::ContainsNul(rawBytes)) {
        candidate.status = ImportStatus::InvalidInput;
        candidate.lossFlags = kLossNone;
        candidate.diagnostics.push_back({0, "Text configuration contains embedded NUL bytes."});
        return candidate;
    }

    if (candidate.format == ConfigFormat::Emm) {
        const auto doc = detail::emm::WithoutBom(rawBytes);
        const auto sections = detail::emm::FindSections(doc);
        if (!sections) {
            candidate.status = ImportStatus::InvalidInput;
            candidate.diagnostics.push_back({0, "Malformed EMM file: duplicate [Object] or [Effect] section."});
            return candidate;
        }
        candidate.crlf = sections->crlf;
        if (!sections->objects && !sections->effect) {
            candidate.status = ImportStatus::InvalidInput;
            candidate.diagnostics.push_back({0, "Malformed EMM file: missing both [Object] and [Effect] sections."});
            return candidate;
        }

        enum class ActiveSection { None, Info, Object, Effect, Offscreen, Unknown };
        ActiveSection active = ActiveSection::None;
        std::size_t offscreenIdx = 0;

        for (std::size_t offset = 0, lineNo = 1; offset < doc.size(); ++lineNo) {
            const auto line = detail::emm::ReadLine(doc, offset);
            offset = line.next;
            const auto trimmed = detail::emm::Trim(line.text);
            if (trimmed.empty() || trimmed.front() == ';' || trimmed.front() == '#') continue;

            std::string_view secName;
            if (detail::IsSectionHeader(trimmed, secName)) {
                std::string_view offTarget;
                if (detail::emm::Equal(secName, std::string_view("Info"))) {
                    active = ActiveSection::Info;
                } else if (detail::emm::Equal(secName, std::string_view("Object"))) {
                    active = ActiveSection::Object;
                } else if (detail::emm::Equal(secName, std::string_view("Effect"))) {
                    active = ActiveSection::Effect;
                } else if (detail::IsOffscreenHeader(secName, offTarget)) {
                    if (detail::HasDuplicateOffscreen(candidate.offscreenSections, offTarget)) {
                        candidate.lossFlags |= kLossPartial;
                        candidate.diagnostics.push_back({lineNo, "Duplicate offscreen section: [Effect@" + std::string(offTarget) + "]"});
                        active = ActiveSection::Unknown;
                    } else {
                        offscreenIdx = candidate.offscreenSections.size();
                        candidate.offscreenSections.push_back({std::string(offTarget), {}, {}});
                        active = ActiveSection::Offscreen;
                    }
                } else {
                    candidate.unknownSections.emplace_back(secName);
                    candidate.lossFlags |= kLossPartial;
                    active = ActiveSection::Unknown;
                }
                continue;
            }

            if (active == ActiveSection::None || active == ActiveSection::Unknown) continue;

            const auto eq = trimmed.find('=');
            if (eq == std::string_view::npos) {
                candidate.lossFlags |= kLossPartial;
                candidate.diagnostics.push_back({lineNo, "Ignored non-assignment line in EMM section."});
                continue;
            }
            const auto lhs = detail::emm::Trim(trimmed.substr(0, eq));
            const auto value = detail::Unquote(trimmed.substr(eq + 1));

            if (active == ActiveSection::Info) {
                candidate.infoEntries.push_back({"Info", std::string(lhs), value});
                continue;
            }

            if (active == ActiveSection::Object) {
                if (!detail::emm::ObjectKey(lhs)) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Ignored non-object key in [Object]: " + std::string(lhs)});
                    continue;
                }
                if (detail::HasDuplicateObjectKey(candidate.objects, lhs)) {
                    candidate.status = ImportStatus::InvalidInput;
                    candidate.objects.clear();
                    candidate.effects.clear();
                    candidate.offscreenSections.clear();
                    candidate.diagnostics.push_back({lineNo, "Duplicate object key in [Object]: " + std::string(lhs)});
                    return candidate;
                }
                if (value.empty()) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Skipped empty path for object key: " + std::string(lhs)});
                    continue;
                }
                candidate.objects.push_back({std::string(lhs), value});
                continue;
            }

            if (active == ActiveSection::Effect) {
                std::string objKey;
                std::int32_t subset = -1;
                bool showFlag = false;
                if (!detail::ParseEffectKey(lhs, objKey, subset, showFlag)) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Ignored unrecognized [Effect] key: " + std::string(lhs)});
                    continue;
                }
                candidate.effects.push_back({std::move(objKey), subset, showFlag, value});
                continue;
            }

            if (active == ActiveSection::Offscreen) {
                auto& section = candidate.offscreenSections[offscreenIdx];
                if (detail::emm::Equal(lhs, std::string_view("Owner"))) {
                    if (!section.owner.empty()) {
                        candidate.lossFlags |= kLossPartial;
                        candidate.diagnostics.push_back({lineNo, "Duplicate Owner entry in [Effect@" + section.targetName + "]; kept first value."});
                    } else {
                        section.owner = value;
                    }
                    continue;
                }
                std::string objKey;
                std::int32_t subset = -1;
                bool showFlag = false;
                if (!detail::ParseEffectKey(lhs, objKey, subset, showFlag)) {
                    candidate.lossFlags |= kLossPartial;
                    candidate.diagnostics.push_back({lineNo, "Ignored unrecognized [Effect@" + section.targetName + "] key: " + std::string(lhs)});
                    continue;
                }
                section.assignments.push_back({std::move(objKey), subset, showFlag, value});
            }
        }

        candidate.status = ImportStatus::Ok;
        return candidate;
    }

    // ConfigFormat::Emd
    const auto doc = detail::emm::WithoutBom(rawBytes);
    std::string currentSection;
    std::size_t crlfCount = 0;
    std::size_t lfCount = 0;
    bool firstCrlf = false;
    for (std::size_t offset = 0, lineNo = 1; offset < doc.size(); ++lineNo) {
        const auto line = detail::emm::ReadLine(doc, offset);
        if (line.next > offset && doc[line.next - 1] == '\n') {
            const bool crlf = line.next - offset > 1 && doc[line.next - 2] == '\r';
            if (!lfCount && !crlfCount) firstCrlf = crlf;
            if (crlf) ++crlfCount;
            else ++lfCount;
        }
        offset = line.next;
        const auto trimmed = detail::emm::Trim(line.text);
        if (trimmed.empty() || trimmed.front() == ';' || trimmed.front() == '#') continue;
        std::string_view secName;
        if (detail::IsSectionHeader(trimmed, secName)) {
            currentSection.assign(secName);
            if (!detail::emm::Equal(secName, std::string_view("Info")) &&
                !detail::emm::Equal(secName, std::string_view("Effect"))) {
                candidate.unknownSections.emplace_back(secName);
                candidate.lossFlags |= kLossPartial;
            }
            continue;
        }
        const auto eq = trimmed.find('=');
        if (eq == std::string_view::npos) {
            candidate.lossFlags |= kLossPartial;
            candidate.diagnostics.push_back({lineNo, "Ignored non-assignment line in EMD."});
            continue;
        }
        const auto key = detail::emm::Trim(trimmed.substr(0, eq));
        if (key.empty()) {
            candidate.lossFlags |= kLossPartial;
            candidate.diagnostics.push_back({lineNo, "Ignored empty key in EMD."});
            continue;
        }
        const auto value = detail::Unquote(trimmed.substr(eq + 1));
        candidate.emdEntries.push_back({currentSection, std::string(key), value});
    }
    candidate.crlf = crlfCount > lfCount || (crlfCount == lfCount && firstCrlf);
    if (candidate.emdEntries.empty()) {
        candidate.status = ImportStatus::InvalidInput;
        candidate.diagnostics.push_back({0, "EMD file contains no readable key=value entries."});
        return candidate;
    }
    candidate.status = ImportStatus::Ok;
    return candidate;
}

} // namespace mikumikustudio::legacy_config
