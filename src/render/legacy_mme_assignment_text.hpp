#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mikumikustudio::native_mesh::legacy_mme_assignment_text {
namespace detail {

template<class Char>
using View = std::basic_string_view<Char>;

template<class Char>
Char LowerAscii(Char value) {
    return value >= 'A' && value <= 'Z' ? static_cast<Char>(value + ('a' - 'A')) : value;
}

template<class Char, class Other>
bool Equal(View<Char> left, View<Other> right) {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i)
        if (LowerAscii(left[i]) != LowerAscii(right[i])) return false;
    return true;
}

template<class Char>
bool IsSpace(Char value) { return value == ' ' || value == '\t' || value == '\r'; }

template<class Char>
View<Char> TrimStart(View<Char> value) {
    while (!value.empty() && IsSpace(value.front())) value.remove_prefix(1);
    return value;
}

template<class Char>
View<Char> TrimEnd(View<Char> value) {
    while (!value.empty() && IsSpace(value.back())) value.remove_suffix(1);
    return value;
}

template<class Char>
View<Char> Trim(View<Char> value) { return TrimEnd(TrimStart(value)); }

template<class Char>
bool Digits(View<Char> value) {
    if (value.empty()) return false;
    for (Char digit : value)
        if (digit < '0' || digit > '9') return false;
    return true;
}

template<class Char>
bool ObjectKey(View<Char> key) {
    const auto prefix = key.substr(0, 3);
    return (Equal(prefix, std::string_view("Acs")) || Equal(prefix, std::string_view("Pmd"))) &&
           Digits(key.substr(3));
}

template<class Char>
bool EffectSuffix(View<Char> suffix) {
    if (suffix.empty() || Equal(suffix, std::string_view(".show"))) return true;
    if (suffix.front() != '[') return false;
    const auto close = suffix.find(']');
    if (close == suffix.npos || !Digits(suffix.substr(1, close - 1))) return false;
    suffix.remove_prefix(close + 1);
    return suffix.empty() || Equal(suffix, std::string_view(".show"));
}

struct Range { std::size_t begin, end; };
struct Sections {
    std::optional<Range> objects;
    std::optional<Range> effect;
    bool crlf = false;
};

template<class Char>
struct Line { View<Char> text; std::size_t next; };

template<class Char>
Line<Char> ReadLine(View<Char> document, std::size_t offset) {
    const auto newline = document.find('\n', offset);
    const auto end = newline == document.npos ? document.size() : newline;
    const auto contentEnd = end > offset && document[end - 1] == '\r' ? end - 1 : end;
    return {document.substr(offset, contentEnd - offset), newline == document.npos ? end : end + 1};
}

template<class Char>
View<Char> WithoutBom(View<Char> text) {
    if constexpr (sizeof(Char) == 1) {
        if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xef &&
            static_cast<unsigned char>(text[1]) == 0xbb && static_cast<unsigned char>(text[2]) == 0xbf)
            text.remove_prefix(3);
    } else if (!text.empty() && text.front() == static_cast<Char>(0xfeff)) {
        text.remove_prefix(1);
    }
    return text;
}

template<class Char>
std::optional<Sections> FindSections(View<Char> document) {
    Sections sections;
    std::optional<Range>* current = nullptr;
    std::size_t lfCount = 0, crlfCount = 0;
    bool firstCrlf = false;
    for (std::size_t offset = 0; offset < document.size();) {
        const auto line = ReadLine(document, offset);
        if (document[line.next - 1] == '\n') {
            const bool crlf = line.next - offset > 1 && document[line.next - 2] == '\r';
            if (!lfCount && !crlfCount) firstCrlf = crlf;
            if (crlf) ++crlfCount;
            else ++lfCount;
        }
        const auto text = Trim(offset ? line.text : WithoutBom(line.text));
        if (text.size() >= 2 && text.front() == '[' && text.back() == ']') {
            if (current) (*current)->end = offset;
            current = nullptr;
            const auto name = Trim(text.substr(1, text.size() - 2));
            if (Equal(name, std::string_view("Object"))) current = &sections.objects;
            else if (Equal(name, std::string_view("Effect"))) current = &sections.effect;
            if (current) {
                if (*current) return std::nullopt;
                *current = Range{line.next, document.size()};
            }
        }
        offset = line.next;
    }
    sections.crlf = crlfCount > lfCount || (crlfCount == lfCount && firstCrlf);
    return sections;
}

template<class Char>
std::optional<View<Char>> MatchEffectRow(View<Char> line, View<Char> key) {
    line = TrimStart(line);
    const auto equal = line.find('=');
    if (equal == line.npos) return std::nullopt;
    const auto name = TrimEnd(line.substr(0, equal));
    if (!Equal(name.substr(0, key.size()), key) || !EffectSuffix(name.substr(key.size())))
        return std::nullopt;
    return line.substr(key.size());
}

template<class Char>
std::optional<std::basic_string<Char>> FindObjectInRange(View<Char> document, Range range, View<Char> targetKey) {
    std::optional<std::basic_string<Char>> found;
    for (auto offset = range.begin; offset < range.end;) {
        const auto line = ReadLine(document, offset);
        offset = line.next;
        const auto equal = line.text.find('=');
        if (equal == line.text.npos || !Equal(Trim(line.text.substr(0, equal)), targetKey))
            continue;
        if (found) return std::nullopt;
        auto path = Trim(line.text.substr(equal + 1));
        if (path.size() >= 2 && path.front() == '"' && path.back() == '"')
            path = path.substr(1, path.size() - 2);
        if (path.empty()) return std::nullopt;
        found.emplace(path);
    }
    return found;
}

} // namespace detail

template<class Char>
std::optional<std::basic_string<Char>> FindObject(std::basic_string_view<Char> document,
                                                 std::basic_string_view<Char> targetKey) {
    if (!detail::ObjectKey(targetKey)) return std::nullopt;
    const auto sections = detail::FindSections(document);
    if (!sections || !sections->objects) return std::nullopt;
    return detail::FindObjectInRange(document, *sections->objects, targetKey);
}

template<class Char>
std::optional<std::vector<std::basic_string<Char>>> Capture(std::basic_string_view<Char> document,
                                                            std::basic_string_view<Char> key) {
    if (!detail::ObjectKey(key)) return std::nullopt;
    const auto sections = detail::FindSections(document);
    if (!sections || !sections->effect) return std::nullopt;

    std::vector<std::basic_string<Char>> rows;
    for (auto offset = sections->effect->begin; offset < sections->effect->end;) {
        const auto line = detail::ReadLine(document, offset);
        offset = line.next;
        if (const auto suffix = detail::MatchEffectRow(line.text, key)) rows.emplace_back(*suffix);
    }
    return rows;
}

template<class Char>
std::optional<std::basic_string<Char>> Merge(std::basic_string_view<Char> document,
                                             std::basic_string_view<Char> key,
                                             const std::vector<std::basic_string<Char>>& captured) {
    if (!detail::ObjectKey(key)) return std::nullopt;
    const auto sections = detail::FindSections(document);
    if (!sections || !sections->effect) return std::nullopt;
    for (detail::View<Char> row : captured) {
        const auto equal = row.find('=');
        if (equal == row.npos || row.find('\r') != row.npos || row.find('\n') != row.npos ||
            !detail::EffectSuffix(detail::TrimEnd(row.substr(0, equal)))) return std::nullopt;
    }

    std::vector<detail::Range> replaced;
    auto lastContent = sections->effect->begin;
    std::size_t removedSize = 0;
    for (auto offset = sections->effect->begin; offset < sections->effect->end;) {
        const auto line = detail::ReadLine(document, offset);
        if (!detail::Trim(line.text).empty()) lastContent = line.next;
        if (detail::MatchEffectRow(line.text, key)) {
            replaced.push_back({offset, line.next});
            removedSize += line.next - offset;
        }
        offset = line.next;
    }

    const auto insertion = replaced.empty() ? lastContent : replaced.front().begin;
    std::basic_string<Char> result(document.substr(0, insertion));
    const auto newline = [&] {
        if (sections->crlf) result.push_back('\r');
        result.push_back('\n');
    };
    if (!captured.empty()) {
        if (!result.empty() && result.back() != '\n') newline();
        for (std::size_t i = 0; i < captured.size(); ++i) {
            if (i) newline();
            result.append(key);
            result.append(captured[i]);
        }
        if (document.size() - insertion > removedSize || document.back() == '\n') newline();
    }
    auto cursor = insertion;
    for (const auto& row : replaced) {
        result.append(document.substr(cursor, row.begin - cursor));
        cursor = row.end;
    }
    result.append(document.substr(cursor));
    return result;
}

} // namespace mikumikustudio::native_mesh::legacy_mme_assignment_text
