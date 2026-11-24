#define NOMINMAX
#include "mikumikustudio/legacy_bake_vmd.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/original_file_encoding.hpp"
#include "../media/staged_output_publication.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <set>

namespace mikumikustudio::legacy_bake_vmd {
namespace {
enum class Failure { Range, Key, Name, Display, Parent, File, Publish };
const wchar_t* Message(Failure failure, unsigned language) {
    static constexpr const wchar_t* messages[][3] = {
        {L"元の VMD に収まるフレーム範囲を指定してください。", L"The clip exceeds the original VMD frame range.", L"所选片段超过旧版 VMD 的帧号范围。"},
        {L"書き出すキーの順序、値、または対象が正しくありません。", L"Invalid key order, value or track for VMD export.", L"导出轨道、关键帧顺序或关键帧值无效。"},
        {L"元の VMD の名前欄に一意の CP932 名を書き込めません。", L"A name cannot be represented uniquely in the original CP932 VMD field.", L"名称无法唯一、完整地写入旧版 VMD 的 CP932 字段。"},
        {L"表示・IK キーを読み取れません。", L"Cannot read the model visibility or IK switches.", L"无法读取模型显示状态或 IK 开关。"},
        {L"範囲内に VMD に保存できない外部親があります。", L"The clip uses an outside parent that VMD cannot store.", L"所选片段使用了旧版 VMD 无法保存的外部亲骨骼。"},
        {L"VMD を完全に書き込めませんでした。", L"The complete VMD could not be written.", L"无法完整写入 VMD 文件。"},
        {L"保存先が変更されたか、VMD を配置できません。", L"The destination changed or the VMD could not be published.", L"保存目标已更改，或无法发布 VMD 文件。"}
    };
    return messages[static_cast<unsigned>(failure)][language < 3 ? language : 1];
}

using Name = std::array<char, 20>;

template<class Record>
std::vector<Name> TrackNames(const Record* records, unsigned count,
                             const std::vector<unsigned>& selected, unsigned width) {
    if (selected.empty()) return {};
    if (!records) throw Failure::Key;
    std::map<std::string, unsigned> occurrences;
    std::vector<std::string> names(count);
    for (unsigned i = 0; i < count; ++i) {
        const auto& rec = records[i];
        if (original_file_encoding::Name(rec.name, sizeof rec.name, rec.jpText, width, names[i]))
            ++occurrences[names[i]];
    }
    std::set<unsigned> used;
    std::vector<Name> result;
    result.reserve(selected.size());
    for (auto id : selected) {
        if (id >= count || !used.insert(id).second) throw Failure::Key;
        const auto& name = names[id];
        if (name.empty() || name.find_first_of("\r\n") != name.npos || occurrences[name] != 1)
            throw Failure::Name;
        result.emplace_back(Name{});
        std::memcpy(result.back().data(), name.data(), name.size());
    }
    return result;
}

template<class Track, class Check>
std::uint32_t Validate(const std::vector<Track>& tracks, unsigned first, unsigned last, Check check) {
    std::size_t total = 0;
    for (const auto& track : tracks) {
        if (track.keys.empty() || track.keys.size() > UINT32_MAX - total) throw Failure::Key;
        total += track.keys.size();
        if (track.keys.front().frame != first) throw Failure::Key;
        unsigned previous = first;
        for (const auto& key : track.keys) {
            if ((&key != &track.keys.front() && key.frame <= previous) || key.frame > last)
                throw Failure::Key;
            check(key);
            previous = key.frame;
        }
    }
    return static_cast<std::uint32_t>(total);
}

using DisplayRow = std::pair<unsigned, const mdl::DisplayKey*>;
std::vector<DisplayRow> DisplayRows(const mdl::ModelRecord& model, unsigned first, unsigned last) {
    const auto* keys = model.displayKeys;
    if (!keys) {
        if (model.ikChainCount || model.boneOrderCount) throw Failure::Display;
        return {};
    }
    const auto capacity = mdl::KeyPoolCapacity(keys);
    if (!capacity || keys[0].frame != 0) throw Failure::Display;
    std::vector<DisplayRow> rows{{0, &keys[0]}};
    for (unsigned slot = 0; keys[slot].next;) {
        const auto next = keys[slot].next;
        if (next >= capacity || keys[next].previous != slot || keys[next].frame <= keys[slot].frame)
            throw Failure::Display;
        if (keys[next].frame > last) break;
        if (keys[next].frame <= first) rows.front().second = &keys[next];
        else rows.emplace_back(keys[next].frame - first, &keys[next]);
        slot = next;
    }
    for (const auto& row : rows) {
        if ((model.ikChainCount && !row.second->ikStates) ||
            (model.boneOrderCount && !row.second->selectorStates)) throw Failure::Display;
        for (unsigned i = 0; i < model.boneOrderCount; ++i)
            if (row.second->selectorStates[i].modelIndex >= 0) throw Failure::Parent;
    }
    return rows;
}

class Output {
public:
    explicit Output(const std::wstring& destination) {
        static std::atomic<unsigned> sequence{0};
        for (unsigned i = 0; i < 64; ++i) {
            path = destination + L".bake-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                   std::to_wstring(sequence.fetch_add(1, std::memory_order_relaxed));
            file = CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                               nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) return;
            if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) break;
        }
        throw Failure::File;
    }
    ~Output() {
        if (!published) {
            FILE_DISPOSITION_INFO dispose{TRUE};
            SetFileInformationByHandle(file, FileDispositionInfo, &dispose, sizeof(dispose));
        }
        CloseHandle(file);
    }
    void Bytes(const void* data, std::size_t size) {
        // The largest single field is the 64-byte bone timing table.
        if (size > buffer.size() - used) Flush();
        std::memcpy(buffer.data() + used, data, size);
        used += size;
    }
    template<class T> void Number(T value) { Bytes(&value, sizeof value); }
    void Publish(const recording_output_path::Selection& selection, std::wstring& retained) {
        Flush();
        if (!FlushFileBuffers(file)) throw Failure::File;
        if (FAILED(staged_output::Publish(path, selection.path, selection.existing,
                                          path + L".previous", retained))) throw Failure::Publish;
        published = true;
    }
private:
    void Flush() {
        DWORD written = 0;
        if (!WriteFile(file, buffer.data(), static_cast<DWORD>(used), &written, nullptr) || written != used)
            throw Failure::File;
        used = 0;
    }
    HANDLE file = INVALID_HANDLE_VALUE;
    std::wstring path;
    std::array<unsigned char, 65536> buffer;
    std::size_t used = 0;
    bool published = false;
};

void WriteBone(Output& output, const Name& name, unsigned first, const mdl::BoneKey& key) {
    output.Bytes(name.data(), 15);
    output.Number(key.frame - first);
    output.Bytes(key.position, sizeof key.position);
    output.Bytes(key.rotation, sizeof key.rotation);
    // Each lane repeats the remaining columns of the 4x4 native controls;
    // original MMD reads the leading column from each 16-byte block.
    std::array<unsigned char, 64> controls{};
    for (unsigned lane = 0; lane < 4; ++lane)
        std::copy_n(key.interpolation + lane, 16 - lane, controls.begin() + lane * 16);
    if (key.physicsDisabled) {
        controls[2] = 0x63;
        controls[3] = 0x0f;
    } else if (controls[2] == 0x63 && controls[3] == 0x0f) {
        controls[2] = 0;
    }
    output.Bytes(controls.data(), controls.size());
}
}

bool Save(const recording_output_path::Selection& destination, const mdl::ModelRecord& model,
          const std::vector<BoneTrack>& bones, int first, int last, std::wstring& error,
          unsigned char language, const std::vector<MorphTrack>& morphs) {
    error.clear();
    std::wstring retained;
    try {
        if (first < 0 || last < first || last - first > frame_limits::legacyMaximum) throw Failure::Range;
        if (bones.empty() && morphs.empty()) throw Failure::Key;
        std::string modelBytes;
        if (!original_file_encoding::Name(model.name, sizeof model.name, model.pmxTextBuffers[0], 20, modelBytes))
            throw Failure::Name;
        Name modelName{};
        std::memcpy(modelName.data(), modelBytes.data(), modelBytes.size());
        std::vector<unsigned> boneIds, morphIds, ikIds;
        for (const auto& track : bones) boneIds.push_back(track.bone);
        for (const auto& track : morphs) morphIds.push_back(track.morph);
        if (model.ikChainCount && !model.ikChains) throw Failure::Display;
        for (unsigned i = 0; i < model.ikChainCount; ++i) ikIds.push_back(model.ikChains[i].boneIndex);
        const auto boneNames = TrackNames(model.boneTable, model.boneCount, boneIds, 15);
        const auto morphNames = TrackNames(model.morphs, model.morphCount, morphIds, 15);
        const auto ikNames = TrackNames(model.boneTable, model.boneCount, ikIds, 20);
        const auto displays = DisplayRows(model, first, last);
        const auto boneCount = Validate(bones, first, last, [](const mdl::BoneKey& k) {
            double norm = 0;
            for (float v : k.rotation) norm += double(v) * v;
            if (!(std::abs(norm - 1) < 1e-3)) throw Failure::Key;
            for (float v : k.position) if (!std::isfinite(v)) throw Failure::Key;
            for (auto v : k.interpolation) if (v > 127) throw Failure::Key;
        });
        const auto morphCount = Validate(morphs, first, last, [](const mdl::MorphKey& k) {
            if (!std::isfinite(k.value)) throw Failure::Key;
        });
        Output file(destination.path);
        const char signature[30] = "Vocaloid Motion Data 0002";
        file.Bytes(signature, sizeof signature);
        file.Bytes(modelName.data(), modelName.size());
        file.Number(boneCount);
        for (std::size_t i = 0; i < bones.size(); ++i)
            for (const auto& key : bones[i].keys) WriteBone(file, boneNames[i], first, key);
        file.Number(morphCount);
        for (std::size_t i = 0; i < morphs.size(); ++i) for (const auto& key : morphs[i].keys) {
            file.Bytes(morphNames[i].data(), 15);
            file.Number(key.frame - first);
            file.Number(key.value);
        }
        for (int i = 0; i < 3; ++i) file.Number(std::uint32_t(0)); // camera, light, self-shadow
        file.Number(static_cast<std::uint32_t>(displays.size()));
        for (const auto& row : displays) {
            file.Number(row.first);
            file.Number(static_cast<std::uint8_t>(row.second->visible != 0));
            file.Number(model.ikChainCount);
            for (unsigned i = 0; i < model.ikChainCount; ++i) {
                file.Bytes(ikNames[i].data(), 20);
                file.Number(static_cast<std::uint8_t>(row.second->ikStates[i] != 0));
            }
        }
        file.Publish(destination, retained);
        if (!retained.empty()) runtime_log::WritePath("Previous baked VMD retained at", retained.c_str());
        return true;
    } catch (Failure failure) {
        error = Message(failure, language);
    } catch (const std::exception&) {
        error = Message(Failure::File, language);
    }
    if (!retained.empty()) error += L"\n" + retained;
    return false;
}
}
