#include "../../src/plugins/legacy_factory.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>

namespace {
using mikumikustudio::plugins::HasUsableLegacyFactory;
using mikumikustudio::plugins::LegacyFactory;
using mikumikustudio::plugins::SelectLegacyFactory;

int checks = 0;

void Check(bool ok, const char* label) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}

bool SameName(const char* a, const char* b) {
    if (!a && !b) return true;
    if (!a || !b) return false;
    return std::strcmp(a, b) == 0;
}

void CheckFactory(const std::set<std::string>& exports, unsigned abi,
                  const char* create, const char* destroy, bool array, bool available,
                  const char* label) {
    const LegacyFactory f = SelectLegacyFactory(exports, abi);
    Check(SameName(f.create, create), label);
    Check(SameName(f.destroy, destroy), label);
    Check(f.array == array, label);
    Check(f.Available(exports) == available, label);
}
}  // namespace

int main() {
    // Out-of-range ABIs return empty unavailable descriptor.
    CheckFactory({"create1", "destroy1"}, 0, nullptr, nullptr, false, false, "abi 0 empty");
    CheckFactory({"create4", "destroy4"}, 5, nullptr, nullptr, false, false, "abi 5 empty");
    Check(!HasUsableLegacyFactory({}), "empty exports unusable");
    Check(!HasUsableLegacyFactory({"version"}), "version-only exports unusable");

    // ABI 1 & 2 require paired create/destroy exports.
    CheckFactory({"create1", "destroy1"}, 1, "create1", "destroy1", false, true, "abi 1 paired");
    CheckFactory({"create1"}, 1, "create1", "destroy1", false, false, "abi 1 missing destroy1");
    CheckFactory({"destroy1"}, 1, "create1", "destroy1", false, false, "abi 1 missing create1");
    CheckFactory({"create2", "destroy2"}, 2, "create2", "destroy2", false, true, "abi 2 paired");
    CheckFactory({"create2"}, 2, "create2", "destroy2", false, false, "abi 2 missing destroy2");
    Check(!HasUsableLegacyFactory({"create1"}), "abi 1 half-pair unusable");
    Check(HasUsableLegacyFactory({"create2", "destroy2"}), "abi 2 paired usable");

    // ABI 3 single vs array, process-owned (no destroy3), and simultaneous exports.
    CheckFactory({"create3", "destroy3"}, 3, "create3", "destroy3", false, true, "abi 3 paired");
    CheckFactory({"create3"}, 3, "create3", nullptr, false, true, "abi 3 process-owned");
    CheckFactory({"createArray3", "destroyArray3"}, 3, "createArray3", "destroyArray3", true, true,
                 "abi 3 array paired");
    CheckFactory({"createArray3"}, 3, "createArray3", "destroyArray3", true, false,
                 "abi 3 array missing destroyArray3");
    CheckFactory({"create3", "destroy3", "createArray3", "destroyArray3"}, 3,
                 "create3", "destroy3", false, true, "abi 3 prefers single when both exported");
    CheckFactory({"create3", "createArray3", "destroyArray3"}, 3,
                 "create3", nullptr, false, true, "abi 3 single process-owned beats array");
    Check(!HasUsableLegacyFactory({"createArray3"}), "abi 3 unpaired array unusable");
    Check(HasUsableLegacyFactory({"create3"}), "abi 3 process-owned usable");
    Check(HasUsableLegacyFactory({"createArray3", "destroyArray3"}), "abi 3 array usable");

    // ABI 4 single vs array, requires destroy4, and simultaneous exports.
    CheckFactory({"create4", "destroy4"}, 4, "create4", "destroy4", false, true, "abi 4 paired");
    CheckFactory({"create4"}, 4, "create4", "destroy4", false, false, "abi 4 missing destroy4");
    CheckFactory({"createArray4", "destroyArray4"}, 4, "createArray4", "destroyArray4", true, true,
                 "abi 4 array paired");
    CheckFactory({"createArray4"}, 4, "createArray4", "destroyArray4", true, false,
                 "abi 4 array missing destroyArray4");
    CheckFactory({"create4", "destroy4", "createArray4", "destroyArray4"}, 4,
                 "create4", "destroy4", false, true, "abi 4 prefers single when both exported");
    CheckFactory({"create4", "createArray4", "destroyArray4"}, 4,
                 "create4", "destroy4", false, false, "abi 4 unpaired create4 blocks array fallback");
    Check(!HasUsableLegacyFactory({"create4"}), "abi 4 unpaired single unusable");
    Check(!HasUsableLegacyFactory({"createArray4"}), "abi 4 unpaired array unusable");
    Check(HasUsableLegacyFactory({"createArray4", "destroyArray4"}), "abi 4 array usable");

    // Cross-ABI isolation.
    CheckFactory({"create4", "destroy4"}, 3, "create3", nullptr, false, false, "abi 3 ignores abi 4");
    CheckFactory({"create3", "destroy3"}, 4, "create4", "destroy4", false, false, "abi 4 ignores abi 3");

    std::printf("PASS legacy_factory_tests: %d checks\n", checks);
    return 0;
}
