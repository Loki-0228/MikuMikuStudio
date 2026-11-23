#include "mikumikustudio/frame_limits.hpp"
// Disk-backed cache of baked deformed meshes.  See the header for the archive
// naming contract, the PMM record layout and the file-lifetime rules.
#define NOMINMAX

#include "mikumikustudio/mesh_bake_cache.hpp"
#include "mesh_bake_replay.hpp"
#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/win32_file_path.hpp"
#include "../plugins/scene_resource_budget.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mesh_cache_history.hpp"
#include "../plugins/shared_history.hpp"
#endif

#include "mikumikustudio/mmd_app.hpp"

#include <Alembic/AbcCoreOgawa/All.h>
#include <Alembic/AbcGeom/All.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <io.h>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <system_error>
#include <utility>

namespace mikumikustudio {
namespace mesh_bake_cache {
namespace {

namespace Abc = Alembic::Abc;
namespace Geom = Alembic::AbcGeom;

using Mesh = deformed_mesh_capture::Mesh;

constexpr std::uint8_t kKindModel = 0;
constexpr std::uint8_t kKindAccessory = 1;
constexpr int kAccessorySlotCount = 255;

// 'M','M','S','C' as a little-endian 32-bit word.
constexpr std::uint32_t kRecordMagic = 0x43534D4Du;
constexpr std::uint32_t kRecordVersion = 1;
// The version 2 layout repeats version 1 and appends the time scale of every
// entry.  It is only written once an entry carries a scale other than 1.
constexpr std::uint32_t kRecordVersionV2 = 2;
// Version 3 = version 2 plus the cutoff layer of every entry (uint32).
constexpr std::uint32_t kRecordVersionV3 = 3;
constexpr char kLiveTimingKey[] = "mms.fbx.timing.v1";
constexpr char kAccessoryOverlayKey[] = "mds.mesh_cache.accessory_overlay.v1";
constexpr std::size_t kMaxRecordEntries = 512;
constexpr std::size_t kMaxRelativePathBytes = 512;
constexpr std::size_t kMaxSidecarStemBytes = 64;
constexpr std::size_t kHashChunkBytes = 64 * 1024;
// The timeline works in whole frames at a fixed 30 fps rate, and MMD accepts no
// frame beyond mikumikustudio::frame_limits::maximum.  A retime may not push a native range past it.
constexpr double kBakeFrameRate = 30.0;
constexpr double kMaxTimelineFrames = double(mikumikustudio::frame_limits::maximum);

std::string Utf8(const std::filesystem::path& path) { return path.u8string(); }

std::string Quoted(const std::filesystem::path& path) {
    return "'" + Utf8(path) + "'";
}

// ---------------------------------------------------------------------------
// Archive child naming
// ---------------------------------------------------------------------------

// One object of the scene.  The slot alone identifies the object; the kind
// separates the model and accessory slot arrays.
struct ObjectKey {
    unsigned kind = 0;
    int slot = 0;
    bool operator<(const ObjectKey& other) const {
        return kind != other.kind ? kind < other.kind : slot < other.slot;
    }
    bool operator==(const ObjectKey& other) const {
        return kind == other.kind && slot == other.slot;
    }
};

bool ParseDigits(const std::string& text, std::size_t begin, std::size_t end,
                 std::uint64_t& value) {
    if (begin >= end || end > text.size()) return false;
    std::uint64_t result = 0;
    for (std::size_t i = begin; i < end; ++i) {
        const char c = text[i];
        if (c < '0' || c > '9') return false;
        const std::uint64_t digit = std::uint64_t(c - '0');
        if (result > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
            return false;
        result = result * 10 + digit;
    }
    value = result;
    return true;
}

// Accepts exactly "model_<slot>_material_<m>_shader_<h>_pass_<p>" or the
// accessory variant.  A name from a foreign archive is rejected rather than
// guessed at, so nothing is bound to the wrong object.
bool ParseMeshName(const std::string& name, ObjectKey& key, std::uint64_t& material) {
    static constexpr char kModelPrefix[] = "model_";
    static constexpr char kAccessoryPrefix[] = "accessory_";
    static constexpr char kMaterial[] = "_material_";
    static constexpr char kShader[] = "_shader_";
    static constexpr char kPass[] = "_pass_";

    std::size_t cursor = 0;
    if (name.compare(0, sizeof kModelPrefix - 1, kModelPrefix) == 0) {
        key.kind = kKindModel;
        cursor = sizeof kModelPrefix - 1;
    } else if (name.compare(0, sizeof kAccessoryPrefix - 1, kAccessoryPrefix) == 0) {
        key.kind = kKindAccessory;
        cursor = sizeof kAccessoryPrefix - 1;
    } else {
        return false;
    }

    const auto materialAt = name.find(kMaterial, cursor);
    if (materialAt == std::string::npos) return false;
    const auto shaderAt = name.find(kShader, materialAt + (sizeof kMaterial - 1));
    if (shaderAt == std::string::npos) return false;
    const auto passAt = name.find(kPass, shaderAt + (sizeof kShader - 1));
    if (passAt == std::string::npos) return false;

    std::uint64_t slot = 0, shader = 0, pass = 0;
    if (!ParseDigits(name, cursor, materialAt, slot)) return false;
    if (!ParseDigits(name, materialAt + (sizeof kMaterial - 1), shaderAt, material))
        return false;
    if (!ParseDigits(name, shaderAt + (sizeof kShader - 1), passAt, shader))
        return false;
    if (!ParseDigits(name, passAt + (sizeof kPass - 1), name.size(), pass))
        return false;
    if (slot > std::uint64_t(std::numeric_limits<int>::max())) return false;
    key.slot = int(slot);
    return true;
}

const void* LiveObject(MMDApp& app, unsigned kind, int slot) {
    if (slot < 0) return nullptr;
    if (kind == kKindModel) {
        if (slot >= kModelSlotCount) return nullptr;
        return app.ModelSlot(slot);
    }
    if (kind == kKindAccessory) {
        if (slot >= kAccessorySlotCount) return nullptr;
        return app.AccessorySlot(slot);
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Open archives
// ---------------------------------------------------------------------------

using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;

// Each stream has its own cursor and reads the same pinned file even when a
// containing directory has moved. The filebuf borrows the FILE for its lifetime.
struct ArchiveStream {
    explicit ArchiveStream(File input) : file(std::move(input)), buffer(file.get()), stream(&buffer) {}
    File file;
    std::filebuf buffer;
    std::istream stream;
};

struct ArchiveReader {
    explicit ArchiveReader(File input) : input(std::move(input)), archive(
        Alembic::AbcCoreOgawa::ReadArchive(std::vector<std::istream*>{&this->input.stream}),
        "mesh_bake_cache") {}
    ArchiveStream input;
    Abc::IArchive archive;
};

// The retained backing is a read-only file handle and the metadata below.
// Only active playback owns the reopenable SDK reader and its private buffers.
struct Archive {
    std::filesystem::path file;
    // Directory this process created for its own copies.  A copy is only ever
    // removed when it sits in exactly that directory.
    std::filesystem::path ownerDirectory;
    bool temporary = false;
    bool rangeLimited = false;
    bool importedLocal = false;
    std::map<ObjectKey, std::shared_ptr<std::vector<std::wstring>>> materialNames;
    double firstSeconds = 0, endSeconds = 0;
    HANDLE fileHandle = INVALID_HANDLE_VALUE;
    std::unique_ptr<ArchiveReader> reader;

    ~Archive() {
        reader.reset();
        if (fileHandle != INVALID_HANDLE_VALUE) CloseHandle(fileHandle);
        if (!temporary || file.empty()) return;
        if (ownerDirectory.empty() || file.parent_path() != ownerDirectory) return;
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
    }
};

File OpenArchiveFile(const Archive& source) noexcept {
    const HANDLE file = ReOpenFile(source.fileHandle, GENERIC_READ, FILE_SHARE_READ, FILE_FLAG_RANDOM_ACCESS);
    if (file == INVALID_HANDLE_VALUE) return {nullptr, &std::fclose};
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(file), _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(file);
        return {nullptr, &std::fclose};
    }
    auto* stream = _fdopen(fd, "rb");
    if (!stream) _close(fd);
    return {stream, &std::fclose};
}

bool EnsureReader(Archive& source, std::string& error) {
    if (source.reader) return true;
    try {
        auto file = OpenArchiveFile(source);
        if (!file) {
            error = "Cannot open the mesh cache archive " + Quoted(source.file);
            return false;
        }
        auto reader = std::make_unique<ArchiveReader>(std::move(file));
        if (!reader->archive.valid()) {
            error = "The mesh cache file is not a readable Alembic archive: " + Quoted(source.file);
            return false;
        }
        source.reader = std::move(reader);
        return true;
    } catch (const std::exception& e) {
        error = "Cannot read " + Quoted(source.file) + " as an Alembic archive: " + e.what();
        return false;
    }
}

struct Child {
    std::size_t index = 0;  // index of the top-level archive child
    std::string name;
    std::vector<double> times;
    bool includesLegacyGeometry = false;
    bool vertexPatch = false;
};

struct ObjectEntry {
    ObjectKey key;
    LiveSampler liveSampler;
    int liveLastFrame = 0;
    std::shared_ptr<Archive> source;
    std::vector<Child> children;
    bool overlay = false;
    std::shared_ptr<const ObjectEntry> fallback;
    // Sampling reads the archive at seconds / timeScale, so this is the ratio
    // between the timeline the caller samples and the baked frames.  A retime
    // replaces the entry with a copy that carries the multiplied scale; the
    // archive, and therefore the geometry in it, is shared and never rewritten.
    double timeScale = 1;
    // The MMV layer whose output these meshes are (kNoCutoffLayer for a legacy
    // full-chain bake) and the host object generation they were sampled from.
    // The generation is a session value: a cache loaded from a project carries
    // 0 until the host binds it to the object it plays back on.
    std::uint32_t cutoffLayer = kNoCutoffLayer;
    std::uint64_t sourceGeneration = 0;
};

// Entries are held behind shared handles on purpose: building the next state of
// the cache then only copies map nodes and handles, never the frame-time tables
// or the open archives, and the commit can be a plain pointer swap.
using EntryHandle = std::shared_ptr<const ObjectEntry>;
using StoreMap = std::map<const void*, EntryHandle>;

EntryHandle BaseBinding(const EntryHandle& entry) noexcept {
    return entry && entry->overlay ? entry->fallback : entry;
}

struct Store {
    std::mutex mutex;
    StoreMap objects;
    StoreMap parkedObjects;
    // Bumped by every change of `objects`, so a retime plan can tell whether the
    // cache it was built from is still the live one.
    unsigned long long revision = 0;
    // Private directory of this process, created on first use with a random
    // name so that two running instances never share one.  Empty until then.
    std::filesystem::path sessionDirectory;
    unsigned long long tempCounter = 0;

    void RetireUnusedReader(const std::shared_ptr<Archive>& source) const noexcept {
        if (!source || !source->reader) return;
        const auto live = [&](const auto& item) {
            return item.second && (item.second->source == source ||
                (item.second->fallback && item.second->fallback->source == source));
        };
        if (std::none_of(objects.begin(), objects.end(), live)) source->reader.reset();
    }
    void ReplaceLiveEntries(StoreMap& candidate) noexcept {
        objects.swap(candidate);
        for (const auto& item : candidate)
            if (item.second) {
                RetireUnusedReader(item.second->source);
                if (item.second->fallback) RetireUnusedReader(item.second->fallback->source);
            }
    }
    void ClearEntries() noexcept {
        for (const auto& item : objects)
            if (item.second) {
                if (item.second->source) item.second->source->reader.reset();
                if (item.second->fallback && item.second->fallback->source) item.second->fallback->source->reader.reset();
            }
        objects.clear();
        parkedObjects.clear();
    }

    ~Store() {
        ClearEntries();
        if (sessionDirectory.empty()) return;
        std::error_code ignored;
        std::filesystem::remove(sessionDirectory, ignored);
    }
};

Store& GetStore() {
    static Store store;
    return store;
}

bool OpenArchive(const std::filesystem::path& file, bool temporary,
                 const std::filesystem::path& ownerDirectory,
                 std::shared_ptr<Archive>& out, std::string& error) {
    auto archive = std::make_shared<Archive>();
    archive->file = file;
    archive->ownerDirectory = ownerDirectory;
    archive->temporary = temporary;
    const auto nativePath = win32_file_path::Extended(file);
    archive->fileHandle = CreateFileW(nativePath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                     nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (archive->fileHandle == INVALID_HANDLE_VALUE) {
        error = "Cannot open the mesh cache archive " + Quoted(file);
        return false;
    }
    if (!EnsureReader(*archive, error)) return false;
    try {
        const auto properties=archive->reader->archive.getTop().getProperties();
        if (properties.getPropertyHeader("mdsImportedLocal"))
            archive->importedLocal = Abc::IBoolProperty(properties, "mdsImportedLocal").getValue();
        if(properties.getPropertyHeader("mdsBakeFirstFrame")||properties.getPropertyHeader("mdsBakeLastFrame")){
            const auto first=Abc::IInt32Property(properties,"mdsBakeFirstFrame").getValue();
            const auto last=Abc::IInt32Property(properties,"mdsBakeLastFrame").getValue();
            if(first<0||last<first||last>frame_limits::maximum)throw std::runtime_error("Invalid native bake frame range");
            archive->rangeLimited=true;archive->firstSeconds=first/30.;archive->endSeconds=(last+1)/30.;
        }
    }catch(const std::exception& e){error=e.what();return false;}
    out = std::move(archive);
    return true;
}

// Collects every mesh of the archive that follows the naming contract, grouped
// by the object it belongs to.  Children that do not match the contract are
// reported through `ignored` and skipped.
bool EnumerateChildren(Archive& archive,
                       std::map<ObjectKey, std::vector<Child>>& groups,
                       std::size_t& ignored, std::string& error) {
    try {
        const auto root = archive.reader->archive.getTop();
        for (std::size_t index = 0; index < root.getNumChildren(); ++index) {
            const std::string name = root.getChildHeader(index).getName();
            ObjectKey key;
            std::uint64_t material = 0;
            if (!ParseMeshName(name, key, material)) {
                ++ignored;
                continue;
            }
            Geom::IPolyMesh mesh(root, name);
            auto& schema = mesh.getSchema();
            const auto sampleCount = schema.getNumSamples();
            if (sampleCount == 0) {
                error = "The mesh cache archive child '" + name + "' has no samples";
                return false;
            }
            Child child;
            child.index = index;
            child.name = name;
            const auto properties = schema.getUserProperties();
            if (archive.importedLocal && key.kind == kKindAccessory) {
                if (material >= 65536) {
                    error = "Imported accessory material index is out of range";
                    return false;
                }
                auto& names = archive.materialNames[key];
                if (!names) names = std::make_shared<std::vector<std::wstring>>();
                const auto index = static_cast<size_t>(material);
                if (names->size() <= index) names->resize(index + 1);
                const auto* header = properties.valid() ? properties.getPropertyHeader("mdsMaterialName") : nullptr;
                if (header && Abc::IStringProperty::matches(*header)) {
                    const auto label = Abc::IStringProperty(properties, "mdsMaterialName").getValue();
                    (*names)[index] = std::filesystem::u8path(label).native();
                }
            }
            if (properties.valid() && properties.getPropertyHeader("mdsLegacyGeometry"))
                child.includesLegacyGeometry = Abc::IBoolProperty(properties,"mdsLegacyGeometry").getValue();
            if (properties.valid() && properties.getPropertyHeader("mdsVertexPatch"))
                child.vertexPatch = Abc::IBoolProperty(properties, "mdsVertexPatch").getValue();
            child.times.reserve(std::size_t(sampleCount));
            const auto sampling = schema.getTimeSampling();
            for (std::size_t sample = 0; sample < sampleCount; ++sample)
                child.times.push_back(sampling->getSampleTime(sample));
            groups[key].push_back(std::move(child));
        }
    } catch (const std::exception& e) {
        error = std::string("Cannot enumerate the mesh cache archive: ") + e.what();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Sampling
// ---------------------------------------------------------------------------

// A native range boundary on the retimed timeline.  The timeline holds whole
// 30 fps frames, so the boundary is snapped to one, half up, instead of keeping
// a fraction of a frame.  At a scale of 1 a boundary is already a whole frame and
// the half-up rounding absorbs the tiny error a division and multiplication
// round trip can leave, so the untimed behaviour is exactly the old one.
int ScaledBoundaryFrame(double seconds, double timeScale) {
    return static_cast<int>(std::floor(seconds * kBakeFrameRate * timeScale + 0.5));
}

bool EntryActiveAt(const ObjectEntry& entry, double seconds) {
    if (!std::isfinite(seconds)) return false;
    if (entry.liveSampler || !entry.source->rangeLimited) return true;
    return seconds >= ScaledBoundaryFrame(entry.source->firstSeconds, entry.timeScale) / kBakeFrameRate &&
           seconds < ScaledBoundaryFrame(entry.source->endSeconds, entry.timeScale) / kBakeFrameRate;
}

const ObjectEntry* PlaybackAt(const ObjectEntry& entry, double seconds) noexcept {
    if (EntryActiveAt(entry, seconds)) return &entry;
    if (entry.fallback && EntryActiveAt(*entry.fallback, seconds)) return entry.fallback.get();
    return nullptr;
}

bool IsNativeVertexPatch(const ObjectEntry& entry) {
    return entry.key.kind == kKindModel && !entry.liveSampler && entry.source &&
        entry.source->rangeLimited && !entry.source->importedLocal &&
        entry.cutoffLayer == kNoCutoffLayer && !entry.children.empty() &&
        std::all_of(entry.children.begin(), entry.children.end(), [](const Child& child) {
            return child.vertexPatch && !child.includesLegacyGeometry;
        });
}

bool SupportsNativeReplay(const ObjectEntry& entry) {
    if (entry.key.kind == kKindModel) return IsNativeVertexPatch(entry);
    if (entry.key.kind != kKindAccessory || entry.cutoffLayer != kNoCutoffLayer) return false;
    if (entry.liveSampler) return true;
    return entry.source && !entry.children.empty() &&
        std::none_of(entry.children.begin(), entry.children.end(), [](const Child& child) {
            return child.includesLegacyGeometry;
        });
}

bool SupportsNativeBinding(const ObjectEntry& entry) {
    return SupportsNativeReplay(entry) && (!entry.fallback || SupportsNativeReplay(*entry.fallback));
}

double ArchiveSampleTime(const ObjectEntry& entry, double seconds) {
    const double sourceSeconds = seconds / entry.timeScale;
    if (entry.source->importedLocal) return sourceSeconds + 1e-9;
    if (!entry.source->rangeLimited || !std::isfinite(sourceSeconds)) return sourceSeconds;
    // Alembic adds the sample offset to its start time. The timeline can
    // reach the same tick by dividing once, a few ULPs before that sum.
    return sourceSeconds + 4 * std::numeric_limits<double>::epsilon() * std::abs(sourceSeconds);
}

std::size_t SampleIndex(const std::vector<double>& times, double seconds) {
    if (times.empty()) return 0;
    if (!(seconds > times.front())) return 0;  // also clamps NaN
    if (seconds >= times.back()) return times.size() - 1;
    const auto above = std::upper_bound(times.begin(), times.end(), seconds);
    return std::size_t(above - times.begin()) - 1;
}

bool ReadMesh(const ArchiveReader& reader, const Child& child, std::size_t index,
              Mesh& out, std::string& error, std::uint64_t* budget = nullptr) {
    try {
        const auto root = reader.archive.getTop();
        Geom::IPolyMesh mesh(root, child.name);
        auto& schema = mesh.getSchema();
        const auto selector = Abc::ISampleSelector(Abc::index_t(index));
        if (budget) {
            const auto charge = [&](const auto& property, std::uint64_t stride) {
                Alembic::Util::Dimensions size;
                property.getDimensions(size, selector);
                if (size.numPoints() > *budget / stride) throw std::bad_alloc();
                *budget -= size.numPoints() * stride;
            };
            charge(schema.getPositionsProperty(), 128);
            charge(schema.getFaceIndicesProperty(), 32);
        }
        const auto sample = schema.getValue(selector);

        std::size_t vertexCount = 0;
        const auto positions = sample.getPositions();
        if (positions) vertexCount = positions->size();

        out = Mesh{};
        out.name = child.name;
        out.vertexPatch = child.vertexPatch;
        const auto properties=schema.getUserProperties();
        // The source-vertex map is read whenever the archive carries it: a
        // layer bake stores it for the complete object too, because the replay
        // maps every unrecordable field through it.  The map is taken verbatim
        // - UINT32_MAX entries mean "no source row" and cover both generated
        // vertices and the unselected rows of a partial patch. A legacy
        // complete archive without the map has unknown source rows and leaves
        // the vector empty; a partial patch without the map is refused.
        if(vertexCount&&properties.valid()&&properties.getPropertyHeader("mdsSourceVertices")){
            const auto sourceIds=Abc::IUInt32ArrayProperty(properties,"mdsSourceVertices").getValue(selector);
            if(!sourceIds||sourceIds->size()!=vertexCount){error="Invalid source-vertex map in baked mesh";return false;}
            out.sourceVertices.assign(sourceIds->get(),sourceIds->get()+sourceIds->size());
        }else if(out.vertexPatch&&vertexCount){error="Invalid source-vertex map in baked mesh";return false;}
        // A frame the exporter back-filled with an empty sample carries no
        // positions; its index stream is left over from a later frame and is
        // meaningless here, so the mesh is simply empty.
        if (vertexCount == 0) return true;

        out.positions.reserve(vertexCount);
        for (std::size_t i = 0; positions && i < vertexCount; ++i) {
            const auto& position = (*positions)[i];
            out.positions.push_back({position.x, position.y, position.z});
        }

        const auto uvs =
            schema.getUVsParam().getExpandedValue(selector).getVals();
        const std::size_t uvCount = uvs ? uvs->size() : 0;
        if (uvCount != 0 && uvCount != vertexCount) {
            error = "The mesh cache archive child '" + child.name +
                    "' has a UV count that does not match its vertex count";
            return false;
        }
        out.uvs.reserve(uvCount);
        for (std::size_t i = 0; uvs && i < uvCount; ++i) {
            const auto& uv = (*uvs)[i];
            out.uvs.push_back({uv[0], uv[1]});
        }

        if(schema.getNormalsParam().valid()){
            const auto normals=schema.getNormalsParam().getExpandedValue(selector).getVals();
            if(normals&&normals->size()==vertexCount)for(size_t i=0;i<vertexCount;++i){const auto& n=(*normals)[i];out.normals.push_back({n.x,n.y,n.z});}
        }
        const auto indices = sample.getFaceIndices();
        const auto counts = sample.getFaceCounts();
        if (counts && indices) {
            std::size_t cursor = 0;
            for (std::size_t face = 0; face < counts->size(); ++face) {
                const std::int32_t corners = (*counts)[face];
                if (corners < 3 || cursor + std::size_t(corners) > indices->size()) {
                    error = "The mesh cache archive child '" + child.name +
                            "' has a malformed face list";
                    return false;
                }
                for (std::int32_t corner = 1; corner + 1 < corners; ++corner) {
                    const std::int32_t triangle[3] = {(*indices)[cursor],
                                                      (*indices)[cursor + std::size_t(corner)],
                                                      (*indices)[cursor + std::size_t(corner) + 1]};
                    for (const std::int32_t vertex : triangle) {
                        if (vertex < 0 || std::size_t(vertex) >= vertexCount) {
                            error = "The mesh cache archive child '" + child.name +
                                    "' has an out-of-range face index";
                            return false;
                        }
                        out.indices.push_back(vertex);
                    }
                }
                cursor += std::size_t(corners);
            }
            if (cursor != indices->size()) {
                error = "The mesh cache archive child '" + child.name +
                        "' has trailing face indices";
                return false;
            }
        }
    } catch (const std::bad_alloc&) {
        if (budget) throw;
        error = "Cannot allocate a mesh cache sample";
        return false;
    } catch (const std::exception& e) {
        error = "Cannot read '" + child.name + "' from the mesh cache: " + e.what();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Private temporary copies
// ---------------------------------------------------------------------------

// Shared root that every instance of the application uses: the fixed
// <executable directory>/cache/mesh_bake_cache.  It depends on neither the
// process cwd, TEMP/TMP, the executable file name nor the user profile, so an
// installation always keeps its private copies beside its own executable.  The
// directory is created when needed and is never removed by this module, not
// even recursively.  An empty result means the executable directory could not
// be obtained, and the caller must refuse rather than fall back elsewhere.
std::filesystem::path SharedRoot() {
    return local_data::CacheFile(L"mesh_bake_cache");
}

// Creates (once) the directory this process owns for its own copies: an
// unguessable name under the shared root, and the directory is only accepted
// when this call created it, so a second running instance can never end up
// sharing or deleting another instance's directory.
bool EnsureSessionDirectory(std::filesystem::path& directory, std::string& error) {
    auto& store = GetStore();
    if (!store.sessionDirectory.empty()) {
        std::error_code existsError;
        if (std::filesystem::is_directory(store.sessionDirectory, existsError)) {
            directory = store.sessionDirectory;
            return true;
        }
        store.sessionDirectory.clear();
    }

    const auto root = SharedRoot();
    // Without the executable directory there is no application data root this
    // module is allowed to write to.  Fail before creating anything: joining an
    // empty path would silently produce a directory relative to the process cwd
    // or whatever the filesystem resolves it against.
    if (root.empty()) {
        error =
            "Cannot locate the mesh cache root directory: the application "
            "executable directory is unavailable";
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    if (ec) {
        error = "Cannot create the mesh cache root directory " + Quoted(root) + ": " +
                ec.message();
        return false;
    }

    std::random_device device;
    std::mt19937_64 generator(device() ^
                              static_cast<std::uint64_t>(
                                  std::chrono::steady_clock::now()
                                      .time_since_epoch()
                                      .count()));
    const std::string prefix =
        "mesh-cache-" + std::to_string(GetCurrentProcessId()) + "-";
    for (int attempt = 0; attempt < 32; ++attempt) {
        char suffix[33]{};
        std::snprintf(suffix, sizeof suffix, "%016llx%016llx",
                      static_cast<unsigned long long>(generator()),
                      static_cast<unsigned long long>(generator()));
        const auto candidate = root / (prefix + suffix);
        ec.clear();
        // create_directory fails when the name is already taken, which is the
        // ownership test: only a directory this call created is ours.
        if (std::filesystem::create_directory(candidate, ec)) {
            store.sessionDirectory = candidate;
            directory = candidate;
            return true;
        }
        if (ec) {
            error = "Cannot create the private mesh cache directory " +
                    Quoted(candidate) + ": " + ec.message();
            return false;
        }
    }
    error = "Cannot find a free private mesh cache directory under " + Quoted(root);
    return false;
}

bool CopyToPrivateFile(const std::filesystem::path& abc,
                       std::filesystem::path& copy,
                       std::filesystem::path& ownerDirectory, std::string& error) {
    auto& store = GetStore();
    std::filesystem::path directory;
    if (!EnsureSessionDirectory(directory, error)) return false;
    ownerDirectory = directory;
    copy = directory / ("mesh-" + std::to_string(++store.tempCounter) + ".abc");
    std::error_code ec;
    std::filesystem::copy_file(abc, copy,
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        error = "Cannot copy " + Quoted(abc) + " into the mesh cache: " + ec.message();
        std::filesystem::remove(copy, ec);
        return false;
    }
    return true;
}

bool OpenPrivateArchive(const std::filesystem::path& path, std::shared_ptr<Archive>& out,
                        std::string& error) {
    std::filesystem::path copy, ownerDirectory;
    if (!CopyToPrivateFile(path, copy, ownerDirectory, error)) return false;
    try {
        if (OpenArchive(copy, true, ownerDirectory, out, error)) return true;
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove(copy, ignored);
        throw;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Record codec
// ---------------------------------------------------------------------------

struct DiskEntry {
    ObjectKey key;
    std::string relativePath;
    double timeScale = 1;
    std::uint32_t cutoffLayer = kNoCutoffLayer;
};

void AppendU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8)
        out.push_back(std::uint8_t((value >> shift) & 0xFFu));
}

void AppendU8(std::vector<std::uint8_t>& out, std::uint8_t value) {
    out.push_back(value);
}

// The version 2 layout stores an IEEE 754 binary64 as eight little-endian bytes,
// so the record is independent of the byte order of the machine that wrote it.
void AppendF64(std::vector<std::uint8_t>& out, double value) {
    static_assert(sizeof(double) == sizeof(std::uint64_t),
                  "the record stores a time scale as an IEEE 754 binary64");
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    for (int shift = 0; shift < 64; shift += 8)
        out.push_back(std::uint8_t((bits >> shift) & 0xFFu));
}

bool TakeU8(const std::vector<std::uint8_t>& value, std::size_t& cursor,
            std::uint8_t& out) {
    if (cursor >= value.size()) return false;
    out = value[cursor++];
    return true;
}

bool TakeU32(const std::vector<std::uint8_t>& value, std::size_t& cursor,
             std::uint32_t& out) {
    if (cursor + 4 > value.size()) return false;
    out = std::uint32_t(value[cursor]) | (std::uint32_t(value[cursor + 1]) << 8) |
          (std::uint32_t(value[cursor + 2]) << 16) |
          (std::uint32_t(value[cursor + 3]) << 24);
    cursor += 4;
    return true;
}

bool TakeF64(const std::vector<std::uint8_t>& value, std::size_t& cursor,
             double& out) {
    if (cursor + 8 > value.size()) return false;
    std::uint64_t bits = 0;
    for (int shift = 0; shift < 64; shift += 8)
        bits |= std::uint64_t(value[cursor + std::size_t(shift / 8)]) << shift;
    cursor += 8;
    std::memcpy(&out, &bits, sizeof out);
    return true;
}

// A time scale this module may act on: finite and strictly positive, so it can
// never invert, freeze or overflow the sampling division.
bool ValidTimeScale(double timeScale) {
    return std::isfinite(timeScale) && timeScale > 0;
}

std::vector<std::uint8_t> EncodeRecord(const std::vector<DiskEntry>& entries,
                                       std::uint32_t version) {
    std::vector<std::uint8_t> value;
    value.reserve(12 + entries.size() * 40);
    AppendU32(value, kRecordMagic);
    AppendU32(value, version);
    AppendU32(value, std::uint32_t(entries.size()));
    for (const auto& entry : entries) {
        AppendU8(value, std::uint8_t(entry.key.kind));
        AppendU8(value, 0);
        AppendU8(value, 0);
        AppendU8(value, 0);
        AppendU32(value, std::uint32_t(entry.key.slot));
        AppendU32(value, std::uint32_t(entry.relativePath.size()));
        value.insert(value.end(), entry.relativePath.begin(), entry.relativePath.end());
        if (version >= kRecordVersionV2) AppendF64(value, entry.timeScale);
        if (version >= kRecordVersionV3) AppendU32(value, entry.cutoffLayer);
    }
    return value;
}

bool ValidSlot(const ObjectKey& key) {
    if (key.kind == kKindModel) return key.slot >= 0 && key.slot < kModelSlotCount;
    if (key.kind == kKindAccessory)
        return key.slot >= 0 && key.slot < kAccessorySlotCount;
    return false;
}

// Rejects anything the module would not have written: the path must stay inside
// the PMM directory, carry no NUL or control byte and name a sidecar.
bool ValidRelativePath(const std::string& text, std::string& why) {
    const std::string suffix = kSidecarSuffix;
    if (text.empty() || text.size() > kMaxRelativePathBytes) {
        why = "the sidecar path length is out of range";
        return false;
    }
    for (const char c : text) {
        if (c == '\0' || static_cast<unsigned char>(c) < 0x20) {
            why = "the sidecar path contains a control byte";
            return false;
        }
    }
    if (text.size() <= suffix.size() ||
        text.compare(text.size() - suffix.size(), suffix.size(), suffix) != 0) {
        why = "the sidecar path does not end in " + suffix;
        return false;
    }
    const std::filesystem::path path = std::filesystem::u8path(text);
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) {
        why = "the sidecar path is absolute";
        return false;
    }
    for (const auto& part : path) {
        if (part == L".." || part == L"." || part.empty()) {
            why = "the sidecar path leaves the project directory";
            return false;
        }
    }
    return true;
}

// Full structural validation.  Nothing is installed until this has accepted the
// whole value, so a malformed record cannot half-apply.  `expectedVersion` is
// the version the key the value was read from promises: a record whose internal
// version disagrees with its key is rejected rather than guessed at.
bool ParseRecord(const std::vector<std::uint8_t>& value,
                 std::uint32_t expectedVersion, std::vector<DiskEntry>& entries,
                 std::string& error) {
    std::size_t cursor = 0;
    std::uint32_t magic = 0, version = 0, count = 0;
    if (!TakeU32(value, cursor, magic) || magic != kRecordMagic) {
        error = "The mesh cache record does not start with its magic number";
        return false;
    }
    if (!TakeU32(value, cursor, version) || version != expectedVersion) {
        error = "The mesh cache record has an unsupported version";
        return false;
    }
    if (!TakeU32(value, cursor, count) || count > kMaxRecordEntries) {
        error = "The mesh cache record has an invalid entry count";
        return false;
    }

    std::vector<DiskEntry> parsed;
    parsed.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        std::uint8_t kind = 0, reserved1 = 0, reserved2a = 0, reserved2b = 0;
        std::uint32_t slot = 0, pathBytes = 0;
        if (!TakeU8(value, cursor, kind) || !TakeU8(value, cursor, reserved1) ||
            !TakeU8(value, cursor, reserved2a) || !TakeU8(value, cursor, reserved2b) ||
            !TakeU32(value, cursor, slot) || !TakeU32(value, cursor, pathBytes)) {
            error = "The mesh cache record is shorter than its entry count requires";
            return false;
        }
        if (reserved1 != 0 || reserved2a != 0 || reserved2b != 0) {
            error = "The mesh cache record has a non-zero reserved byte";
            return false;
        }
        if (pathBytes == 0 || pathBytes > kMaxRelativePathBytes ||
            cursor + pathBytes > value.size()) {
            error = "The mesh cache record has an invalid sidecar path length";
            return false;
        }
        DiskEntry entry;
        entry.key.kind = kind;
        entry.key.slot = int(slot);
        entry.relativePath.assign(
            reinterpret_cast<const char*>(value.data() + cursor), pathBytes);
        cursor += pathBytes;
        // The version 2 layout appends the time scale of this entry, and the
        // version 3 layout its cutoff layer.  A record that is short here, or
        // that carries a value which could never have been written, is rejected
        // as a whole.
        if (version >= kRecordVersionV2) {
            if (!TakeF64(value, cursor, entry.timeScale)) {
                error = "The mesh cache record is shorter than its time scales require";
                return false;
            }
            if (!ValidTimeScale(entry.timeScale)) {
                error = "The mesh cache record carries an invalid time scale";
                return false;
            }
        }
        if (version >= kRecordVersionV3) {
            if (!TakeU32(value, cursor, entry.cutoffLayer)) {
                error = "The mesh cache record is shorter than its cutoff layers require";
                return false;
            }
            if (entry.cutoffLayer != kNoCutoffLayer && entry.cutoffLayer > 65535u) {
                error = "The mesh cache record carries an invalid cutoff layer";
                return false;
            }
        }
        if (!ValidSlot(entry.key)) {
            error = "The mesh cache record names an out-of-range object slot";
            return false;
        }
        if (!ValidRelativePath(entry.relativePath, error)) return false;
        for (const auto& previous : parsed) {
            if (previous.key == entry.key) {
                error = "The mesh cache record names the same object slot twice";
                return false;
            }
        }
        parsed.push_back(std::move(entry));
    }
    if (cursor != value.size()) {
        error = "The mesh cache record has trailing bytes";
        return false;
    }
    entries = std::move(parsed);
    return true;
}

// ---------------------------------------------------------------------------
// Persistent sidecars
// ---------------------------------------------------------------------------

// Content hash used to name a published sidecar.  Two independent 64-bit
// accumulators make an accidental clash between different bakes negligible.
bool HashFile(const Archive& source, std::uint64_t& first,
              std::uint64_t& second, std::uint64_t& size, std::string& error) {
    auto file = OpenArchiveFile(source);
    if (!file) {
        error = "Cannot read the mesh cache archive " + Quoted(source.file);
        return false;
    }
    ArchiveStream input(std::move(file));
    auto& stream = input.stream;
    std::uint64_t fnv = 14695981039346656037ull;
    std::uint64_t mix = 0x9E3779B97F4A7C15ull;
    std::vector<char> buffer(kHashChunkBytes);
    size = 0;
    while (stream) {
        stream.read(buffer.data(), std::streamsize(buffer.size()));
        const std::streamsize got = stream.gcount();
        for (std::streamsize i = 0; i < got; ++i) {
            const auto byte = static_cast<unsigned char>(buffer[std::size_t(i)]);
            fnv ^= byte;
            fnv *= 1099511628211ull;
            mix ^= byte;
            mix += 0x165667B19E3779F9ull;
            mix = (mix << 31) | (mix >> 33);
            mix *= 0x9E3779B97F4A7C15ull;
        }
        size += std::uint64_t(got);
    }
    if (!stream.eof()) {
        error = "Cannot read the mesh cache archive " + Quoted(source.file);
        return false;
    }
    first = fnv;
    second = mix;
    return true;
}

std::string ShortStem(const std::string& stem) {
    if (stem.size() <= kMaxSidecarStemBytes) return stem;
    std::size_t cut = kMaxSidecarStemBytes;
    while (cut > 0 && (static_cast<unsigned char>(stem[cut]) & 0xC0u) == 0x80u) --cut;
    return stem.substr(0, cut);
}

// Copies `archive` next to the PMM under a name that is unique per archive
// content, and returns the path relative to the PMM directory.  An existing
// sidecar with that name came from the same bytes, so it is reused as is.  Old
// sidecars of earlier versions are never removed here: the caller may still
// hold a PMM that points at them.
bool PublishSidecar(const std::filesystem::path& directory,
                    const std::filesystem::path& pmmStem, const Archive& archive,
                    std::string& relative, std::string& error) {
    std::uint64_t first = 0, second = 0, size = 0;
    if (!HashFile(archive, first, second, size, error)) return false;
    char hash[33]{};
    std::snprintf(hash, sizeof hash, "%016llx%016llx",
                  static_cast<unsigned long long>(first),
                  static_cast<unsigned long long>(second));
    const std::string name =
        ShortStem(Utf8(pmmStem)) + "." + hash + kSidecarSuffix;
    const auto target = directory / std::filesystem::u8path(name);

    std::error_code ec;
    if (!std::filesystem::exists(target, ec)) {
        const auto staging = directory / std::filesystem::u8path(
            name + ".partial-" + std::to_string(GetCurrentProcessId()) + "-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        auto file = OpenArchiveFile(archive);
        if (!file) {
            error = "Cannot read the mesh cache archive " + Quoted(archive.file);
            return false;
        }
        ArchiveStream input(std::move(file));
        std::ofstream output(staging, std::ios::binary | std::ios::trunc);
        output << input.stream.rdbuf();
        output.close();
        if (!output || std::filesystem::file_size(staging, ec) != size || ec) {
            error = "Cannot publish the mesh cache sidecar next to the project: " + Quoted(staging);
            std::error_code ignored;
            std::filesystem::remove(staging, ignored);
            return false;
        }
        std::filesystem::rename(staging, target, ec);
        if (ec && !std::filesystem::exists(target, ec)) {
            error = "Cannot move the mesh cache sidecar into place: " + ec.message();
            std::error_code ignored;
            std::filesystem::remove(staging, ignored);
            return false;
        }
        std::error_code ignored;
        std::filesystem::remove(staging, ignored);
    }

    std::uintmax_t published = 0;
    ec.clear();
    published = std::filesystem::file_size(target, ec);
    if (ec || published != size) {
        error = "The published mesh cache sidecar " + Quoted(target) +
                " does not match the cached archive";
        return false;
    }
    relative = name;
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// Retime
// ---------------------------------------------------------------------------

// One prepared retime.  The type is opaque outside this file: a caller only
// hands the pointer back to CommitTimeScale.
struct TimeScalePlan {
    // Cache revision the plan was built from.  A plan whose revision is no
    // longer the live one was overtaken by another change of the cache.
    unsigned long long revision = 0;
    // Set once the plan has been applied, so it cannot be applied twice.
    bool consumed = false;
    // Complete next state: the entries that were live when the plan was built,
    // each a copy that carries the multiplied time scale and shares the archive
    // of the entry it came from.  No archive is reopened and no file is copied.
    StoreMap objects;
};

namespace {

double ImportedAccessoryEndFrame(const ObjectEntry& entry) noexcept {
    double end = 0;
    for (const auto& child : entry.children)
        if (!child.times.empty()) end = (std::max)(end, child.times.back() * kBakeFrameRate);
    return end;
}

// Rejects a retimed entry the timeline cannot hold: the sampling division must
// stay exact enough to be useful, and a native range may not be pushed past the
// last frame MMD accepts.
bool ValidRetimedEntry(const ObjectEntry& entry, double timeScale,
                       std::string& why) {
    if (!ValidTimeScale(timeScale)) {
        why = "the resulting time scale is not a finite positive number";
        return false;
    }
    if (entry.liveSampler) {
        if (entry.liveLastFrame * timeScale <= kMaxTimelineFrames) return true;
        why = "the resulting FBX frame range would leave the timeline";
        return false;
    }
    const auto& source = *entry.source;
    if (!source.rangeLimited) {
        if (!source.importedLocal || entry.key.kind != kKindAccessory ||
            ImportedAccessoryEndFrame(entry) * timeScale <= kMaxTimelineFrames) return true;
        why = "the resulting Alembic frame range would leave the timeline";
        return false;
    }
    const double first = source.firstSeconds * kBakeFrameRate * timeScale;
    const double last = source.endSeconds * kBakeFrameRate * timeScale;
    if (!std::isfinite(first) || !std::isfinite(last) || first < 0 || last < first ||
        last > kMaxTimelineFrames) {
        why = "the resulting frame range would leave the timeline";
        return false;
    }
    return true;
}

std::shared_ptr<ObjectEntry> MakeLiveEntry(int slot, int lastFrame, LiveSampler sampler) {
    if (slot < 0 || slot >= kAccessorySlotCount || lastFrame < 0 ||
        lastFrame > kMaxTimelineFrames || !sampler)
        throw std::runtime_error("Invalid live FBX binding");
    auto entry = std::make_shared<ObjectEntry>();
    entry->key = {kKindAccessory, slot};
    entry->liveSampler = std::move(sampler);
    entry->liveLastFrame = lastFrame;
    return entry;
}

#if !MMD_ORIGINAL_PROFILE
MmsResult MeasureBinding(const ObjectEntry* entry, plugins::resource_budget::Collector& out, bool includeFiles) {
    if (!entry) return MMS_OK;
    for (const auto* part : {entry, entry->fallback.get()}) {
        if (!part) continue;
        out.Array(part, 1);
        out.Vector(part->children);
        for (const auto& child : part->children) { out.String(child.name); out.Vector(child.times); }
        if (part->liveSampler) part->liveSampler->MeasureResources(out);
        if (part->source) {
            const auto& archive = *part->source;
            uint64_t bytes = sizeof(archive);
            if (includeFiles) {
                LARGE_INTEGER length{};
                if (!GetFileSizeEx(archive.fileHandle, &length) || length.QuadPart < 0) return MMS_E_FAILED;
                bytes = plugins::resource_budget::Collector::Sum(bytes, uint64_t(length.QuadPart));
            }
            out.Add(&archive, 1, bytes);
            out.String(archive.file.native());
            out.String(archive.ownerDirectory.native());
            out.Nodes(archive.materialNames);
            for (const auto& group : archive.materialNames) {
                out.Array(group.second.get(), 1);
                out.Vector(*group.second);
                for (const auto& name : *group.second) out.String(name);
            }
        }
    }
    return MMS_OK;
}

bool ParkImport(Store& store, const void* object, EntryHandle entry, std::string& error) {
    if (!object || store.objects.find(object) != store.objects.end() ||
        !store.parkedObjects.try_emplace(object, std::move(entry)).second) {
        error = "The accessory already has a mesh cache binding";
        return false;
    }
    error.clear();
    return true;
}

struct CacheHistory final : plugins::HistoryChange {
    struct Binding {
        const void* object;
        EntryHandle before, after;
    };
    std::vector<Binding> bindings;
    std::function<bool()> currentTargets;
    uint64_t bytes = 0;

    struct Candidate final : plugins::PreparedHistoryChange {
        const CacheHistory& change;
        uint64_t revision = 0;
        StoreMap entries;
        explicit Candidate(const CacheHistory& value) : change(value) {}
        bool IsCurrent() const noexcept override {
            auto& store = GetStore();
            std::lock_guard<std::mutex> lock(store.mutex);
            return store.revision == revision && change.currentTargets();
        }
        void Publish() noexcept override {
            auto& store = GetStore();
            std::lock_guard<std::mutex> lock(store.mutex);
            store.ReplaceLiveEntries(entries);
            ++store.revision;
        }
    };

    MmsResult Prepare(bool forward, std::unique_ptr<plugins::PreparedHistoryChange>& out) override {
        if (!currentTargets()) return MMS_E_STALE;
        auto& store = GetStore();
        std::lock_guard<std::mutex> lock(store.mutex);
        for (const auto& binding : bindings) {
            const auto found = store.objects.find(binding.object);
            const auto expected = forward ? binding.before : binding.after;
            if (found == store.objects.end() ? bool(expected) : found->second != expected) return MMS_E_STALE;
        }
        auto candidate = std::make_unique<Candidate>(*this);
        candidate->revision = store.revision;
        candidate->entries = store.objects;
        for (const auto& binding : bindings) {
            const auto& next = forward ? binding.after : binding.before;
            if (next) candidate->entries.insert_or_assign(binding.object, next);
            else candidate->entries.erase(binding.object);
        }
        out = std::move(candidate);
        return MMS_OK;
    }

    uint64_t RetainedBytes() const noexcept override { return bytes; }
    bool RequiresPhysicsReset() const noexcept override { return false; }
};
#endif

}  // namespace

// ---------------------------------------------------------------------------
// Public interface
// ---------------------------------------------------------------------------

bool Install(MMDApp& app, const std::filesystem::path& abc, std::string& error,
             const std::function<bool(std::string&)>& beforeCommit,
             std::uint32_t cutoffLayer) {
    error.clear();
    if (abc.empty()) {
        error = "The mesh cache source path is empty";
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(abc, ec)) {
        error = "The mesh cache source " + Quoted(abc) + " does not exist";
        return false;
    }

    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);

    std::shared_ptr<Archive> archive;
    if (!OpenPrivateArchive(abc, archive, error)) return false;

    std::map<ObjectKey, std::vector<Child>> groups;
    std::size_t ignored = 0;
    if (!EnumerateChildren(*archive, groups, ignored, error)) return false;
    if (groups.empty()) {
        error = "The archive " + Quoted(abc) +
                " contains no model_<slot>_material_... or accessory_<slot>_material_..."
                " mesh";
        return false;
    }

    // The archive has parsed completely; allocate the candidate entries.  The
    // private copy and these entries are released by RAII if anything below
    // fails, so the cache cannot be left half changed.
    std::map<const void*, EntryHandle> pending;
    for (auto& group : groups) {
        const void* object = LiveObject(app, group.first.kind, group.first.slot);
        if (!object) continue;
        auto entry = std::make_shared<ObjectEntry>();
        entry->key = group.first;
        entry->source = archive;
        entry->children = std::move(group.second);
        entry->cutoffLayer = cutoffLayer;
        // sourceGeneration stays 0 (unbound): each object binds its own
        // generation exactly once at its first replay through BindGeneration.
        pending[object] = std::move(entry);
    }
    if (pending.empty()) {
        error = "The archive " + Quoted(abc) +
                " names no model or accessory that is currently in the scene";
        return false;
    }

    // The complete next state: the entries in use now, with the candidates
    // substituted in.  This is the last step that can allocate or throw, and it
    // leaves the live map untouched.
    StoreMap candidate;
    try {
        candidate = store.objects;
        for (auto& item : pending) candidate[item.first] = std::move(item.second);
    } catch (const std::exception& e) {
        error = std::string("Cannot prepare the mesh cache commit: ") + e.what();
        return false;
    }

    // Last chance to veto, with the candidate fully built and the previous cache
    // still untouched.
    if (beforeCommit) {
        std::string reason;
        bool commit = false;
        try {
            commit = beforeCommit(reason);
        } catch (const std::exception& e) {
            error = std::string("The mesh cache install was rejected by the caller: ") +
                    e.what();
            return false;
        } catch (...) {
            error = "The mesh cache install was rejected by the caller";
            return false;
        }
        if (!commit) {
            error = reason.empty() ? std::string("The mesh cache install was cancelled")
                                   : std::move(reason);
            return false;
        }
    }

    // Commit: a pure pointer swap that cannot throw, and nothing after it can
    // fail the install.  The entries in use until now move into `candidate` and
    // are released when it leaves this scope; that release only deletes private
    // copies which nothing references any more.
    static_assert(
        noexcept(std::declval<StoreMap&>().swap(std::declval<StoreMap&>())),
        "the mesh cache commit must be a noexcept container swap");
    store.ReplaceLiveEntries(candidate);
    ++store.revision;
    return true;
}

#if !MMD_ORIGINAL_PROFILE
uint64_t Revision() {
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    return store.revision;
}

MmsResult PrepareProjectCache(MMDApp& app, const std::filesystem::path& file, uint64_t expectedRevision,
    const std::vector<ProjectCacheSlot>& slots, std::function<bool()> currentTargets,
    std::shared_ptr<plugins::HistoryChange>& out) {
    if (!currentTargets()) return MMS_E_STALE;
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    if (store.revision != expectedRevision) return MMS_E_STALE;
    std::shared_ptr<Archive> archive;
    std::string error;
    if (!OpenPrivateArchive(file, archive, error)) return MMS_E_FAILED;
    std::map<ObjectKey, std::vector<Child>> groups;
    std::size_t ignored = 0;
    if (!archive->rangeLimited || !EnumerateChildren(*archive, groups, ignored, error) || ignored ||
        groups.size() != slots.size()) return MMS_E_FAILED;
    auto change = std::make_shared<CacheHistory>();
    change->currentTargets = std::move(currentTargets);
    change->bindings.reserve(slots.size());
    for (const auto& slot : slots) {
        const auto kind = slot.accessory ? kKindAccessory : kKindModel;
        auto group = groups.find({kind, static_cast<int>(slot.slot)});
        const void* live = LiveObject(app, kind, slot.slot);
        if (group == groups.end() || !live) return MMS_E_STALE;
        if (archive->importedLocal != slot.accessory || group->second.empty() ||
            (!slot.accessory && group->second.size() != 1)) return MMS_E_FAILED;
        auto after = std::make_shared<ObjectEntry>();
        after->key = group->first;
        after->source = archive;
        after->children = std::move(group->second);
        const auto before = store.objects.find(live);
        const auto previous = before == store.objects.end() ? EntryHandle{} : before->second;
        after->overlay = slot.accessory;
        if (after->overlay) after->fallback = BaseBinding(previous);
        change->bindings.push_back({live, previous, std::move(after)});
    }
    plugins::resource_budget::Collector charge;
    charge.Array(change.get(), 1);
    charge.Vector(change->bindings);
    for (const auto& binding : change->bindings) for (const auto* entry : {binding.before.get(), binding.after.get()}) {
        if (auto status = MeasureBinding(entry, charge, true)) return status;
    }
    change->bytes = charge.Result().totalBytes;
    archive->reader.reset();
    out = std::move(change);
    return MMS_OK;
}

void MeasureResources(const void* object, plugins::resource_budget::Collector& out) {
    auto& store = GetStore(); std::lock_guard<std::mutex> lock(store.mutex);
    const auto live = std::as_const(store.objects).find(object);
    const auto& entries = live != store.objects.end() ? store.objects : store.parkedObjects;
    const auto found = live != store.objects.end() ? live : entries.find(object);
    if (found == entries.end() || !found->second) return;
    out.Add(&*found, 1, sizeof(*found) + 4 * sizeof(void*));
    MeasureBinding(found->second.get(), out, false);
}

bool StageImportedAccessory(const void* object, int slot, int lastFrame,
                            LiveSampler sampler, std::string& error) {
    auto entry = MakeLiveEntry(slot, lastFrame, std::move(sampler));
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    return ParkImport(store, object, std::move(entry), error);
}

bool StageImportedAccessory(const void* object, int slot,
                            const std::filesystem::path& path, std::string& error) {
    if (!object || slot < 0 || slot >= kAccessorySlotCount) {
        error = "Invalid Alembic accessory binding";
        return false;
    }
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    std::shared_ptr<Archive> archive;
    if (!OpenPrivateArchive(path, archive, error)) return false;
    std::map<ObjectKey, std::vector<Child>> groups;
    std::size_t ignored = 0;
    if (!EnumerateChildren(*archive, groups, ignored, error)) return false;
    const ObjectKey key{kKindAccessory, slot};
    const auto group = groups.find(key);
    if (!archive->importedLocal || group == groups.end()) {
        error = "The Alembic cache has no geometry for this accessory";
        return false;
    }
    archive->reader.reset();
    auto entry = std::make_shared<ObjectEntry>();
    entry->key = key;
    entry->source = std::move(archive);
    entry->children = std::move(group->second);
    return ParkImport(store, object, std::move(entry), error);
}
#endif
bool InstallLive(MMDApp& app, int accessorySlot, int lastFrame,
                 LiveSampler sampler, std::string& error) {
    try {
        auto entry = MakeLiveEntry(accessorySlot, lastFrame, std::move(sampler));
        const auto* object = app.AccessorySlot(accessorySlot);
        if (!object) throw std::runtime_error("No accessory for the live FBX binding");
        auto& store = GetStore();
        std::lock_guard<std::mutex> lock(store.mutex);
        const auto found = store.objects.find(object);
        const auto prior = found == store.objects.end() ? nullptr : found->second->source;
        if (found != store.objects.end() && found->second->overlay && !found->second->fallback) {
            auto overlay = std::make_shared<ObjectEntry>(*found->second);
            overlay->fallback = std::move(entry);
            found->second = std::move(overlay);
        } else {
            store.objects.insert_or_assign(object, std::move(entry));
        }
        store.RetireUnusedReader(prior);
        ++store.revision;
        error.clear();
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

bool Has(const void* object) {
    if (!object) return false;
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    const auto found = store.objects.find(object);
    return found != store.objects.end() && found->second != nullptr;
}

bool HasBasePlayback(const void* object) {
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    const auto found = store.objects.find(object);
    return found != store.objects.end() && bool(BaseBinding(found->second));
}

std::shared_ptr<const std::vector<std::wstring>> ImportedMaterialNames(const void* object) {
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    const auto found = store.objects.find(object);
    if (found == store.objects.end()) return {};
    const auto base = BaseBinding(found->second);
    if (!base || !base->source) return {};
    const auto& names = base->source->materialNames;
    const auto group = names.find(base->key);
    return group == names.end() ? nullptr : group->second;
}

void SetObjectPresent(const void* object, bool present) noexcept {
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    auto& from = present ? store.parkedObjects : store.objects;
    auto& to = present ? store.objects : store.parkedObjects;
    const auto found = from.find(object);
    if (found == from.end()) return;
    const auto inserted = to.insert(from.extract(found));
    if (!present) {
        const auto& entry = inserted.position->second;
        store.RetireUnusedReader(entry->source);
        if (entry->fallback) store.RetireUnusedReader(entry->fallback->source);
    }
    ++store.revision;
}

static bool ReadEntryInfo(const void* object, const double* seconds, EntryInfo& out) {
    out = EntryInfo{};
    if (!object) return false;
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    const auto found = store.objects.find(object);
    if (found == store.objects.end() || !found->second) return false;
    const auto* entry = seconds ? PlaybackAt(*found->second, *seconds) : found->second.get();
    if (!entry) return false;
    out.cutoffLayer = entry->cutoffLayer;
    out.sourceGeneration = entry->sourceGeneration;
    out.liveSource = bool(entry->liveSampler);
    out.importedLocal = out.liveSource || entry->source->importedLocal;
    out.includesLegacyGeometry = std::any_of(entry->children.begin(), entry->children.end(),
        [](const Child& child){return child.includesLegacyGeometry;});
    return true;
}

bool Info(const void* object, EntryInfo& out) { return ReadEntryInfo(object, nullptr, out); }
bool InfoAt(const void* object, double seconds, EntryInfo& out) { return ReadEntryInfo(object, &seconds, out); }

bool BindGeneration(const void* object, std::uint64_t generation) {
    if (!object || generation == 0) return false;
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    const auto found = store.objects.find(object);
    if (found == store.objects.end() || !found->second) return false;
    auto& entry = *const_cast<ObjectEntry*>(found->second.get());
    // Binding happens exactly once per entry: a cache loaded from a project
    // binds the object it first plays back on, and a later object replacement
    // makes the entry stale instead of silently rebinding every frame.
    if (entry.sourceGeneration == 0) { entry.sourceGeneration = generation; return true; }
    return entry.sourceGeneration == generation;
}

bool RangeLimited(const void* object) {
    auto& store=GetStore();std::lock_guard<std::mutex> lock(store.mutex);
    const auto found=store.objects.find(object);
    return found!=store.objects.end()&&found->second&&found->second->source&&found->second->source->rangeLimited;
}
int LastPlaybackFrame() {
    auto& store=GetStore();std::lock_guard<std::mutex> lock(store.mutex);
    int last=0;
    for(const auto& item:store.objects) if (item.second) for (const auto* entry : {item.second.get(), item.second->fallback.get()}) {
        if(!entry)continue;
        if (entry->liveSampler) {
            last = (std::max)(last, static_cast<int>(std::ceil(entry->liveLastFrame * entry->timeScale)));
            continue;
        }
        const auto& source=*entry->source;
        if (!source.rangeLimited) {
            if (source.importedLocal && entry->key.kind == kKindAccessory) {
                const auto end = std::ceil(ImportedAccessoryEndFrame(*entry) * entry->timeScale - 1e-9);
                last = (std::max)(last, static_cast<int>((std::min)(end, kMaxTimelineFrames)));
            }
            continue;
        }
        const int first=ScaledBoundaryFrame(source.firstSeconds,entry->timeScale);
        const int end=ScaledBoundaryFrame(source.endSeconds,entry->timeScale);
        if(first<end)last=(std::max)(last,end-1);
    }
    return last;
}
bool ActiveAt(const void* object,double seconds) {
    auto& store=GetStore();std::lock_guard<std::mutex> lock(store.mutex);
    const auto found=store.objects.find(object);
    return found!=store.objects.end() && found->second && PlaybackAt(*found->second,seconds);
}

bool SupportsNativeMeshReplay() {
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    return std::all_of(store.objects.begin(), store.objects.end(), [](const auto& item) {
        return item.second && SupportsNativeBinding(*item.second);
    });
}

bool DescribeNativeMeshPlayback(const void* object, double seconds,
    std::uint64_t& revision, std::vector<std::uint64_t>& samples, bool* local) {
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    const auto found = store.objects.find(object);
    if (found == store.objects.end() || !found->second) return false;
    const auto* active = PlaybackAt(*found->second, seconds);
    if (!active || !SupportsNativeReplay(*active)) return false;
    const auto& entry = *active;
    revision = store.revision;
    if (found->second->overlay) samples.push_back(active == found->second.get() ? 1 : 0);
    if (local) *local = entry.liveSampler || entry.source->importedLocal;
    if (entry.liveSampler) {
        const auto time = std::clamp(seconds / entry.timeScale, 0., entry.liveLastFrame / kBakeFrameRate);
        std::uint64_t bits;
        static_assert(sizeof(bits) == sizeof(time));
        std::memcpy(&bits, &time, sizeof(bits));
        samples.push_back(bits);
        return true;
    }
    const double sourceSeconds = ArchiveSampleTime(entry, seconds);
    for (const auto& child : entry.children)
        samples.push_back(SampleIndex(child.times, sourceSeconds));
    return true;
}

static bool SampleEntry(const ObjectEntry& entry, double seconds, std::vector<Mesh>& meshes,
    std::string& error, std::uint64_t* budget = nullptr) {
    if (entry.liveSampler) return entry.liveSampler->Sample(seconds / entry.timeScale, meshes, error);
    if (!EnsureReader(*entry.source, error)) return false;
    const double sourceSeconds = ArchiveSampleTime(entry, seconds);
    std::vector<Mesh> group;
    group.reserve(entry.children.size());
    for (const auto& child : entry.children) {
        Mesh mesh;
        if (!ReadMesh(*entry.source->reader, child,
                      SampleIndex(child.times, sourceSeconds), mesh, error, budget))
            return false;
        group.push_back(std::move(mesh));
    }
    if (group.empty()) {
        error = "The baked mesh cache entry for this object is empty";
        return false;
    }
    meshes = std::move(group);
    return true;
}

bool Sample(const void* object, double seconds, std::vector<Mesh>& meshes, std::string& error) {
    meshes.clear();
    error.clear();
    if (!object) {
        error = "No object was given for the mesh cache lookup";
        return false;
    }
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    const auto found = store.objects.find(object);
    if (found == store.objects.end() || !found->second) {
        error = "This object has no baked mesh cache";
        return false;
    }
    const auto* active = PlaybackAt(*found->second, seconds);
    return SampleEntry(active ? *active : *found->second, seconds, meshes, error);
}

#if !MMD_ORIGINAL_PROFILE
MmsResult FreezeAccessoryPlayback(const void* object, std::uint64_t limit, std::uint64_t& bytes,
    std::uint64_t& revision, FrozenPlayback& out) {
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    revision = store.revision;
    const auto found = store.objects.find(object);
    if (found == store.objects.end()) return MMS_OK;
    const auto binding = found->second;
    if (!binding || binding->key.kind != kKindAccessory || !SupportsNativeBinding(*binding)) return MMS_E_UNSUPPORTED;
    plugins::resource_budget::Collector charge;
    if (auto status = MeasureBinding(binding.get(), charge, true)) return status;
    const auto measured = plugins::resource_budget::Collector::Sum(charge.Result().totalBytes, 256);
    if (measured > limit) return MMS_E_MEMORY;
    out = [binding](double seconds, uint64_t budget, bool& local, std::vector<Mesh>& meshes) -> MmsResult {
        auto& store = GetStore();
        std::lock_guard<std::mutex> lock(store.mutex);
        const auto* active = PlaybackAt(*binding, seconds);
        if (!active) return MMS_E_NOT_FOUND;
        local = active->liveSampler || active->source->importedLocal;
        std::string error;
        return SampleEntry(*active, seconds, meshes, error, &budget) ? MMS_OK : MMS_E_FAILED;
    };
    bytes = measured;
    return MMS_OK;
}
#endif

void Forget(const void* object) {
    if (!object) return;
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    const auto found = store.objects.find(object);
    if (found != store.objects.end()) {
        const auto binding = found->second;
        store.objects.erase(found);
        store.RetireUnusedReader(binding->source);
        if (binding->fallback) store.RetireUnusedReader(binding->fallback->source);
        ++store.revision;
    }
    store.parkedObjects.erase(object);
}

void ClearBake(const void* object) {
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    const auto found = store.objects.find(object);
    if (found == store.objects.end() || found->second->liveSampler) return;
    const auto archive = found->second->source;
    const auto base = found->second->fallback;
    if (base) found->second = base;
    else store.objects.erase(found);
    store.RetireUnusedReader(archive);
    ++store.revision;
}

void Clear() {
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    // Dropping the entries releases the archives, and each archive removes the
    // one file it copied into this process's own directory.
    if (!store.objects.empty()) ++store.revision;
    store.ClearEntries();
    if (store.sessionDirectory.empty()) return;
    std::error_code ignored;
    // Deliberately not remove_all: this only ever deletes the private directory
    // of this process, and only while it is empty.  The shared root above it is
    // never touched, and a file this module did not create - whether it sits in
    // the shared root or was planted inside our own directory - makes the
    // removal fail harmlessly and is left exactly where it is.
    if (std::filesystem::remove(store.sessionDirectory, ignored)) {
        store.sessionDirectory.clear();
        return;
    }
    std::error_code existsError;
    if (!std::filesystem::is_directory(store.sessionDirectory, existsError))
        store.sessionDirectory.clear();
}

bool Empty() {
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    return store.objects.empty();
}

SaveSnapshot CaptureSave(MMDApp& app) {
    std::lock_guard<std::mutex> lock(GetStore().mutex);

    // Resolve through the live slots: an object that has been unloaded since it
    // was baked is not recorded, and the slot number always matches the scene.
    struct Live {
        ObjectKey key;
        std::shared_ptr<Archive> source;
        double timeScale = 1;
        std::uint32_t cutoffLayer = kNoCutoffLayer;
    };
    std::vector<Live> live;
    std::vector<Live> overlays;
    std::vector<std::uint8_t> liveTiming;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        const void* object = app.ModelSlot(slot);
        if (!object) continue;
        const auto found = GetStore().objects.find(object);
        if (found == GetStore().objects.end() || !found->second) continue;
        live.push_back({found->second->key, found->second->source,
                        found->second->timeScale, found->second->cutoffLayer});
    }
    for (int slot = 0; slot < kAccessorySlotCount; ++slot) {
        const void* object = app.AccessorySlot(slot);
        if (!object) continue;
        const auto found = GetStore().objects.find(object);
        if (found == GetStore().objects.end() || !found->second) continue;
        if (found->second->overlay)
            overlays.push_back({found->second->key, found->second->source, found->second->timeScale});
        const auto base = BaseBinding(found->second);
        if (!base) continue;
        if (base->liveSampler) {
            if (base->timeScale != 1.0) {
                AppendU8(liveTiming, static_cast<std::uint8_t>(slot));
                AppendF64(liveTiming, base->timeScale);
            }
            continue;
        }
        live.push_back({base->key, base->source, base->timeScale, base->cutoffLayer});
    }

    return [live = std::move(live), overlays = std::move(overlays), liveTiming = std::move(liveTiming)](const std::filesystem::path& pmm,
            pmm_extension::Document& document, std::string& error) {
    error.clear();
    if (pmm.empty()) {
        error = "The project path is required to publish the mesh cache";
        return false;
    }
    const auto directory = std::filesystem::absolute(pmm).parent_path();
    const auto stem = pmm.stem();
    if (directory.empty() || stem.empty()) {
        error = "The project path " + Quoted(pmm) +
                " has no directory or file name to publish the mesh cache next to";
        return false;
    }

    std::map<const Archive*, std::string> published;
    std::vector<DiskEntry> overlayRecords;
    overlayRecords.reserve(overlays.size());
    for (const auto& item : overlays) {
        auto found = published.find(item.source.get());
        if (found == published.end()) {
            std::string relative;
            if (!PublishSidecar(directory, stem, *item.source, relative, error)) return false;
            found = published.emplace(item.source.get(), std::move(relative)).first;
        }
        overlayRecords.push_back({item.key, found->second, item.timeScale, kNoCutoffLayer});
    }
    const auto saveSupplement = [&] {
        if (liveTiming.empty()) pmm_extension::Erase(document, kLiveTimingKey);
        else pmm_extension::Set(document, kLiveTimingKey, liveTiming);
        if (overlayRecords.empty()) pmm_extension::Erase(document, kAccessoryOverlayKey);
        else pmm_extension::Set(document, kAccessoryOverlayKey, EncodeRecord(overlayRecords, kRecordVersionV2));
    };
    if (live.empty()) {
        saveSupplement();
        // A stale record would otherwise point at sidecars of a cache the user
        // has already replaced or cleared. All known versions go, so a project
        // never keeps a record of a cache that is no longer there.
        pmm_extension::Erase(document, kRecordKey);
        pmm_extension::Erase(document, kRecordKeyV2);
        pmm_extension::Erase(document, kRecordKeyV3);
        return true;
    }

    std::vector<DiskEntry> entries;
    entries.reserve(live.size());
    bool retimed = false;
    bool layered = false;
    for (const auto& item : live) {
        // One object cannot legitimately occupy two slots, but never emit a
        // record that Load would reject as a duplicate slot.
        bool duplicate = false;
        for (const auto& seen : entries)
            duplicate = duplicate || seen.key == item.key;
        if (duplicate) continue;
        const Archive* source = item.source.get();
        auto found = published.find(source);
        if (found == published.end()) {
            std::string relative;
            if (!PublishSidecar(directory, stem, *source, relative, error))
                return false;
            found = published.emplace(source, std::move(relative)).first;
        }
        DiskEntry entry;
        entry.key = item.key;
        entry.relativePath = found->second;
        entry.timeScale = item.timeScale;
        entry.cutoffLayer = item.cutoffLayer;
        retimed = retimed || entry.timeScale != 1.0;
        layered = layered || entry.cutoffLayer != kNoCutoffLayer;
        entries.push_back(std::move(entry));
    }

    // The document is only touched after every sidecar is in place.  Exactly one
    // of the known versions stays behind: a layered cache needs the version that
    // carries its cutoff layers, a retimed one the version that carries its time
    // scales, and neither may leave a stale record of another version that Load
    // would prefer.
    saveSupplement();
    if (layered) {
        pmm_extension::Set(document, kRecordKeyV3,
                           EncodeRecord(entries, kRecordVersionV3));
        pmm_extension::Erase(document, kRecordKey);
        pmm_extension::Erase(document, kRecordKeyV2);
    } else if (retimed) {
        pmm_extension::Set(document, kRecordKeyV2,
                           EncodeRecord(entries, kRecordVersionV2));
        pmm_extension::Erase(document, kRecordKey);
        pmm_extension::Erase(document, kRecordKeyV3);
    } else {
        pmm_extension::Set(document, kRecordKey,
                           EncodeRecord(entries, kRecordVersion));
        pmm_extension::Erase(document, kRecordKeyV2);
        pmm_extension::Erase(document, kRecordKeyV3);
    }
    return true;
    };
}

bool Save(MMDApp& app, const std::filesystem::path& pmm,
          pmm_extension::Document& document, std::string& error) {
    return CaptureSave(app)(pmm, document, error);
}

bool Load(MMDApp& app, const std::filesystem::path& pmm,
          const pmm_extension::Document& document, std::string& error,
          const std::vector<int>& adaptedModelSlots) {
    error.clear();
    // The newest record wins while several are present: a version 3 record
    // carries both the cutoff layers and the time scales, a version 2 one the
    // time scales that a version 1 record left over from an earlier save would
    // otherwise hide.
    const auto* layeredRecord = pmm_extension::Find(document, kRecordKeyV3);
    const auto* retimedRecord = pmm_extension::Find(document, kRecordKeyV2);
    const auto* legacyRecord = pmm_extension::Find(document, kRecordKey);
    const auto* overlayRecord = pmm_extension::Find(document, kAccessoryOverlayKey);
    if (!layeredRecord && !retimedRecord && !legacyRecord && !overlayRecord) return true;
    if (pmm.empty()) {
        error = "The project path is required to resolve the mesh cache sidecars";
        return false;
    }
    const auto directory = std::filesystem::absolute(pmm).parent_path();
    if (directory.empty()) {
        error = "The project path " + Quoted(pmm) +
                " has no directory to resolve the mesh cache sidecars against";
        return false;
    }

    // Each key promises its own internal version, and a mismatch is a malformed
    // record rather than a reason to fall back to the other key.
    std::vector<DiskEntry> entries;
    if (layeredRecord) {
        if (!ParseRecord(layeredRecord->value, kRecordVersionV3, entries, error))
            return false;
    } else if (retimedRecord) {
        if (!ParseRecord(retimedRecord->value, kRecordVersionV2, entries, error))
            return false;
    } else if (legacyRecord && !ParseRecord(legacyRecord->value, kRecordVersion, entries, error)) {
        return false;
    }
    const auto baseCount = entries.size();
    if (overlayRecord) {
        std::vector<DiskEntry> overlays;
        if (!ParseRecord(overlayRecord->value, kRecordVersionV2, overlays, error)) return false;
        for (auto& overlay : overlays) {
            if (overlay.key.kind != kKindAccessory) {
                error = "A project accessory overlay must refer to an accessory slot";
                return false;
            }
            entries.push_back(std::move(overlay));
        }
    }
    if (entries.empty() && adaptedModelSlots.empty()) return true;

    const auto adapted = [&](const ObjectKey& key) {
        return key.kind == kKindModel &&
            std::find(adaptedModelSlots.begin(), adaptedModelSlots.end(), key.slot) != adaptedModelSlots.end();
    };

    std::lock_guard<std::mutex> lock(GetStore().mutex);

    // Open each sidecar once, then take from it only the objects this record
    // names, so a sidecar shared with an earlier bake cannot add extra objects.
    struct Sidecar {
        std::shared_ptr<Archive> archive;
        std::map<ObjectKey, std::vector<Child>> groups;
    };
    std::map<std::string, Sidecar> opened;
    std::map<const void*, EntryHandle> pending;
    std::size_t eligible = 0;
    for (std::size_t row = 0; row < entries.size(); ++row) {
        const auto& entry = entries[row];
        // Adaptation was established by the standard PMM model reconciliation.
        // A sidecar may contain several objects: skip this binding, not its file.
        if (adapted(entry.key)) continue;
        ++eligible;
        auto found = opened.find(entry.relativePath);
        if (found == opened.end()) {
            Sidecar fresh;
            const auto file = directory / std::filesystem::u8path(entry.relativePath);
            // A sidecar is persistent state of the project, not a private copy:
            // it has no owner directory and is never removed by this module.
            if (!OpenArchive(file, false, std::filesystem::path(), fresh.archive,
                             error))
                return false;
            std::size_t ignored = 0;
            if (!EnumerateChildren(*fresh.archive, fresh.groups, ignored, error))
                return false;
            found = opened.emplace(entry.relativePath, std::move(fresh)).first;
        }
        const auto group = found->second.groups.find(entry.key);
        if (group == found->second.groups.end()) {
            error = "The mesh cache sidecar '" + entry.relativePath +
                    "' does not contain the object slot the project records";
            return false;
        }
        const void* object = LiveObject(app, entry.key.kind, entry.key.slot);
        if (!object) continue;  // that object is not in the scene right now
        auto installed = std::make_shared<ObjectEntry>();
        installed->key = entry.key;
        installed->source = found->second.archive;
        installed->children = group->second;
        installed->timeScale = entry.timeScale;
        installed->cutoffLayer = entry.cutoffLayer;
        if (row >= baseCount) {
            installed->overlay = true;
            if (!installed->source->rangeLimited || !installed->source->importedLocal ||
                !SupportsNativeReplay(*installed)) {
                error = "Invalid local accessory overlay archive";
                return false;
            }
            const auto earlier = pending.find(object);
            const auto live = GetStore().objects.find(object);
            if (earlier != pending.end()) installed->fallback = earlier->second;
            else if (live != GetStore().objects.end()) installed->fallback = BaseBinding(live->second);
        }
        pending[object] = std::move(installed);
    }
    if (pending.empty() && eligible != 0) {
        error = "The project records a mesh cache, but none of its objects is "
                "currently in the scene";
        return false;
    }

    // Commit through a fresh map and a swap, exactly like Install, so a failed
    // allocation cannot leave the project cache half applied.
    StoreMap candidate;
    try {
        candidate = GetStore().objects;
        bool changed = !pending.empty();
        for (const int slot : adaptedModelSlots) {
            if (const void* object = LiveObject(app, kKindModel, slot))
                changed = candidate.erase(object) != 0 || changed;
        }
        for (auto& item : pending) candidate[item.first] = std::move(item.second);
        if (!changed) return true;
    } catch (const std::exception& e) {
        error = std::string("Cannot prepare the mesh cache load: ") + e.what();
        return false;
    }
    GetStore().ReplaceLiveEntries(candidate);
    ++GetStore().revision;
    return true;
}

// ---------------------------------------------------------------------------
// Retime
// ---------------------------------------------------------------------------

bool RestoreLiveTiming(MMDApp& app, const pmm_extension::Document& document,
                       std::string& error) {
    const auto* timing = pmm_extension::Find(document, kLiveTimingKey);
    if (!timing) return true;
    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    try {
        StoreMap candidate = store.objects;
        bool slots[kAccessorySlotCount]{};
        std::size_t cursor = 0;
        while (cursor < timing->value.size()) {
            std::uint8_t slot;
            double scale;
            if (!TakeU8(timing->value, cursor, slot) || slot >= kAccessorySlotCount || slots[slot] ||
                !TakeF64(timing->value, cursor, scale) || !ValidTimeScale(scale))
                throw std::runtime_error("Invalid saved FBX timing");
            slots[slot] = true;
            auto entry = candidate.find(app.AccessorySlot(slot));
            if (entry == candidate.end()) continue;
            const auto base = BaseBinding(entry->second);
            if (!base || !base->liveSampler) continue;
            auto updated = std::make_shared<ObjectEntry>(*base);
            if (!ValidRetimedEntry(*updated, scale, error)) return false;
            updated->timeScale = scale;
            if (entry->second->overlay) {
                auto overlay = std::make_shared<ObjectEntry>(*entry->second);
                overlay->fallback = std::move(updated);
                entry->second = std::move(overlay);
            } else {
                entry->second = std::move(updated);
            }
        }
        store.objects.swap(candidate);
        ++store.revision;
        error.clear();
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

bool PrepareTimeScale(double ratio, TimeScalePlanPtr& plan, std::size_t& count,
                      std::string& error) {
    error.clear();
    count = 0;
    plan.reset();
    if (!ValidTimeScale(ratio)) {
        error = "The mesh cache retime ratio must be a finite positive number";
        return false;
    }

    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);

    // The whole next state is allocated here, while the live cache is untouched,
    // so the commit itself cannot fail on allocation.  The plan object is built
    // inside the same guard: this interface reports failure through its return
    // value and `error`, so an allocation that fails must not escape as an
    // exception.
    StoreMap retimed;
    TimeScalePlanPtr fresh;
    try {
        for (const auto& item : store.objects) {
            if (!item.second) continue;
            const ObjectEntry& entry = *item.second;
            const double timeScale = entry.timeScale * ratio;
            std::string why;
            if (!ValidRetimedEntry(entry, timeScale, why)) {
                error = "The mesh cache cannot be retimed by " +
                        std::to_string(ratio) + ": " + why;
                return false;
            }
            auto copy = std::make_shared<ObjectEntry>(entry);
            copy->timeScale = timeScale;
            copy->cutoffLayer = entry.cutoffLayer;
            copy->sourceGeneration = entry.sourceGeneration;
            if (entry.fallback) {
                const auto scale = entry.fallback->timeScale * ratio;
                if (!ValidRetimedEntry(*entry.fallback, scale, error)) return false;
                auto base = std::make_shared<ObjectEntry>(*entry.fallback);
                base->timeScale = scale;
                copy->fallback = std::move(base);
            }
            retimed[item.first] = std::move(copy);
        }
        fresh = std::make_shared<TimeScalePlan>();
        fresh->revision = store.revision;
        fresh->objects = std::move(retimed);
    } catch (const std::exception& e) {
        error = std::string("Cannot prepare the mesh cache retime: ") + e.what();
        return false;
    }

    count = fresh->objects.size();
    plan = std::move(fresh);
    return true;
}

bool CommitTimeScale(const TimeScalePlanPtr& plan, std::string& error,
                     const std::function<bool(std::string&)>& beforeCommit) {
    error.clear();
    if (!plan) {
        error = "The mesh cache retime plan is empty";
        return false;
    }

    auto& store = GetStore();
    std::lock_guard<std::mutex> lock(store.mutex);

    if (plan->consumed) {
        error = "The mesh cache retime plan was already applied";
        return false;
    }
    if (plan->revision != store.revision) {
        error = "The mesh cache changed after this retime was prepared";
        return false;
    }

    // The complete next state, copied from the plan before anything can still
    // fail.  Copying the map only copies handles: the entries, and the archives
    // behind them, are shared with the plan and are not opened again.
    StoreMap candidate;
    try {
        candidate = plan->objects;
    } catch (const std::exception& e) {
        error = std::string("Cannot prepare the mesh cache retime commit: ") +
                e.what();
        return false;
    }

    // Same last chance to veto as in Install.  The callback also runs for a plan
    // whose cache is empty: the caller uses this commit as the transaction that
    // wraps its own work, and that transaction has to happen even when no
    // geometry is cached at all.
    if (beforeCommit) {
        std::string reason;
        bool commit = false;
        try {
            commit = beforeCommit(reason);
        } catch (const std::exception& e) {
            error = std::string("The mesh cache retime was rejected by the caller: ") +
                    e.what();
            return false;
        } catch (...) {
            error = "The mesh cache retime was rejected by the caller";
            return false;
        }
        if (!commit) {
            error = reason.empty() ? std::string("The mesh cache retime was cancelled")
                                   : std::move(reason);
            return false;
        }
    }

    // Commit: a pure pointer swap that cannot throw.  The entries in use until
    // now move into `candidate` and are released when it leaves this scope.
    static_assert(
        noexcept(std::declval<StoreMap&>().swap(std::declval<StoreMap&>())),
        "the mesh cache retime commit must be a noexcept container swap");
    store.objects.swap(candidate);
    ++store.revision;
    plan->consumed = true;
    return true;
}

}  // namespace mesh_bake_cache
}  // namespace mikumikustudio
