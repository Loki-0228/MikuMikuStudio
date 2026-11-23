#pragma once
#include <windows.h>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mikumikustudio::pmd_material_names {
inline std::wstring Decode(std::string_view text, UINT codePage) {
    if (text.empty()) return {};
    if (text.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()))
        throw std::runtime_error("text exceeds Windows conversion limit");
    const DWORD flags = codePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
    const int bytes = static_cast<int>(text.size());
    const int size = MultiByteToWideChar(codePage, flags, text.data(), bytes, nullptr, 0);
    if (!size) throw std::runtime_error("invalid model text encoding");
    std::wstring result(size, L'\0');
    if (MultiByteToWideChar(codePage, flags, text.data(), bytes, result.data(), size) != size)
        throw std::runtime_error("model text conversion failed");
    return result;
}

// The MME PMD companion assigns one line to each subset, including blank
// lines. A UTF-8 BOM selects UTF-8; unmarked files use the Windows ACP.
template<class Iterator>
std::vector<std::wstring> Read(Iterator current, Iterator end, std::size_t materialCount) {
    std::vector<std::wstring> names;
    std::string line;
    UINT codePage = CP_ACP;
    while (current != end && names.size() < materialCount) {
        line.clear();
        while (current != end && *current != '\r' && *current != '\n') {
            line.push_back(static_cast<char>(*current));
            ++current;
        }
        std::string_view text(line);
        if (names.empty() && text.substr(0, 3) == "\xef\xbb\xbf") {
            codePage = CP_UTF8;
            text.remove_prefix(3);
        }
        names.push_back(Decode(text, codePage));
        if (current == end) break;
        const bool carriageReturn = *current == '\r';
        ++current;
        if (carriageReturn && current != end && *current == '\n') ++current;
    }
    return names;
}
}
