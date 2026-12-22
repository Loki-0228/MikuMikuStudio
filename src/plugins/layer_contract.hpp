#pragma once

#include "layer_plan.hpp"
#include <string_view>

namespace mikumikustudio::plugins {

// Static declarations come from the native manifest. Only registered
// callbacks participate in a frame. A replay is provided by its view owner.
struct LayerContract {
    layer_plan::Node layer, prepare;
    bool replay = false, request = false;
    bool previewEdges = false, materialEdges = false;
    bool valid = true;

    explicit LayerContract(const std::vector<std::string>& capabilities = {}) {
        for (const auto& entry : capabilities) {
            const std::string_view cap(entry);
            const auto resource = [&](std::string_view prefix, std::vector<std::string>& names) {
                if (cap.substr(0, prefix.size()) != prefix) return false;
                const auto key = cap.substr(prefix.size());
                if (key.empty() || key.size() >= layer_plan::NameCapacity || key.front() == '@')
                    valid = false;
                else names.emplace_back(key);
                return true;
            };
            if (cap == "render.layer.replay") replay = true;
            else if (cap == "render.layer.request") request = true;
            else if (cap == "render.preview.host-edges") previewEdges = true;
            else if (cap == "render.material.empty-edges") materialEdges = true;
            else if (resource("render.layer.read.", layer.required) ||
                     resource("render.layer.optional.", layer.optional) ||
                     resource("render.layer.write.", layer.writes) ||
                     resource("render.layer.prepare-write.", prepare.writes)) continue;
        }
        if ((request && replay) || (!request && !prepare.writes.empty())) valid = false;
    }
};

enum class LayerStage { Produce, Request, Replay };

template<class Client>
struct LayerSchedule {
    struct Callback { Client* client; LayerStage stage; };
    std::vector<Callback> callbacks;
    layer_plan::Plan plan;
    Client* owner = nullptr;

    // Request and replay have execution dependencies even when an optional
    // hint is absent. These internal edges never enter the publication table.
    void Compile(const std::vector<Client*>& producers, Client* replay) {
        owner = replay;
        std::vector<layer_plan::Node> nodes;
        auto add = [&](Client* client, LayerStage stage, const layer_plan::Node& node) -> auto& {
            callbacks.push_back({client, stage});
            nodes.push_back(node);
            nodes.back().sequence = nodes.size() - 1;
            nodes.back().order = client->dx12LayerProducerOrder;
            return nodes.back();
        };
        std::vector<std::string> requests;
        for (Client* client : producers) {
            const auto& contract = client->layerContract;
            const bool request = replay && contract.request && client->dx12FramePrepare;
            if (request) {
                auto& prepare = add(client, LayerStage::Request, contract.prepare);
                requests.push_back("@request." + std::to_string(prepare.sequence));
                prepare.writes.push_back(requests.back());
            }
            auto& node = add(client, LayerStage::Produce, contract.layer);
            if (request) node.optional.emplace_back("@replay");
        }
        if (!requests.empty()) {
            auto& node = add(replay, LayerStage::Replay, replay->layerContract.layer);
            node.writes.emplace_back("@replay");
            node.optional.insert(node.optional.end(), requests.begin(), requests.end());
        }
        plan = layer_plan::Compile(nodes);
    }
};

} // namespace mikumikustudio::plugins
