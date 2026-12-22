#pragma once

#include <cstddef>
#include <iconv.h>
#include <type_traits>

namespace mikumikustudio::core {

// libiconv and libc can declare the input argument as const char** or char**.
// Both advance only the local pointer. These bounded conversions never resume.
template<class Convert = decltype(&iconv)>
std::size_t ConvertName(iconv_t codec, const char* input, std::size_t& bytes,
                        char*& output, std::size_t& capacity, Convert convert = &iconv) {
    if constexpr (std::is_invocable_v<Convert, iconv_t, const char**, std::size_t*, char**, std::size_t*>) {
        return convert(codec, &input, &bytes, &output, &capacity);
    } else {
        auto* cursor = const_cast<char*>(input);
        return convert(codec, &cursor, &bytes, &output, &capacity);
    }
}

} // namespace mikumikustudio::core
