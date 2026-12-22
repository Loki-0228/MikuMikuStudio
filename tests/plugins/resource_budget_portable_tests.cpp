#include "plugins/scene_resource_budget.hpp"
#include <cstdio>
#include <cstdlib>

using mikumikustudio::plugins::resource_budget::Collector;

// Record actual allocation requests while constructing and growing the ledger.
// This standalone test needs no knowledge of the STL's map node representation.
static bool counting;
static std::size_t requested;
void* operator new(std::size_t n) {
    if (counting) requested += n;
    if (auto* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

static void Check(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(1);
    }
}

int main() try {
    unsigned char resources[256]{};
    counting = true;
    Collector ledger;
    const auto empty = ledger.StorageBytes();
    Check(empty >= requested && ledger.Result().totalBytes == 0, "empty ledger");
    for (const auto& resource : resources) ledger.Add(&resource, 1, 1);
    counting = false;
    const auto full = ledger.StorageBytes();
    Check(requested <= full && empty < full, "map storage covers all allocations");
    Check(ledger.Result().totalBytes == 256, "storage is separate from retained data");

    ledger.Add(resources, 3, 4);
    ledger.Add(resources, 1, 2);
    Check(ledger.StorageBytes() == full && ledger.Result().cpuBytes == 267,
        "one entry per identity at maximum capacity");
    ledger.Add(resources, 2, 8, true);
    const auto stored = ledger.StorageBytes();
    Check(stored > full && ledger.Result().d3d9Bytes == 16 && ledger.Result().totalBytes == 283,
        "separate GPU and CPU charges");
    Check(ledger.Covers([&](Collector& c) { c.Add(resources, 2, 4); }) &&
        !ledger.Covers([&](Collector& c) { c.Add(resources, 4, 4); }) &&
        ledger.StorageBytes() == stored && ledger.Result().totalBytes == 283,
        "verification cannot change the prepared budget");

    bool overflow = false;
    try { ledger.Add(resources, UINT64_MAX, 2); }
    catch (const std::bad_alloc&) { overflow = true; }
    Check(overflow && ledger.Result().totalBytes == 283, "multiplication overflow");
    overflow = false;
    try { (void)Collector::Sum(stored, UINT64_MAX); }
    catch (const std::bad_alloc&) { overflow = true; }
    Check(overflow, "adding storage to a full budget");
    std::printf("PASS resource budget: empty=%llu measured=%zu charged=%llu\n",
        static_cast<unsigned long long>(empty), requested, static_cast<unsigned long long>(full));
    return 0;
} catch (const std::bad_alloc&) {
    std::fputs("FAIL unexpected allocation error measuring resource budget\n", stderr);
    return 1;
}
