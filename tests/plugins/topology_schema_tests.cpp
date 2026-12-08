#include "../../src/plugins/manager.hpp"
#include <mms/topology.h>
#include <mms/schema_data.h>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace mikumikustudio {
bool D3D12NativeAvailable() { return false; }
}

namespace plugins = mikumikustudio::plugins;
namespace fs = std::filesystem;

namespace {
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)

MmsString S(const char* text) { return {text, std::strlen(text)}; }

struct ProbePlugin {
    MmsHostV1 host{};
    MmsTopologyApiV1 topology{};
    MmsSchemaDataApiV1 schema{};
};

ProbePlugin* activeProbe = nullptr;

MmsResult MMS_CALL ProbeCreate(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    auto* p = new ProbePlugin();
    p->host = *host;
    activeProbe = p;
    *out = p;
    return MMS_OK;
}
MmsResult MMS_CALL ProbeStart(void* instance) {
    auto* p = static_cast<ProbePlugin*>(instance);
    if (p->host.queryService(p->host.context, S("mms.scene.topology"), 1, 0, sizeof(p->topology), &p->topology) != MMS_OK) return MMS_E_FAILED;
    if (p->host.queryService(p->host.context, S("mms.data.schema"), 1, 0, sizeof(p->schema), &p->schema) != MMS_OK) return MMS_E_FAILED;
    return MMS_OK;
}
void MMS_CALL ProbeOnEvent(void*, const MmsEventV1*) {}
MmsResult MMS_CALL ProbeStop(void*) { return MMS_OK; }
void MMS_CALL ProbeDestroy(void* instance) {
    auto* p = static_cast<ProbePlugin*>(instance);
    if (activeProbe == p) activeProbe = nullptr;
    delete p;
}
}  // namespace

extern "C" MmsResult MMS_CALL MMSPluginGetApi(
    uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    if (!out || bytes < sizeof(MmsPluginApiV1)) return MMS_E_ARGUMENT;
    *out = {plugins::Header<MmsPluginApiV1>(), &ProbeCreate, &ProbeStart, &ProbeOnEvent, &ProbeStop, &ProbeDestroy};
    return MMS_OK;
}

int main() {
    try {
        const auto exe = GetModuleHandleW(nullptr);
        CHECK(exe != nullptr);
        wchar_t buf[32768]{};
        const auto len = GetModuleFileNameW(exe, buf, 32768);
        CHECK(len > 0 && len < 32768);
        const auto scratch = fs::path(buf).parent_path() /
            (L"topology-schema-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        fs::create_directories(scratch);

        plugins::Manager manager(scratch, [](const std::string&) {});
        CHECK(manager.AttachInternalPlugin(exe, "org.example.topology-schema") == MMS_OK);
        CHECK(activeProbe != nullptr);
        auto& p = *activeProbe;

        // 1. mms.scene.topology 1.0
        const MmsObjectRef obj{{0x11223344ull, 0x55667788ull}, 3ull};
        const MmsId srcVtx{100ull, 200ull};
        MmsId gen0{}, gen0Again{}, gen1{};
        CHECK(p.topology.deriveId(p.topology.context, obj, MMS_TOPOLOGY_VERTEX, srcVtx, 0ull, &gen0) == MMS_OK);
        CHECK(p.topology.deriveId(p.topology.context, obj, MMS_TOPOLOGY_VERTEX, srcVtx, 0ull, &gen0Again) == MMS_OK);
        CHECK(p.topology.deriveId(p.topology.context, obj, MMS_TOPOLOGY_VERTEX, srcVtx, 1ull, &gen1) == MMS_OK);
        CHECK(gen0.lo == gen0Again.lo && gen0.hi == gen0Again.hi);
        CHECK((gen0.lo != gen1.lo || gen0.hi != gen1.hi) && (gen0.lo || gen0.hi));
        CHECK(p.topology.deriveId(p.topology.context, obj, 99u, srcVtx, 0ull, &gen0) == MMS_E_ARGUMENT);

        MmsTopologyEntryV1 entries[2]{
            {plugins::Header<MmsTopologyEntryV1>(), gen0, srcVtx, MMS_TOPOLOGY_VERTEX, 0u, 0u, 0u},
            {plugins::Header<MmsTopologyEntryV1>(), gen1, srcVtx, MMS_TOPOLOGY_VERTEX, 1u, 0u, 0u},
        };
        MmsHandle mapHandle = 0;
        MmsSpan span{entries, 2u, sizeof(MmsTopologyEntryV1), 1u};
        CHECK(p.topology.registerMap(p.topology.context, obj, span, &mapHandle) == MMS_OK && mapHandle != 0);

        // Duplicate generatedId rejected
        MmsTopologyEntryV1 dup[2]{entries[0], entries[0]};
        MmsHandle badMap = 0;
        CHECK(p.topology.registerMap(p.topology.context, obj, {dup, 2u, sizeof(MmsTopologyEntryV1), 1u}, &badMap) == MMS_E_CONFLICT && badMap == 0);

        MmsTopologyMapInfoV1 info{}; info.h = plugins::Header<MmsTopologyMapInfoV1>();
        CHECK(p.topology.queryMapInfo(p.topology.context, mapHandle, &info) == MMS_OK);
        CHECK(info.entryCount == 2u && (info.domainMask & (1u << MMS_TOPOLOGY_VERTEX)));

        MmsTopologyEntryV1 resolved{}; resolved.h = plugins::Header<MmsTopologyEntryV1>();
        CHECK(p.topology.resolveSource(p.topology.context, mapHandle, gen1, &resolved) == MMS_OK);
        CHECK(resolved.sourceId.lo == srcVtx.lo && resolved.sourceId.hi == srcVtx.hi && resolved.subIndex == 1u);

        MmsSpan genSpan{}; MmsHandle lease = 0;
        CHECK(p.topology.resolveGenerated(p.topology.context, mapHandle, srcVtx, MMS_TOPOLOGY_VERTEX, &genSpan, &lease) == MMS_OK);
        CHECK(genSpan.count == 2u && lease != 0);
        // Unregister must fail while leased
        CHECK(p.topology.unregisterMap(p.topology.context, mapHandle) == MMS_E_BUSY);
        CHECK(p.topology.releaseLease(p.topology.context, lease) == MMS_OK);
        CHECK(p.topology.unregisterMap(p.topology.context, mapHandle) == MMS_OK);
        CHECK(p.topology.queryMapInfo(p.topology.context, mapHandle, &info) == MMS_E_NOT_FOUND);

        // 2. mms.data.schema 1.0
        MmsSchemaDescV1 sdesc{plugins::Header<MmsSchemaDescV1>(), S("org.example.rig.settings"), 1u, 0u, 1024u};
        MmsHandle sHandle = 0;
        CHECK(p.schema.registerSchema(p.schema.context, &sdesc, &sHandle) == MMS_OK && sHandle != 0);
        CHECK(p.schema.registerSchema(p.schema.context, &sdesc, &sHandle) == MMS_E_CONFLICT);

        const uint8_t payloadA[6] = {1, 2, 3, 4, 5, 6};
        CHECK(p.schema.putBlock(p.schema.context, obj, S("org.example.rig.settings"), 1u, {payloadA, sizeof(payloadA)}) == MMS_OK);
        // Exceeding schema maxBytes rejected
        std::vector<uint8_t> tooBig(2048u, 0xAB);
        CHECK(p.schema.putBlock(p.schema.context, obj, S("org.example.rig.settings"), 1u, {tooBig.data(), tooBig.size()}) == MMS_E_MEMORY);

        // Export blob, unregister schema (simulating missing plugin on reopen), import onto target2 -> preserved as MMS_DATA_BLOCK_UNKNOWN!
        MmsBytes exported{}; MmsHandle expLease = 0;
        CHECK(p.schema.exportBlocks(p.schema.context, obj, &exported, &expLease) == MMS_OK && exported.bytes > 16u);
        std::vector<uint8_t> savedBlob(static_cast<const uint8_t*>(exported.data),
            static_cast<const uint8_t*>(exported.data) + exported.bytes);
        CHECK(p.schema.releaseLease(p.schema.context, expLease) == MMS_OK);
        CHECK(p.schema.unregisterSchema(p.schema.context, sHandle) == MMS_OK);

        const MmsObjectRef obj2{{0x99887766ull, 0x55443322ull}, 1ull};
        // Corrupted CRC rejected atomically
        std::vector<uint8_t> corrupt = savedBlob;
        corrupt.back() ^= 0xFFu;
        CHECK(p.schema.importBlocks(p.schema.context, obj2, {corrupt.data(), corrupt.size()}) == MMS_E_ARGUMENT);

        // Valid import preserves unregistered schema block verbatim with MMS_DATA_BLOCK_UNKNOWN
        CHECK(p.schema.importBlocks(p.schema.context, obj2, {savedBlob.data(), savedBlob.size()}) == MMS_OK);
        MmsDataBlockMetaV1 meta{}; meta.h = plugins::Header<MmsDataBlockMetaV1>();
        MmsBytes readPayload{}; MmsHandle readLease = 0;
        CHECK(p.schema.getBlock(p.schema.context, obj2, S("org.example.rig.settings"), &meta, &readPayload, &readLease) == MMS_OK);
        CHECK((meta.flags & MMS_DATA_BLOCK_UNKNOWN) != 0 && meta.version == 1u &&
              readPayload.bytes == sizeof(payloadA) && std::memcmp(readPayload.data, payloadA, sizeof(payloadA)) == 0);
        CHECK(p.schema.releaseLease(p.schema.context, readLease) == MMS_OK);

        // Re-exporting from obj2 still carries the unknown proprietary block intact
        MmsBytes reExported{}; MmsHandle reLease = 0;
        CHECK(p.schema.exportBlocks(p.schema.context, obj2, &reExported, &reLease) == MMS_OK && reExported.bytes == savedBlob.size());
        CHECK(p.schema.releaseLease(p.schema.context, reLease) == MMS_OK);
        CHECK(p.schema.removeBlock(p.schema.context, obj2, S("org.example.rig.settings")) == MMS_OK);

        CHECK(manager.Stop());
        std::error_code ec;
        fs::remove_all(scratch, ec);
        std::printf("topology_schema_tests: PASS (%u checks)\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
