#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <queue>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace mikumikustudio::plugins::layer_plan {

// Includes the trailing NUL, as in MmsDx12FrameLayerV1::name.
inline constexpr std::size_t NameCapacity = 64;

struct Node {
    std::size_t sequence = 0;
    std::int32_t order = 0;
    std::vector<std::string> required;
    std::vector<std::string> optional;
    std::vector<std::string> writes;
};

struct Input {
    std::size_t writer;  // Index in the original node array.
    std::string name;
    bool required;
};

struct Step {
    std::size_t node = 0;
    std::vector<Input> inputs;

    // Even a successful callback can omit an output. Check each required
    // publication against this frame's accepted command lists.
    template<class Published>
    bool Ready(Published&& published) const {
        for (const auto& input : inputs)
            if (input.required && !published(input.writer, input.name)) return false;
        return true;
    }
};

enum class Error { None, InvalidName, DuplicateWriter, SelfRead, MissingWriter, Cycle };

struct Plan {
    std::vector<Step> steps;
    Error error = Error::None;
    std::size_t node = 0;
    std::string resource;

    explicit operator bool() const noexcept { return error == Error::None; }
};

// Compile only when registrations change. The returned steps own their names
// and carry no success flags or other mutable per-frame state.
inline Plan Compile(const std::vector<Node>& nodes) {
    const auto valid = [](const std::string& name) {
        return !name.empty() && name.size() < NameCapacity && name.find('\0') == std::string::npos;
    };
    const auto key = [](std::string name) {
        // Match the host's LayerNameEquals without locale-dependent folding.
        for (char& c : name)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return name;
    };
    std::map<std::string, std::size_t> writers;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        for (const auto& name : nodes[i].writes) {
            if (!valid(name)) return {{}, Error::InvalidName, i, name};
            if (!writers.emplace(key(name), i).second) return {{}, Error::DuplicateWriter, i, name};
        }
    }

    struct Pending {
        Step step;
        std::size_t remaining = 0;
        std::vector<std::size_t> consumers;
    };
    std::vector<Pending> graph(nodes.size());
    const auto later = [&nodes](std::size_t a, std::size_t b) {
        return std::tie(nodes[a].order, nodes[a].sequence, a) >
               std::tie(nodes[b].order, nodes[b].sequence, b);
    };
    std::priority_queue<std::size_t, std::vector<std::size_t>, decltype(later)> ready(later);
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        auto& reader = graph[i];
        reader.step.node = i;
        for (bool required : {true, false}) {
            for (const auto& name : required ? nodes[i].required : nodes[i].optional) {
                if (!valid(name)) return {{}, Error::InvalidName, i, name};
                const auto it = writers.find(key(name));
                if (it == writers.end()) {
                    if (required) return {{}, Error::MissingWriter, i, name};
                    continue;
                }
                const auto writer = it->second;
                if (writer == i) return {{}, Error::SelfRead, i, name};
                reader.step.inputs.push_back({writer, name, required});
                graph[writer].consumers.push_back(i);
                ++reader.remaining;
            }
        }
        if (!reader.remaining) ready.push(i);
    }

    Plan plan;
    plan.steps.reserve(nodes.size());
    while (!ready.empty()) {
        const auto i = ready.top();
        ready.pop();
        plan.steps.push_back(std::move(graph[i].step));
        for (const auto consumer : graph[i].consumers)
            if (--graph[consumer].remaining == 0) ready.push(consumer);
    }
    if (plan.steps.size() == nodes.size()) return plan;

    // Follow unresolved inputs until an edge closes a cycle. The first
    // unscheduled node alone might just be a downstream consumer.
    std::vector<bool> visited(nodes.size());
    std::size_t i = 0;
    while (!graph[i].remaining) ++i;
    for (;;) {
        visited[i] = true;
        const auto& inputs = graph[i].step.inputs;
        const auto& edge = *std::find_if(inputs.begin(), inputs.end(),
            [&](const Input& input) { return graph[input.writer].remaining != 0; });
        if (visited[edge.writer]) return {{}, Error::Cycle, i, edge.name};
        i = edge.writer;
    }
}

}  // namespace mikumikustudio::plugins::layer_plan
