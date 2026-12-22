#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace mikumikustudio::plugins {

enum class LegacyConflictPolicy : uint8_t {
    // Default safe policy: keep the first committed writer and reject conflicting writes.
    FirstWriteWins = 0,
    // Allow overwriting the conflicting field; caller should record a separate history node.
    LastWriteWins = 1,
    // Compose attributed deltas in deterministic priority order so unload removes only one layer.
    OrderedLayer = 2,
};

struct LegacyWriterIdentity {
    std::string pluginId;
    uint64_t instanceGeneration = 0;
    uint64_t layerId = 0;
    int32_t priority = 0;

    bool SameOwner(const std::string& id, uint64_t generation) const noexcept {
        return pluginId == id && instanceGeneration == generation;
    }
    bool SameLayer(const LegacyWriterIdentity& other) const noexcept {
        return pluginId == other.pluginId &&
            instanceGeneration == other.instanceGeneration &&
            layerId == other.layerId;
    }
};

struct LegacySceneByteConflict {
    size_t allocationIndex = 0;
    size_t offset = 0;
    size_t bytes = 0;
};

struct LegacyBusinessKey {
    uint64_t trackId = 0;
    int32_t frame = 0;
    uint32_t channel = 0;

    bool operator==(const LegacyBusinessKey& other) const noexcept {
        return trackId == other.trackId && frame == other.frame && channel == other.channel;
    }
    bool operator<(const LegacyBusinessKey& other) const noexcept {
        if (trackId != other.trackId) return trackId < other.trackId;
        if (frame != other.frame) return frame < other.frame;
        return channel < other.channel;
    }
};

struct LegacyBusinessKeyConflict {
    LegacyBusinessKey key;
    LegacyWriterIdentity existingWriter;
    LegacyWriterIdentity incomingWriter;
};

inline bool DisjointFieldMasks(uint64_t maskA, uint64_t maskB) noexcept {
    return (maskA & maskB) == 0;
}

template <class Value>
class LegacyLayerStack {
public:
    struct Entry {
        LegacyWriterIdentity writer;
        Value delta{};
    };

    void Set(LegacyWriterIdentity writer, Value delta) {
        auto it = std::find_if(entries_.begin(), entries_.end(),
            [&](const Entry& entry) { return entry.writer.SameLayer(writer); });
        if (it != entries_.end()) {
            it->writer = std::move(writer);
            it->delta = std::move(delta);
        } else {
            entries_.push_back({std::move(writer), std::move(delta)});
        }
        Sort();
    }

    size_t RemovePlugin(const std::string& pluginId, uint64_t instanceGeneration) {
        const size_t before = entries_.size();
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
            [&](const Entry& entry) { return entry.writer.SameOwner(pluginId, instanceGeneration); }),
            entries_.end());
        return before - entries_.size();
    }

    bool RemoveLayer(uint64_t layerId) {
        const size_t before = entries_.size();
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
            [&](const Entry& entry) { return entry.writer.layerId == layerId; }),
            entries_.end());
        return entries_.size() != before;
    }

    template <class Combine>
    Value Compose(Value base, Combine&& combine) const {
        Value out = std::move(base);
        for (const auto& entry : entries_) {
            out = combine(std::move(out), entry.delta, entry.writer);
        }
        return out;
    }

    const std::vector<Entry>& Entries() const noexcept { return entries_; }
    bool Empty() const noexcept { return entries_.empty(); }

private:
    void Sort() {
        std::stable_sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) {
            if (a.writer.priority != b.writer.priority) return a.writer.priority < b.writer.priority;
            if (a.writer.layerId != b.writer.layerId) return a.writer.layerId < b.writer.layerId;
            if (a.writer.pluginId != b.writer.pluginId) return a.writer.pluginId < b.writer.pluginId;
            return a.writer.instanceGeneration < b.writer.instanceGeneration;
        });
    }

    std::vector<Entry> entries_;
};

template <class Value, class EqualFn>
struct LegacyBusinessKeyMerger {
    struct Entry {
        LegacyWriterIdentity writer;
        Value value{};
    };

    std::map<LegacyBusinessKey, Entry> entries;
    EqualFn equal{};

    bool Apply(const LegacyBusinessKey& key,
               const LegacyWriterIdentity& writer,
               const Value& value,
               LegacyConflictPolicy policy,
               LegacyBusinessKeyConflict* conflictOut = nullptr) {
        auto it = entries.find(key);
        if (it == entries.end()) {
            entries.emplace(key, Entry{writer, value});
            return true;
        }
        if (equal(it->second.value, value)) {
            return true;
        }
        if (policy == LegacyConflictPolicy::LastWriteWins) {
            it->second = Entry{writer, value};
            return true;
        }
        if (conflictOut) {
            *conflictOut = LegacyBusinessKeyConflict{key, it->second.writer, writer};
        }
        return false;
    }

    size_t RemovePlugin(const std::string& pluginId, uint64_t instanceGeneration) {
        size_t removed = 0;
        for (auto it = entries.begin(); it != entries.end();) {
            if (it->second.writer.SameOwner(pluginId, instanceGeneration)) {
                it = entries.erase(it);
                ++removed;
            } else {
                ++it;
            }
        }
        return removed;
    }
};

} // namespace mikumikustudio::plugins
