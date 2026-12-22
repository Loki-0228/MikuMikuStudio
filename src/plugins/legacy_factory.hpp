#pragma once
#include <set>
#include <string>

namespace mikumikustudio::plugins {
// Only direct, executable PE exports participate in factory selection.
// Original MMDPlugin accepts a single ABI 3 object without a release function.
struct LegacyFactory {
    const char* create;
    const char* destroy; // Null means the object belongs to the process.
    bool array;

    bool Available(const std::set<std::string>& exports) const {
        return create && exports.count(create) && (!destroy || exports.count(destroy));
    }
};

inline LegacyFactory SelectLegacyFactory(const std::set<std::string>& exports, unsigned abi) {
    if (abi == 1) return {"create1", "destroy1", false};
    if (abi == 2) return {"create2", "destroy2", false};
    if (abi == 3) {
        if (!exports.count("create3") && exports.count("createArray3"))
            return {"createArray3", "destroyArray3", true};
        return {"create3", exports.count("destroy3") ? "destroy3" : nullptr, false};
    }
    if (abi != 4) return {};
    if (!exports.count("create4") && exports.count("createArray4"))
        return {"createArray4", "destroyArray4", true};
    return {"create4", "destroy4", false};
}

inline bool HasUsableLegacyFactory(const std::set<std::string>& exports) {
    for (unsigned abi = 1; abi <= 4; ++abi)
        if (SelectLegacyFactory(exports, abi).Available(exports)) return true;
    return false;
}
}
