// CPU regression for legacy message allocation, reservation and ownership.
#include "plugins/legacy_mmd_menu.hpp"
#include <array>
#include <cstdio>
#include <set>
#include <vector>
#include <thread>
#include <atomic>
using namespace mikumikustudio;
using namespace mikumikustudio::legacy_mmd_plugin;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #x); return 1; } } while (false)
int main() {
    {
        MenuIdAllocator shared;
        MenuIds owners[8];
        std::vector<int> ids[8];
        std::vector<std::thread> workers;
        std::atomic<int> reservations{0};
        for (unsigned t = 0; t < 8; ++t) workers.emplace_back([&, t] {
            const auto unused = [](unsigned) { return false; };
            if (shared.Reserve(owners[t], 0x9700, 0x970f, unused)) ++reservations;
            for (unsigned i = 0; i < 100; ++i) ids[t].push_back(shared.Allocate(owners[t], unused));
        });
        for (auto& worker : workers) worker.join();
        CHECK(reservations == 1);
        std::set<int> unique;
        for (unsigned t = 0; t < 8; ++t) for (const auto id : ids[t]) {
            CHECK(id >= 0x8000 && id < 0xc000 && unique.insert(id).second);
            CHECK(owners[t].OwnsMessage(id));
            for (unsigned other = 0; other < 8; ++other)
                if (other != t) CHECK(!owners[other].OwnsMessage(id));
        }
        CHECK(unique.size() == 800);
        bool cleared = true;
        owners[0].RemoveAll([&](unsigned id) { cleared &= !owners[0].OwnsMessage(id); });
        CHECK(cleared); // Cleanup callbacks run after releasing the owner lock.
    }
    constexpr unsigned first = menu_command_ids::kLegacyObserverFirst;
    constexpr unsigned limit = menu_command_ids::kLegacyObserverLimit;
    CHECK(first == 0x8000 && limit == 0xc000);
    std::vector<unsigned> available;
    for (unsigned id = first; id < limit; ++id)
        if (!menu_command_ids::IsLegacyReservedForHost(id)) available.push_back(id);
    CHECK(available.size() > 2048);
    std::set<unsigned> menu{available[0], available[10]};
    const auto inUse = [&](unsigned id) { return menu.count(id) != 0; };
    MenuIdAllocator allocator;
    MenuIds owner, sibling, replacement;
    CHECK(!allocator.Reserve(owner, -1, 0x9000, inUse));
    CHECK(!allocator.Reserve(owner, 0xbfff, 0xc000, inUse));
    CHECK(!allocator.Reserve(owner, 0x9001, 0x9000, inUse));
    for (unsigned id : {0x8001u, 0x8537u, 34900u, 34936u, 40022u, 0xa000u, 0xbfffu}) {
        CHECK(menu_command_ids::IsLegacyReservedForHost(id));
        CHECK(!allocator.Reserve(owner, id, id, inUse));
    }
    CHECK(!allocator.Reserve(owner, available[9], available[10], inUse));
    CHECK(!owner.OwnsMessage(available[9])); // Failed reservations are atomic.
    CHECK(allocator.Reserve(sibling, available[7], available[9], inUse));
    CHECK(!allocator.Reserve(owner, available[6], available[8], inUse));
    CHECK(!owner.OwnsMessage(available[6]));
    CHECK(allocator.Reserve(owner, available[6], available[6], inUse));
    CHECK(!allocator.Reserve(owner, available[6], available[6], inUse));
    CHECK(allocator.Allocate(owner, inUse) == int(available[1]));
    CHECK(owner.ObservesCommand(available[1], 0, false, true));
    CHECK(!owner.ObservesCommand(available[1], 1, false, true));
    CHECK(!owner.ObservesCommand(available[1], 0, true, true));
    CHECK(!owner.ObservesCommand(available[1], 0, false, false));
    CHECK(!owner.OwnsMessage(available[7]) && sibling.OwnsMessage(available[7]));
    CHECK(!owner.OwnsMessage(first - 1) && !owner.OwnsMessage(limit));
    std::set<unsigned> allocated{available[1], available[6], available[7], available[8], available[9]};
    for (;;) {
        const auto id = allocator.Allocate(owner, inUse);
        if (id == -1) break;
        CHECK(id >= int(first) && id < int(limit));
        CHECK(!menu_command_ids::IsLegacyReservedForHost(unsigned(id)));
        CHECK(!inUse(id) && allocated.insert(id).second && owner.OwnsMessage(id));
    }
    CHECK(allocated.size() == available.size() - 2);
    CHECK(allocator.Allocate(owner, inUse) == -1);
    unsigned removed = 0;
    owner.RemoveAll([&](unsigned id) { ++removed; menu.erase(id); });
    CHECK(removed == available.size() - 5 && !owner.Any());
    CHECK(sibling.OwnsMessage(available[8]));
    CHECK(!owner.OwnsMessage(available[1]));
    // A restarted owner must not receive any retired command or reservation.
    CHECK(allocator.Allocate(replacement, inUse) == -1);
    CHECK(!allocator.Reserve(replacement, available[1], available[1], inUse));
    CHECK(!replacement.Any() && menu.size() == 2);
    std::puts("PASS WM_APP range, inclusive atomic reservations, exhaustion and retired ownership");
}
