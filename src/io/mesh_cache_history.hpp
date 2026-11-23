#pragma once

#include <mms/plugin.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

namespace mikumikustudio {
class MMDApp;
namespace plugins { class HistoryChange; }
namespace mesh_bake_cache {
uint64_t Revision();
struct ProjectCacheSlot { uint32_t slot; bool accessory; };
MmsResult PrepareProjectCache(MMDApp&, const std::filesystem::path&, uint64_t expectedRevision,
    const std::vector<ProjectCacheSlot>& slots, std::function<bool()> currentTargets,
    std::shared_ptr<plugins::HistoryChange>&);
}
}
