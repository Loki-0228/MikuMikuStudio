#pragma once

#include "../../sdk/mms/include/mms/scene.h"
#include <cstdint>
#include <map>
#include <mutex>
#include <tuple>

namespace mikumikustudio::facade_native {

// Both object kinds share one numbering space for the lifetime of the Facade.
// Generation changes when a retained object returns or a project is reopened.
class ObjectAliases {
public:
    std::uint32_t project(std::uint32_t kind, const MmsObjectRef& object) noexcept {
        if ((kind != MMS_OBJECT_MODEL && kind != MMS_OBJECT_ACCESSORY) ||
            (!object.id.lo && !object.id.hi) || !object.generation) return 0;
        try {
            const Key key{kind, object.id.lo, object.id.hi, object.generation};
            const std::lock_guard<std::mutex> lock(mutex_);
            if (const auto found = aliases_.find(key); found != aliases_.end())
                return found->second;
            if (!next_) return 0;
            const auto alias = next_;
            aliases_.emplace(key, alias);
            ++next_;
            return alias;
        } catch (...) {
            return 0;
        }
    }
private:
    using Key = std::tuple<std::uint32_t, std::uint64_t, std::uint64_t, std::uint64_t>;
    std::mutex mutex_;
    std::map<Key, std::uint32_t> aliases_;
    std::uint32_t next_ = 1;
};

}
