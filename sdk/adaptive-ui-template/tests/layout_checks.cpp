#include <native_ui/layout.hpp>
#include <native_ui/update.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>

void Check(bool condition, const char* text) { if (!condition) throw std::runtime_error(text); }
int main() {
    try {
        native_ui::Node group; group.id = "commands"; group.hints.flow = native_ui::Flow::Wrap;
        for (int i = 0; i != 3; ++i) {
            native_ui::Node button; button.id = std::to_string(i);
            button.measuredMinimum = {100, 28}; button.measuredPreferred = {100, 28}; group.children.push_back(button);
        }
        auto wide = native_ui::Arrange(group, {400, 0}); auto narrow = native_ui::Arrange(group, {150, 0});
        Check(wide.items.size() == 4 && narrow.items.size() == 4, "all commands stay registered");
        Check(narrow.content.height > wide.content.height, "narrow layout wraps to more rows");
        Check(group.children[0].measuredPreferred.width == 100, "layout must not rewrite preferences");
        native_ui::Node root; root.id = "root"; root.hints.flow = native_ui::Flow::Column; root.hints.align = 3;
        native_ui::Node tail; tail.id = "tail"; tail.measuredMinimum = {100, 20}; tail.measuredPreferred = {100, 20};
        root.children = {group, tail}; auto nested = native_ui::Arrange(root, {150, 0});
        float groupBottom = 0, tailTop = -1;
        for (const auto& item : nested.items) {
            if (item.id == "commands") groupBottom = item.rect.y + item.rect.height;
            if (item.id == "tail") tailTop = item.rect.y;
        }
        Check(tailTop >= groupBottom, "wrapped group must not overlap following content");
        auto single = native_ui::Arrange(tail, {300, 0});
        Check(single.content.height == 20 && single.items.front().rect.height == 20, "a leaf has natural height");
        native_ui::Node grid; grid.hints.flow = native_ui::Flow::Grid; grid.hints.columns = 2;
        grid.children.assign(4, tail); grid.children[0].hints.maximum.width = 110;
        const auto cells = native_ui::Arrange(grid, {300, 0});
        Check(cells.items[1].rect.width == 110 && cells.items[2].rect.x == cells.items[4].rect.x,
            "a width-limited control keeps the next grid column aligned");
        native_ui::UpdateCoordinator queue;
        queue.Request({1, 1, 1, 0, native_ui::UiDirty}); queue.Request({1, 1, 1, 0, native_ui::LayoutDirty});
        unsigned calls = 0;
        queue.Drain(0, 8, [&](const native_ui::UpdateRequest& request) {
            ++calls; Check(request.flags == (native_ui::UiDirty | native_ui::LayoutDirty), "refresh requests coalesce");
            Check(queue.Drain(0, 8, [](const auto&) { return native_ui::UpdateOutcome{}; }) == 0, "no recursive callback");
            return native_ui::UpdateOutcome{native_ui::UpdateResult::Done, request.flags};
        });
        Check(calls == 1 && !queue.Failed(1) && !queue.Deadline(), "coalesced work executes successfully once");
        native_ui::UpdateCoordinator fair;
        for (auto id : {1u, 2u}) fair.Request({id, 1, 1, 0, native_ui::UiDirty});
        std::vector<uint64_t> order;
        for (int tick = 0; tick < 4; ++tick)
            fair.Drain(0, 1, [&](const native_ui::UpdateRequest& request) {
                order.push_back(request.id); fair.Request(request);
                return native_ui::UpdateOutcome{native_ui::UpdateResult::Done, request.flags};
            });
        Check(order == std::vector<uint64_t>{1, 2, 1, 2}, "equal deadlines share a limited budget");
        std::cout << "PASS: wrapping, retained preferences, nested groups, coalescing, reentry guard\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
