#define NOMINMAX
#include "mikumikustudio/legacy_bake_vmd.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>

using namespace mikumikustudio;
namespace {
void Check(bool condition, const char* label) {
    if (!condition) throw std::runtime_error(label);
}
std::vector<unsigned char> Read(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
std::uint32_t Word(const std::vector<unsigned char>& bytes, std::size_t at) {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i) v |= std::uint32_t(bytes.at(at + i)) << (8 * i);
    return v;
}
void Run() {
    namespace vmd = legacy_bake_vmd;
    const auto path = std::filesystem::current_path() /
        (L"mms-baked-motion-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(GetTickCount64()) + L".vmd");
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove(path, ignored); }
    } cleanup{path};
    recording_output_path::Selection destination;
    Check(recording_output_path::ReadSelection(path.c_str(), destination) == ERROR_SUCCESS &&
          !destination.existing, "new destination");

    auto model = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord, 2> bones{};
    std::array<mdl::DisplayKey, 3> displays{};
    std::array<std::uint8_t, 3> ikStates{1, 0, 1};
    mdl::IkChain chain{};
    mdl::MorphRecord morph{};
    std::strcpy(model->name, "Model");
    std::strcpy(bones[0].name, "Arm");
    std::strcpy(bones[1].name, "ArmIK");
    std::strcpy(morph.name, "Blink");
    model->boneCount = 2;
    model->boneTable = bones.data();
    model->morphCount = 1;
    model->morphs = &morph;
    model->ikChainCount = 1;
    model->ikChains = &chain;
    chain.boneIndex = 1;
    model->displayKeys = displays.data();
    for (unsigned i = 0; i < 3; ++i) {
        displays[i].previous = i ? i - 1 : 0;
        displays[i].next = i < 2 ? i + 1 : 0;
        displays[i].frame = i * 5;
        displays[i].visible = i == 2;
        displays[i].ikStates = &ikStates[i];
    }
    std::vector<vmd::BoneTrack> source{{0, std::vector<mdl::BoneKey>(2)}};
    auto& keys = source[0].keys;
    for (unsigned i = 0; i < 2; ++i) {
        keys[i].frame = 7 + i * 6;
        keys[i].position[1] = float(4 + i);
        keys[i].rotation[3] = 1;
        keys[i].physicsDisabled = static_cast<std::uint8_t>(i);
        for (unsigned j = 0; j < 16; ++j) keys[i].interpolation[j] = static_cast<std::uint8_t>(j * 7);
    }
    mdl::MorphKey mk{};
    mk.frame = 7;
    mk.value = .25f;
    const std::vector<vmd::MorphTrack> weights{{0, {mk}}};
    std::wstring error;
    if (!vmd::Save(destination, *model, source, 7, 13, error, 1, weights)) {
        std::fprintf(stderr, "%ls (Win32 %lu)\n", error.c_str(), GetLastError());
        throw std::runtime_error("publish new clip");
    }
    const auto bytes = Read(path);
    Check(bytes.size() == 50 + 6*4 + 2*111 + 23 + 2*30, "six standard sections and no extension");
    Check(!std::memcmp(bytes.data(), "Vocaloid Motion Data 0002", 25) &&
          !std::memcmp(bytes.data()+30, "Model", 5) && Word(bytes, 50) == 2, "VMD 0002 prefix");
    std::size_t at = 54;
    for (unsigned i = 0; i < 2; ++i, at += 111) {
        Check(!std::memcmp(bytes.data()+at, "Arm", 3) && Word(bytes, at+15) == 6*i, "absolute range rebased");
        Check(!std::memcmp(bytes.data()+at+19, keys[i].position, 12) &&
              !std::memcmp(bytes.data()+at+31, keys[i].rotation, 16), "bone transform");
        for (unsigned lane = 0; lane < 4; ++lane) for (unsigned row = 0; row < 4; ++row)
            Check(bytes.at(at+47+lane*16+row*4) == keys[i].interpolation[row*4+lane], "native speed controls");
        Check(((bytes.at(at+49) | (unsigned(bytes.at(at+50))<<8)) == 3939) == bool(i), "physics key marker");
    }
    Check(Word(bytes, at) == 1 && !std::memcmp(bytes.data()+at+4, "Blink", 5) &&
          Word(bytes, at+19) == 0 && !std::memcmp(bytes.data()+at+23, &mk.value, 4), "standard morph");
    at += 27;
    Check(!Word(bytes, at) && !Word(bytes, at+4) && !Word(bytes, at+8) && Word(bytes, at+12) == 2, "display section start");
    at += 16;
    for (unsigned i = 0; i < 2; ++i, at += 30) {
        Check(Word(bytes, at) == 3*i && bytes.at(at+4) == i && Word(bytes, at+5) == 1 &&
              !std::memcmp(bytes.data()+at+9, "ArmIK", 5) && bytes.at(at+29) == i,
              "cropped display and IK switches preserve boundary state");
    }
    Check(!vmd::Save(destination, *model, source, 7, 13, error) && Read(path) == bytes,
          "stale absent destination preserves existing file");
    Check(recording_output_path::ReadSelection(path.c_str(), destination) == ERROR_SUCCESS &&
          destination.existing.has_value(), "capture replacement destination");
    bones[0].jpText = const_cast<wchar_t*>(L"ABCDEFGHIJKLMNOP");
    Check(!vmd::Save(destination, *model, source, 7, 13, error) && Read(path) == bytes,
          "reject 16-byte bone name before overwriting");
    bones[0].jpText = nullptr;
    std::strcpy(bones[1].name, "Arm");
    Check(!vmd::Save(destination, *model, source, 7, 13, error) && Read(path) == bytes, "reject ambiguous binding");
    std::strcpy(bones[1].name, "ArmIK");
    std::array<mdl::BoneReference, 3> parents{{{-1,0},{1,0},{-1,0}}};
    model->boneOrderCount = 1;
    for (unsigned i = 0; i < 3; ++i) displays[i].selectorStates = &parents[i];
    Check(!vmd::Save(destination, *model, source, 7, 13, error) && Read(path) == bytes, "reject active outside parent");
    parents[1].modelIndex = -1;
    Check(vmd::Save(destination, *model, {}, 7, 13, error, 2, weights) && Word(Read(path), 50) == 0,
          "publish a pure morph selection over the approved file");
}
}
int main() {
    try { Run(); std::puts("legacy VMD bake checks passed"); return 0; }
    catch (const std::exception& ex) { std::fprintf(stderr, "%s\n", ex.what()); return 1; }
}
