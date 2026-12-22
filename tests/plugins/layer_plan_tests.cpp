#include "../../src/plugins/layer_plan.hpp"

#include <cstdio>
#include <stdexcept>

namespace {
using namespace mikumikustudio::plugins::layer_plan;

#define CHECK(value) do { if (!(value)) throw std::runtime_error(#value); } while (false)

std::vector<std::size_t> Order(const Plan& plan) {
    CHECK(plan);
    std::vector<std::size_t> order;
    for (const auto& step : plan.steps) order.push_back(step.node);
    return order;
}

void Ordering() {
    CHECK(Order(Compile({})).empty());
    const auto stable = Compile({
        {5, 10, {}, {}, {}},
        {2, 10, {}, {}, {}},
        {8, -1, {}, {}, {}},
        {2, 10, {}, {}, {}},
    });
    CHECK(Order(stable) == std::vector<std::size_t>({2, 1, 3, 0}));

    // A newly unblocked reader takes priority over higher-order ready nodes.
    const auto plan = Compile({
        {0, -5, {"Color", "DEPTH"}, {"mask", "absent"}, {"out"}},
        {1, 50, {}, {}, {"color", "depth"}},
        {2, 55, {}, {}, {"Mask"}},
        {3, 60, {}, {}, {}},
    });
    CHECK(Order(plan) == std::vector<std::size_t>({1, 2, 0, 3}));
    const auto& reader = plan.steps[2];
    CHECK(reader.inputs.size() == 3);
    CHECK(reader.inputs[2].writer == 2 && !reader.inputs[2].required);
    std::vector<std::string> queried;
    CHECK(!reader.Ready([&](std::size_t source, const std::string& name) {
        CHECK(source == 1);
        queried.push_back(name);
        return name == "Color";
    }));
    CHECK(queried == std::vector<std::string>({"Color", "DEPTH"}));
}

void FrameFailures() {
    const auto plan = Compile({
        {0, 0, {"First"}, {}, {"second"}},
        {1, 0, {"second"}, {}, {}},
        {2, 0, {}, {"second"}, {}},
        {3, 0, {}, {}, {}},
        {4, 0, {}, {}, {"first"}},
    });
    const auto run = [&](bool firstAccepted) {
        std::vector<bool> accepted(plan.steps.size());
        std::vector<std::size_t> called;
        for (const auto& step : plan.steps) {
            if (!step.Ready([&](std::size_t writer, const std::string&) { return accepted[writer]; }))
                continue;
            called.push_back(step.node);
            accepted[step.node] = step.node != 4 || firstAccepted;
        }
        return called;
    };
    CHECK(run(false) == std::vector<std::size_t>({3, 4, 2}));
    CHECK(run(true) == std::vector<std::size_t>({3, 4, 0, 1, 2}));
}

void Rejected(const std::vector<Node>& nodes, Error error, std::size_t node, const std::string& name) {
    const auto plan = Compile(nodes);
    CHECK(!plan && plan.steps.empty());
    CHECK(plan.error == error && plan.node == node && plan.resource == name);
}

void InvalidGraphs() {
    Rejected({{0, 0, {}, {}, {"A"}}, {1, 1, {}, {}, {"a"}}}, Error::DuplicateWriter, 1, "a");
    Rejected({{0, 0, {}, {}, {"b", "B"}}}, Error::DuplicateWriter, 0, "B");
    Rejected({{0, 0, {"r"}, {}, {"R"}}}, Error::SelfRead, 0, "r");
    Rejected({{0, 0, {}, {"R"}, {"r"}}}, Error::SelfRead, 0, "R");
    Rejected({{0, 0, {"missing"}, {}, {}}}, Error::MissingWriter, 0, "missing");
    Rejected({{0, 0, {}, {}, {""}}}, Error::InvalidName, 0, "");
    const std::string embedded("a\0b", 3);
    Rejected({{0, 0, {}, {embedded}, {}}}, Error::InvalidName, 0, embedded);
    const std::string tooLong(NameCapacity, 'z');
    Rejected({{0, 0, {tooLong}, {}, {}}}, Error::InvalidName, 0, tooLong);
    const std::string fits(NameCapacity - 1, 'z');
    CHECK(Compile({{0, 0, {}, {}, {fits}}}));

    // The first reader is blocked by the cycle, the last node is independent.
    // Reject the entire plan and identify an edge of the cycle itself.
    const auto cycle = Compile({
        {0, 0, {"x"}, {}, {}},
        {1, 0, {}, {"y"}, {"x"}},
        {2, 0, {"x"}, {}, {"y"}},
        {3, 0, {}, {}, {}},
    });
    CHECK(!cycle && cycle.steps.empty() && cycle.error == Error::Cycle);
    CHECK((cycle.node == 1 && cycle.resource == "y") || (cycle.node == 2 && cycle.resource == "x"));
}
}  // namespace

int main() {
    try {
        Ordering();
        FrameFailures();
        InvalidGraphs();
        std::puts("Layer plan checks passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Layer plan check failed at %s\n", error.what());
        return 1;
    }
}
