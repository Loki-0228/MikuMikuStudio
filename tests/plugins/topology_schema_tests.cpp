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

void CheckSchemaBoundary(MmsSchemaDataApiV1& api, MmsSchemaDataApiV1& other, MmsObjectRef object) {
    constexpr size_t limit = 32u * 1024u * 1024u;
    std::vector<uint8_t> payload(limit, 0x5a);
    payload.front() = 0x19;
    payload.back() = 0xd4;
    const auto first = S("org.example.large"), second = S("org.example.tail");
    const auto owner = S("org.example.topology-schema");
    const size_t header = 16, record = 24;
    for (size_t tail : {0u, 1u}) {
        MmsSchemaDescV1 desc{plugins::Header<MmsSchemaDescV1>(), first, 2u, 0u, limit};
        MmsHandle mainSchema = 0, tailSchema = 0;
        CHECK(api.registerSchema(api.context, &desc, &mainSchema) == MMS_OK);
        CHECK(api.putBlock(api.context, object, first, 2, {payload.data(), limit - tail}) == MMS_OK);
        if (tail) {
            desc.schemaId = second;
            CHECK(api.registerSchema(api.context, &desc, &tailSchema) == MMS_OK);
            CHECK(api.putBlock(api.context, object, second, 2, {payload.data(), 2}) == MMS_E_MEMORY);
            CHECK(api.putBlock(api.context, object, second, 2, {&payload.back(), 1}) == MMS_OK);
        }
        MmsBytes blob{};
        MmsHandle lease = 0;
        CHECK(api.exportBlocks(api.context, object, &blob, &lease) == MMS_OK);
        const auto tailOffset = header + record + first.bytes + owner.bytes + limit - tail;
        CHECK(blob.bytes == tailOffset + (tail ? record + second.bytes + owner.bytes + 1 : 0));
        if (!tail) {
            // An independent plugin still has room, but this object is full.
            auto next = object;
            ++next.generation;
            const auto extra = S("org.other.extra");
            MmsSchemaDescV1 extraSchema{plugins::Header<MmsSchemaDescV1>(), extra, 1u, 0u, 1u};
            MmsHandle handle = 0;
            CHECK(other.registerSchema(other.context, &extraSchema, &handle) == MMS_OK);
            CHECK(other.putBlock(other.context, object, extra, 1, {payload.data(), 1}) == MMS_E_MEMORY);
            CHECK(other.putBlock(other.context, next, extra, 1, {payload.data(), 1}) == MMS_OK);
            CHECK(api.putBlock(api.context, next, first, 2, {payload.data(), 1}) == MMS_E_MEMORY);
            CHECK(api.removeBlock(api.context, object, first) == MMS_OK);
            CHECK(api.importBlocks(api.context, next, blob) == MMS_E_MEMORY);
            CHECK(other.removeBlock(other.context, next, extra) == MMS_OK);
            CHECK(other.unregisterSchema(other.context, handle) == MMS_OK);
            CHECK(api.importBlocks(api.context, object, blob) == MMS_OK);
            // One plugin cannot use imports to bypass its budget across objects.
            CHECK(api.importBlocks(api.context, next, blob) == MMS_E_MEMORY);
        }
        CHECK(api.removeBlock(api.context, object, first) == MMS_OK);
        CHECK(api.unregisterSchema(api.context, mainSchema) == MMS_OK);
        if (tail) {
            CHECK(api.removeBlock(api.context, object, second) == MMS_OK);
            CHECK(api.unregisterSchema(api.context, tailSchema) == MMS_OK);
            // The two blocks are individually legal, but one extra byte exceeds
            // the payload budget. Supply a valid checksum to exercise that gate.
            std::vector<uint8_t> oversized(blob.bytes + 1);
            std::memcpy(oversized.data(), blob.data, blob.bytes);
            const uint64_t bytes = 2;
            std::memcpy(oversized.data() + tailOffset + 16, &bytes, sizeof(bytes));
            uint32_t crc = 2166136261u;
            for (size_t n = header; n < oversized.size(); ++n) crc = (crc ^ oversized[n]) * 16777619u;
            std::memcpy(oversized.data() + 12, &crc, sizeof(crc));
            CHECK(api.importBlocks(api.context, object, {oversized.data(), oversized.size()}) == MMS_E_ARGUMENT);
            MmsDataBlockMetaV1 meta{plugins::Header<MmsDataBlockMetaV1>()};
            MmsBytes data{};
            MmsHandle read = 0;
            CHECK(api.getBlock(api.context, object, first, &meta, &data, &read) == MMS_E_NOT_FOUND);
        }
        CHECK(api.importBlocks(api.context, object, blob) == MMS_OK);
        CHECK(api.importBlocks(api.context, object, blob) == MMS_OK);
        CHECK(api.releaseLease(api.context, lease) == MMS_OK);
        const auto verify = [&](MmsString id, const uint8_t* expected, size_t size) {
            MmsDataBlockMetaV1 meta{plugins::Header<MmsDataBlockMetaV1>()};
            MmsBytes data{};
            MmsHandle read = 0;
            CHECK(api.getBlock(api.context, object, id, &meta, &data, &read) == MMS_OK);
            CHECK(meta.flags & MMS_DATA_BLOCK_UNKNOWN);
            CHECK(meta.revision == 2 && meta.version == 2 && meta.ownerPlugin.bytes == owner.bytes &&
                  !std::memcmp(meta.ownerPlugin.data, owner.data, owner.bytes));
            CHECK(data.bytes == size && !std::memcmp(data.data, expected, size));
            CHECK(api.releaseLease(api.context, read) == MMS_OK);
            CHECK(api.removeBlock(api.context, object, id) == MMS_OK);
        };
        verify(first, payload.data(), limit - tail);
        if (tail) verify(second, &payload.back(), 1);
    }
}

void CheckSchemaCount(MmsSchemaDataApiV1& api, MmsObjectRef object) {
    // Zero-byte blocks isolate record-count limits from payload budgets.
    const auto importRange = [&](uint32_t start, uint32_t count, bool duplicate = false) {
        std::vector<uint8_t> blob(16);
        std::memcpy(blob.data(), "MMSD", 4);
        const uint32_t version = 1;
        std::memcpy(blob.data() + 4, &version, 4);
        std::memcpy(blob.data() + 8, &count, 4);
        for (uint32_t i = 0; i < count; ++i) {
            const auto name = "unknown." + std::to_string(start + (duplicate ? 0 : i));
            const auto at = blob.size();
            blob.resize(at + 24);
            const uint32_t size = uint32_t(name.size());
            std::memcpy(blob.data() + at, &size, 4);
            std::memcpy(blob.data() + at + 8, &version, 4);
            blob.insert(blob.end(), name.begin(), name.end());
        }
        uint32_t crc = 2166136261u;
        for (size_t i = 16; i < blob.size(); ++i) crc = (crc ^ blob[i]) * 16777619u;
        std::memcpy(blob.data() + 12, &crc, 4);
        return api.importBlocks(api.context, object, {blob.data(), blob.size()});
    };
    const auto verify = [&](uint64_t revision) {
        MmsDataBlockMetaV1 meta{plugins::Header<MmsDataBlockMetaV1>()};
        MmsBytes data{};
        MmsHandle lease = 0;
        CHECK(api.getBlock(api.context, object, S("unknown.4095"), &meta, &data, &lease) == MMS_OK);
        CHECK(meta.revision == revision && !data.bytes && (meta.flags & MMS_DATA_BLOCK_UNKNOWN));
        CHECK(api.releaseLease(api.context, lease) == MMS_OK);
        CHECK(api.exportBlocks(api.context, object, &data, &lease) == MMS_OK);
        uint32_t count = 0;
        std::memcpy(&count, static_cast<const uint8_t*>(data.data) + 8, 4);
        CHECK(count == 4096);
        CHECK(api.releaseLease(api.context, lease) == MMS_OK);
    };
    CHECK(importRange(0, 4096) == MMS_OK);
    CHECK(importRange(4095, 2, true) == MMS_E_ARGUMENT);
    CHECK(importRange(4095, 2) == MMS_E_MEMORY);
    MmsSchemaDescV1 desc{plugins::Header<MmsSchemaDescV1>(), S("org.extra"), 1u, 0u, 1u};
    MmsHandle schema = 0;
    CHECK(api.registerSchema(api.context, &desc, &schema) == MMS_OK);
    CHECK(api.putBlock(api.context, object, desc.schemaId, 1, {}) == MMS_E_MEMORY);
    CHECK(api.unregisterSchema(api.context, schema) == MMS_OK);
    verify(1);
    CHECK(api.removeBlock(api.context, object, S("unknown.0")) == MMS_OK);
    CHECK(importRange(4095, 2) == MMS_OK);
    verify(2);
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
        CHECK(p.schema.removeBlock(p.schema.context, obj, S("org.example.rig.settings")) == MMS_OK);
        CHECK(manager.AttachInternalPlugin(exe, "org.other.topology-schema") == MMS_OK);
        CHECK(activeProbe && activeProbe != &p);
        CheckSchemaBoundary(p.schema, activeProbe->schema, obj);
        CheckSchemaCount(p.schema, obj);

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
