#pragma once

#include "legacy_mme_assignment_text.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <tuple>
#include <utility>

namespace mikumikustudio::native_mesh::legacy_mme_assignment_text {

using StableObjectId = std::pair<std::uint64_t, std::uint64_t>;

template<class Char>
using EffectObjects = std::map<std::basic_string<Char>, StableObjectId>;

namespace offscreen_detail {

using detail::View;
using detail::Range;
constexpr std::size_t kMaxDocumentBytes = 4 * 1024 * 1024;
constexpr std::size_t kMaxPages = 4096;

template<class Char>
std::optional<View<Char>> Heading(View<Char> line) {
    line = detail::Trim(line);
    if (line.size() < 2 || line.front() != '[' || line.back() != ']') return std::nullopt;
    return detail::Trim(line.substr(1, line.size() - 2));
}

template<class Char>
View<Char> ResourceBase(View<Char> name) {
    std::size_t length = 0;
    for (Char ch : name) {
        const bool word = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
            (ch >= '0' && ch <= '9') || ch == '_';
        if (!word) break;
        ++length;
    }
    if (!length || length == name.size()) return name.substr(0, length);
    const auto suffix = name.substr(length);
    if (suffix.size() >= 3 && suffix.front() == '(' && suffix.back() == ')' &&
        detail::Digits(suffix.substr(1, suffix.size() - 2))) return name.substr(0, length);
    return {};
}

template<class Char>
View<Char> PageName(View<Char> heading) {
    if (!detail::Equal(heading.substr(0, 7), std::string_view("Effect@"))) return {};
    const auto name = heading.substr(7);
    return ResourceBase(name).empty() ? View<Char>{} : name;
}

template<class Char>
struct Owner {
    View<Char> object;
    std::int32_t material;
    View<Char> parent;
};

template<class Char>
std::optional<Owner<Char>> ParseOwner(View<Char> value) {
    const auto parentAt = value.find('@');
    const auto member = value.substr(0, parentAt);
    const auto materialAt = member.find('[');
    const auto object = member.substr(0, materialAt);
    if (!detail::ObjectKey(object)) return std::nullopt;

    std::int32_t material = -1;
    if (materialAt != member.npos) {
        if (member.back() != ']') return std::nullopt;
        const auto digits = member.substr(materialAt + 1, member.size() - materialAt - 2);
        if (!detail::Digits(digits)) return std::nullopt;
        material = 0;
        for (Char ch : digits) {
            const auto digit = static_cast<std::int32_t>(ch - '0');
            if (material > ((std::numeric_limits<std::int32_t>::max)() - digit) / 10) return std::nullopt;
            material = material * 10 + digit;
        }
    }
    const auto parent = parentAt == value.npos ? View<Char>{} : value.substr(parentAt + 1);
    if (parentAt != value.npos && ResourceBase(parent).empty()) return std::nullopt;
    return Owner<Char>{object, material, parent};
}

template<class Char>
struct Page {
    View<Char> name;
    Range body;
    std::optional<Owner<Char>> owner;
    std::size_t identity = 0;
};

template<class Char>
struct Document {
    std::vector<Page<Char>> pages;
    std::optional<Range> main;
    bool ambiguousMain = false;
};

template<class Char>
std::optional<Document<Char>> ParsePages(View<Char> document) {
    Document<Char> result;
    auto& pages = result.pages;
    bool inPage = false;
    bool inMain = false;
    bool sawOwner = false;
    for (std::size_t offset = 0; offset < document.size();) {
        const auto line = detail::ReadLine(document, offset);
        const auto text = offset ? line.text : detail::WithoutBom(line.text);
        if (const auto heading = Heading(text)) {
            if (inPage) pages.back().body.end = offset;
            if (inMain) result.main->end = offset;
            inMain = detail::Equal(*heading, std::string_view("Effect"));
            if (inMain) {
                result.ambiguousMain |= result.main.has_value();
                result.main = Range{line.next, document.size()};
            }
            const auto name = PageName(*heading);
            inPage = !name.empty();
            sawOwner = false;
            if (inPage) {
                if (pages.size() == kMaxPages) return std::nullopt;
                pages.push_back({name, {line.next, document.size()}, std::nullopt});
            }
        } else if (inPage) {
            const auto equal = text.find('=');
            if (equal != text.npos && detail::Equal(detail::Trim(text.substr(0, equal)), std::string_view("Owner"))) {
                auto& owner = pages.back().owner;
                if (sawOwner) owner.reset();
                else owner = ParseOwner(detail::Trim(text.substr(equal + 1)));
                sawOwner = true;
            }
        }
        offset = line.next;
    }
    return result;
}

template<class Char>
class ObjectLookup {
    std::map<View<Char>, StableObjectId> byKey_;
    std::map<StableObjectId, View<Char>> byId_;
public:
    explicit ObjectLookup(const EffectObjects<Char>& objects) {
        for (const auto& [key, id] : objects) {
            if (!detail::ObjectKey(View<Char>(key))) continue;
            byKey_.emplace(key, id);
            const auto [entry, inserted] = byId_.emplace(id, key);
            if (!inserted) entry->second = {};
        }
    }

    View<Char> Key(StableObjectId id) const {
        const auto found = byId_.find(id);
        return found == byId_.end() ? View<Char>{} : found->second;
    }

    std::optional<StableObjectId> Id(View<Char> key) const {
        const auto found = byKey_.find(key);
        if (found == byKey_.end() || Key(found->second).empty()) return std::nullopt;
        return found->second;
    }
};

struct Identity {
    std::size_t parent = 0;
    bool ownedByRestored = false;
    std::size_t capturedCount = 0;
    std::size_t liveCount = 0;
    std::size_t capturedIndex = 0;
    bool matched = false;
};

template<class Char>
using IdentityMap = std::map<std::tuple<View<Char>, StableObjectId, std::int32_t, std::size_t, View<Char>>,
                             std::size_t>;

template<class Char>
struct Definition {
    View<Char> path;
    bool present = false;
    bool ambiguous = false;
};

template<class Char>
using Definitions = std::map<std::pair<View<Char>, std::int32_t>, Definition<Char>>;

template<class Char>
void ReadDefinitions(View<Char> document, Range body, Definitions<Char>& definitions) {
    for (auto offset = body.begin; offset < body.end && !definitions.empty();) {
        const auto line = detail::ReadLine(document, offset);
        offset = line.next;
        const auto equal = line.text.find('=');
        if (equal == line.text.npos) continue;
        const auto key = detail::Trim(line.text.substr(0, equal));
        auto entry = definitions.end();
        if (detail::Equal(key, std::string_view("Default"))) {
            entry = definitions.find({{}, -1});
        } else if (const auto owner = ParseOwner(key); owner && owner->parent.empty()) {
            entry = definitions.find({owner->object, owner->material});
        }
        if (entry == definitions.end()) continue;
        auto& definition = entry->second;
        definition.path = detail::Trim(line.text.substr(equal + 1));
        definition.ambiguous |= definition.present || definition.path.empty();
        definition.present = true;
    }
}

template<class Char>
std::optional<View<Char>> DefinitionPath(const Definitions<Char>& scope, const Owner<Char>& owner) {
    const auto* source = &scope.at({owner.object, owner.material});
    if (!source->present && owner.material >= 0) source = &scope.at({owner.object, -1});
    if (!source->present && owner.parent.empty()) source = &scope.at({{}, -1});
    if (source->ambiguous) return std::nullopt;
    return source->path;
}

template<class Char>
void Identify(View<Char> text, Document<Char>& document, const ObjectLookup<Char>& objects, StableObjectId restored,
              IdentityMap<Char>& index, std::vector<Identity>& identities, bool captured) {
    auto& pages = document.pages;
    const auto noParent = pages.size();
    std::map<View<Char>, std::size_t> byName;
    for (std::size_t i = 0; i < pages.size(); ++i) {
        const auto [entry, inserted] = byName.emplace(pages[i].name, i);
        if (!inserted) entry->second = noParent;
    }

    std::vector<std::vector<std::size_t>> children(pages.size());
    std::vector<std::size_t> queue;
    std::vector<Definitions<Char>> definitions(pages.size() + 1);
    for (std::size_t i = 0; i < pages.size(); ++i) {
        const auto& page = pages[i];
        if (!page.owner || byName.at(page.name) != i) continue;
        auto ownerScope = noParent;
        if (page.owner->parent.empty()) {
            if (document.ambiguousMain) continue;
            queue.push_back(i);
            definitions[ownerScope].try_emplace({{}, -1});
        } else {
            const auto parent = byName.find(page.owner->parent);
            if (parent == byName.end() || parent->second == noParent) continue;
            ownerScope = parent->second;
            children[ownerScope].push_back(i);
        }
        auto& scope = definitions[ownerScope];
        scope.try_emplace({page.owner->object, -1});
        if (page.owner->material >= 0) scope.try_emplace({page.owner->object, page.owner->material});
    }
    if (document.main) ReadDefinitions(text, *document.main, definitions[noParent]);
    for (std::size_t i = 0; i < pages.size(); ++i) ReadDefinitions(text, pages[i].body, definitions[i]);

    // Only walk pages reachable from a valid root. Cycles and branches with an
    // unresolvable parent receive no identity and cannot be edited.
    for (std::size_t i = 0; i < queue.size(); ++i) {
        const auto pageIndex = queue[i];
        auto& page = pages[pageIndex];
        const auto object = objects.Id(page.owner->object);
        if (!object) continue;
        const auto parentScope = page.owner->parent.empty() ? noParent : byName.at(page.owner->parent);
        const auto parent = parentScope == noParent ? 0 : pages[parentScope].identity;
        const auto source = DefinitionPath(definitions[parentScope], *page.owner);
        if (!source) continue;
        // A page with the same resource name can be declared by a different FX.
        // Wait for its parent's saved binding to become active before merging it.
        const auto key = std::make_tuple(ResourceBase(page.name), *object, page.owner->material, parent, *source);
        const auto [entry, inserted] = index.emplace(key, identities.size());
        if (inserted) identities.push_back({parent, *object == restored || identities[parent].ownedByRestored});
        page.identity = entry->second;
        auto& identity = identities[page.identity];
        if (captured) {
            ++identity.capturedCount;
            identity.capturedIndex = pageIndex;
        } else {
            ++identity.liveCount;
        }
        queue.insert(queue.end(), children[pageIndex].begin(), children[pageIndex].end());
    }
}

template<class Char>
using Row = std::pair<View<Char>, View<Char>>;

template<class Char>
std::optional<Row<Char>> AssignmentRow(View<Char> line) {
    line = detail::TrimStart(line);
    const auto equal = line.find('=');
    if (equal == line.npos || equal < 4) return std::nullopt;
    const auto name = detail::TrimEnd(line.substr(0, equal));
    std::size_t keyLength = 3;
    while (keyLength < name.size() && name[keyLength] >= '0' && name[keyLength] <= '9') ++keyLength;
    const auto key = name.substr(0, keyLength);
    if (!detail::ObjectKey(key) || !detail::EffectSuffix(name.substr(keyLength))) return std::nullopt;
    return Row<Char>{key, line.substr(keyLength)};
}

template<class Char>
struct PageRows {
    std::vector<Row<Char>> assignments;
    std::vector<Range> locations;
    std::size_t lastContent = 0;
};

template<class Char>
PageRows<Char> SelectRows(View<Char> document, Range body, const ObjectLookup<Char>& own,
                         const ObjectLookup<Char>& other, StableObjectId restored, bool all, bool captured) {
    PageRows<Char> result;
    result.lastContent = body.begin;
    for (auto offset = body.begin; offset < body.end;) {
        const auto begin = offset;
        const auto line = detail::ReadLine(document, offset);
        offset = line.next;
        if (!detail::Trim(line.text).empty()) result.lastContent = offset;
        const auto row = AssignmentRow(line.text);
        if (!row) continue;
        const auto object = own.Id(row->first);
        if (!object || (!all && *object != restored)) continue;
        const auto key = other.Key(*object);
        if (key.empty()) continue;
        result.assignments.emplace_back(captured ? key : row->first, row->second);
        if (!captured) result.locations.push_back({begin, offset});
    }
    return result;
}

template<class Char>
bool OrderUnique(std::vector<Row<Char>>& rows) {
    const auto key = [](const Row<Char>& row) {
        return std::make_pair(row.first, detail::TrimEnd(row.second.substr(0, row.second.find('='))));
    };
    std::sort(rows.begin(), rows.end(), [&](const auto& left, const auto& right) { return key(left) < key(right); });
    return std::adjacent_find(rows.begin(), rows.end(), [&](const auto& left, const auto& right) {
        return key(left) == key(right);
    }) == rows.end();
}

template<class Char>
bool ReplaceRows(View<Char> document, const std::vector<Row<Char>>& rows, const PageRows<Char>& live,
                 std::basic_string<Char>& output, std::size_t& cursor) {
    const auto insertion = live.locations.empty() ? live.lastContent : live.locations.front().begin;
    output.append(document.substr(cursor, insertion - cursor));
    const auto firstLf = document.find('\n');
    const bool crlf = firstLf != document.npos && firstLf && document[firstLf - 1] == '\r';
    const auto newline = [&] {
        if (crlf) output.push_back('\r');
        output.push_back('\n');
    };
    if (!rows.empty()) {
        if (!output.empty() && output.back() != '\n') newline();
        for (const auto& [key, tail] : rows) {
            output.append(key);
            output.append(tail);
            newline();
        }
    }
    cursor = insertion;
    for (const auto& row : live.locations) {
        output.append(document.substr(cursor, row.begin - cursor));
        cursor = row.end;
    }
    return output.size() <= kMaxDocumentBytes / sizeof(Char);
}

} // namespace offscreen_detail

template<class Char>
bool HasOffscreen(std::basic_string_view<Char> document) {
    if (document.size() > offscreen_detail::kMaxDocumentBytes / sizeof(Char)) return false;
    for (std::size_t offset = 0; offset < document.size();) {
        const auto line = detail::ReadLine(document, offset);
        const auto text = offset ? line.text : detail::WithoutBom(line.text);
        const auto heading = offscreen_detail::Heading(text);
        if (heading && !offscreen_detail::PageName(*heading).empty()) return true;
        offset = line.next;
    }
    return false;
}

template<class Char>
std::optional<std::basic_string<Char>> MergeOffscreen(std::basic_string_view<Char> captured,
                                                    std::basic_string_view<Char> live,
                                                    const EffectObjects<Char>& capturedObjects,
                                                    const EffectObjects<Char>& liveObjects,
                                                    StableObjectId restored) {
    using namespace offscreen_detail;
    if (captured.size() > kMaxDocumentBytes / sizeof(Char) || live.size() > kMaxDocumentBytes / sizeof(Char))
        return std::nullopt;

    auto savedPages = ParsePages(captured);
    auto livePages = ParsePages(live);
    if (!savedPages || !livePages) return std::nullopt;
    if (savedPages->pages.empty() || livePages->pages.empty()) return std::basic_string<Char>(live);

    const ObjectLookup<Char> savedObjects(capturedObjects), currentObjects(liveObjects);
    if (savedObjects.Key(restored).empty() || currentObjects.Key(restored).empty())
        return std::basic_string<Char>(live);

    IdentityMap<Char> identityIndex;
    std::vector<Identity> identities(1);
    identities.front().matched = true;
    Identify(captured, *savedPages, savedObjects, restored, identityIndex, identities, true);
    Identify(live, *livePages, currentObjects, restored, identityIndex, identities, false);
    // Structural IDs are interned after their parent. A duplicate is unsafe
    // even when its display suffix matches, including any descendant page.
    for (std::size_t i = 1; i < identities.size(); ++i) {
        auto& value = identities[i];
        value.matched = value.capturedCount == 1 && value.liveCount == 1 && identities[value.parent].matched;
    }

    std::basic_string<Char> output;
    std::size_t cursor = 0;
    for (const auto& page : livePages->pages) {
        if (!page.identity || !identities[page.identity].matched) continue;
        const auto& identity = identities[page.identity];
        const auto& original = savedPages->pages[identity.capturedIndex];
        auto before = SelectRows(captured, original.body, savedObjects, currentObjects,
                                 restored, identity.ownedByRestored, true);
        auto after = SelectRows(live, page.body, currentObjects, savedObjects,
                                restored, identity.ownedByRestored, false);
        if (!OrderUnique(before.assignments) || !OrderUnique(after.assignments) ||
            before.assignments == after.assignments) continue;
        if (!ReplaceRows(live, before.assignments, after, output, cursor)) return std::nullopt;
    }
    output.append(live.substr(cursor));
    if (output.size() > kMaxDocumentBytes / sizeof(Char)) return std::nullopt;
    return output;
}

} // namespace mikumikustudio::native_mesh::legacy_mme_assignment_text
