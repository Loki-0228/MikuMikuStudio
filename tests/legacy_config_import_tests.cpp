#include "../src/io/legacy_config_import.hpp"
#include "../sdk/mms/include/mms/format_provider.h"
#include <cstdio>
#include <stdexcept>
#include <string>

namespace cfg = mikumikustudio::legacy_config;

static_assert(cfg::kLossNone == MMS_FORMAT_LOSS_NONE, "loss none flag matches SDK");
static_assert(cfg::kLossPartial == MMS_FORMAT_LOSS_PARTIAL, "loss partial flag matches SDK");
static_assert(cfg::kLossUnsupportedFeature == MMS_FORMAT_LOSS_UNSUPPORTED_FEATURE, "loss unsupported flag matches SDK");

namespace {
unsigned checks = 0;
#define CHECK(expr) do { ++checks; if (!(expr)) { \
    throw std::runtime_error(std::string("CHECK failed at line ") + std::to_string(__LINE__) + ": " #expr); \
} } while (false)

void TestProbe() {
    auto emm = cfg::ProbePath("D:/scenes/test.EMM");
    CHECK(emm.format == cfg::ConfigFormat::Emm);
    CHECK(emm.supported && emm.confidence == 90 && emm.lossFlags == MMS_FORMAT_LOSS_PARTIAL);

    auto emd = cfg::ProbePath("C:\\fx\\sample.emd");
    CHECK(emd.format == cfg::ConfigFormat::Emd);
    CHECK(emd.supported && emd.confidence == 85 && emd.lossFlags == MMS_FORMAT_LOSS_PARTIAL);

    auto vmm = cfg::ProbePath("model.vmm");
    CHECK(vmm.format == cfg::ConfigFormat::Vmm);
    CHECK(vmm.supported && vmm.confidence == 85 && vmm.lossFlags == MMS_FORMAT_LOSS_PARTIAL);

    auto vem = cfg::ProbePath("effect.VEM");
    CHECK(vem.format == cfg::ConfigFormat::Vem);
    CHECK(vem.supported && vem.confidence == 80 && vem.lossFlags == MMS_FORMAT_LOSS_PARTIAL);

    auto unk = cfg::ProbePath("notes.txt");
    CHECK(unk.format == cfg::ConfigFormat::Unknown);
    CHECK(!unk.supported && unk.confidence == 0);
}

void TestEmmValidWithBomAndSubsets() {
    const std::string doc =
        "\xEF\xBB\xBF[Info]\r\n"
        "Version = 3\r\n"
        "[Object]\r\n"
        "Pmd0 = \"models/miku.pmx\"\r\n"
        "Acs1 = accessories/stage.x\r\n"
        "[Effect]\r\n"
        "Default = none\r\n"
        "Pmd0 = main.fx\r\n"
        "Pmd0[2] = hair.fx\r\n"
        "Pmd0[2].show = false\r\n"
        "Acs1.show = true\r\n"
        "[Effect@ShadowMap]\r\n"
        "Owner = Pmd0\r\n"
        "Default = shadow.fx\r\n"
        "Pmd0[2] = none\r\n";

    auto cand = cfg::PrepareFromBytes("scene.emm", doc);
    CHECK(cand.status == cfg::ImportStatus::Ok);
    CHECK(cand.format == cfg::ConfigFormat::Emm);
    CHECK(cand.crlf);
    CHECK(cand.preservedSource == doc);
    CHECK(cand.unknownSections.empty());
    CHECK(cand.diagnostics.empty());
    CHECK(cand.lossFlags == MMS_FORMAT_LOSS_NONE);
    CHECK(cand.infoEntries.size() == 1 && cand.infoEntries[0].key == "Version" && cand.infoEntries[0].value == "3");

    CHECK(cand.objects.size() == 2);
    CHECK(cand.objects[0].key == "Pmd0" && cand.objects[0].path == "models/miku.pmx");
    CHECK(cand.objects[1].key == "Acs1" && cand.objects[1].path == "accessories/stage.x");

    CHECK(cand.effects.size() == 5);
    CHECK(cand.effects[0].objectKey == "Default" && cand.effects[0].value == "none");
    CHECK(cand.effects[1].objectKey == "Pmd0" && cand.effects[1].subsetIndex == -1 && !cand.effects[1].visibilityFlag && cand.effects[1].value == "main.fx");
    CHECK(cand.effects[2].objectKey == "Pmd0" && cand.effects[2].subsetIndex == 2 && !cand.effects[2].visibilityFlag && cand.effects[2].value == "hair.fx");
    CHECK(cand.effects[3].objectKey == "Pmd0" && cand.effects[3].subsetIndex == 2 && cand.effects[3].visibilityFlag && cand.effects[3].value == "false");
    CHECK(cand.effects[4].objectKey == "Acs1" && cand.effects[4].subsetIndex == -1 && cand.effects[4].visibilityFlag && cand.effects[4].value == "true");

    CHECK(cand.offscreenSections.size() == 1);
    CHECK(cand.offscreenSections[0].targetName == "ShadowMap");
    CHECK(cand.offscreenSections[0].owner == "Pmd0");
    CHECK(cand.offscreenSections[0].assignments.size() == 2);
    CHECK(cand.offscreenSections[0].assignments[0].objectKey == "Default" && cand.offscreenSections[0].assignments[0].value == "shadow.fx");
    CHECK(cand.offscreenSections[0].assignments[1].objectKey == "Pmd0" && cand.offscreenSections[0].assignments[1].subsetIndex == 2 && cand.offscreenSections[0].assignments[1].value == "none");
}

void TestEmmMalformedRejectedAndPreserved() {
    // Duplicate [Object] section
    const std::string dupSec = "[Object]\nPmd0 = a.pmx\n[Object]\nPmd1 = b.pmx\n";
    auto c1 = cfg::PrepareFromBytes("dup.emm", dupSec);
    CHECK(c1.status == cfg::ImportStatus::InvalidInput);
    CHECK(c1.preservedSource == dupSec);
    CHECK(c1.objects.empty() && c1.effects.empty());

    // Duplicate object key
    const std::string dupKey = "[Object]\nPmd0 = a.pmx\npmd0 = b.pmx\n";
    auto c2 = cfg::PrepareFromBytes("dupkey.emm", dupKey);
    CHECK(c2.status == cfg::ImportStatus::InvalidInput);
    CHECK(c2.objects.empty() && c2.effects.empty());
    CHECK(c2.preservedSource == dupKey);

    // Embedded NUL
    const std::string nulDoc("[Object]\0Pmd0=a.pmx", 19);
    auto c3 = cfg::PrepareFromBytes("nul.emm", nulDoc);
    CHECK(c3.status == cfg::ImportStatus::InvalidInput);
    CHECK(c3.preservedSource == nulDoc);

    // Missing both sections
    auto c4 = cfg::PrepareFromBytes("empty_sec.emm", "[Custom]\nfoo=bar\n");
    CHECK(c4.status == cfg::ImportStatus::InvalidInput);
}

void TestEmdValidAndInvalid() {
    const std::string emd =
        "[Info]\n"
        "Version = 3\n"
        "[Effect]\n"
        "Obj = \"skin.fx\"\n"
        "[Extra]\n"
        "Note = keep\n";
    auto cand = cfg::PrepareFromBytes("preset.emd", emd);
    CHECK(cand.status == cfg::ImportStatus::Ok);
    CHECK(cand.format == cfg::ConfigFormat::Emd);
    CHECK(!cand.crlf);
    CHECK(cand.unknownSections.size() == 1 && cand.unknownSections[0] == "Extra");
    CHECK((cand.lossFlags & MMS_FORMAT_LOSS_PARTIAL) != 0);
    CHECK(cand.emdEntries.size() == 3);
    CHECK(cand.emdEntries[0].section == "Info" && cand.emdEntries[0].key == "Version" && cand.emdEntries[0].value == "3");
    CHECK(cand.emdEntries[1].section == "Effect" && cand.emdEntries[1].key == "Obj" && cand.emdEntries[1].value == "skin.fx");

    auto bad = cfg::PrepareFromBytes("empty.emd", "; comment only\n");
    CHECK(bad.status == cfg::ImportStatus::InvalidInput);
}

void TestVmmAndVemPreservedWithoutSilentDrop() {
    const std::string rawVmm = "VMM\x01payload";
    auto cVmm = cfg::PrepareFromBytes("legacy.vmm", rawVmm);
    CHECK(cVmm.status == cfg::ImportStatus::UnsupportedVersion);
    CHECK(cVmm.lossFlags == MMS_FORMAT_LOSS_UNSUPPORTED_FEATURE);
    CHECK(cVmm.preservedSource == rawVmm);

    const std::string rawVem = "VEM\x02payload";
    auto cVem = cfg::PrepareFromBytes("legacy.vem", rawVem);
    CHECK(cVem.status == cfg::ImportStatus::UnsupportedVersion);
    CHECK(cVem.lossFlags == MMS_FORMAT_LOSS_UNSUPPORTED_FEATURE);
    CHECK(cVem.preservedSource == rawVem);

    // Valid MMV.Preset v1 payload matching MMV/src/mmv/vem_config.hpp
    const std::string vemV1 =
        "[MMV.Preset]\r\n"
        "Version=1\r\n"
        "Layer=2|1|assets/MMV/Deformers/NedoCloth.hlsl|CSMain|0.25|-1.5|0\r\n"
        "Target=2|7|1|Skirt\r\n";
    auto cVem1 = cfg::PrepareFromBytes("skirt.vem", vemV1);
    CHECK(cVem1.status == cfg::ImportStatus::Ok);
    CHECK(cVem1.format == cfg::ConfigFormat::Vem);
    CHECK(cVem1.crlf);
    CHECK(cVem1.vemVersion == 1u);
    CHECK(cVem1.lossFlags == MMS_FORMAT_LOSS_NONE);
    CHECK(cVem1.vemLayers.size() == 1u);
    CHECK(cVem1.vemLayers[0].layer == 2u && cVem1.vemLayers[0].enabled);
    CHECK(cVem1.vemLayers[0].targets.size() == 1u);
    CHECK(cVem1.vemLayers[0].targets[0].kind == 2u &&
          cVem1.vemLayers[0].targets[0].modelSlot == 0xFFFFFFFFu &&
          cVem1.vemLayers[0].targets[0].elementIndex == 7u &&
          cVem1.vemLayers[0].targets[0].elementName == "Skirt");

    const std::string vemBadVer = "[MMV.Preset]\nVersion=2\nLayer=0|1|a.hlsl|CS\n";
    auto cVemBadVer = cfg::PrepareFromBytes("bad.vem", vemBadVer);
    CHECK(cVemBadVer.status == cfg::ImportStatus::UnsupportedVersion);
    CHECK(cVemBadVer.lossFlags == MMS_FORMAT_LOSS_UNSUPPORTED_FEATURE);
    CHECK(cVemBadVer.preservedSource == vemBadVer);

    const std::string vemNan = "[MMV.Preset]\nVersion=1\nLayer=0|1|a.hlsl|CS|nan\n";
    auto cVemNan = cfg::PrepareFromBytes("nan.vem", vemNan);
    CHECK(cVemNan.status == cfg::ImportStatus::Ok);
    CHECK((cVemNan.lossFlags & MMS_FORMAT_LOSS_PARTIAL) != 0);
    CHECK(cVemNan.vemLayers.size() == 1u && cVemNan.vemLayers[0].params[0] == 0.0f);

    // Valid MMV.Deformer v4 payload matching MMV/src/mmv/mms_abi_plugin.cpp SaveVmm
    const std::string vmmV4 =
        "[MMV.Deformer]\r\n"
        "Version=4\r\n"
        "Layer=1|4294967295|1|assets/MMV/Deformers/NedoCloth.hlsl|CSMain|0.5|1.25|0|0|0|0|0|0|0|0|0|0|0|0|0|2.0\r\n"
        "Target=2|0|7|1|Skirt\r\n";
    auto cV4 = cfg::PrepareFromBytes("cloth.vmm", vmmV4);
    CHECK(cV4.status == cfg::ImportStatus::Ok);
    CHECK(cV4.format == cfg::ConfigFormat::Vmm);
    CHECK(cV4.crlf);
    CHECK(cV4.vmmVersion == 4u);
    CHECK(cV4.lossFlags == MMS_FORMAT_LOSS_NONE);
    CHECK(cV4.diagnostics.empty());
    CHECK(cV4.vmmLayers.size() == 1);
    CHECK(cV4.vmmLayers[0].layer == 1u && cV4.vmmLayers[0].enabled);
    CHECK(cV4.vmmLayers[0].scriptPath == "assets/MMV/Deformers/NedoCloth.hlsl");
    CHECK(cV4.vmmLayers[0].entryPoint == "CSMain");
    CHECK(cV4.vmmLayers[0].params[0] == 0.5f && cV4.vmmLayers[0].params[1] == 1.25f && cV4.vmmLayers[0].params[15] == 2.0f);
    CHECK(cV4.vmmLayers[0].targets.size() == 1);
    CHECK(cV4.vmmLayers[0].targets[0].kind == 2u && cV4.vmmLayers[0].targets[0].modelSlot == 0u &&
          cV4.vmmLayers[0].targets[0].elementIndex == 7u && cV4.vmmLayers[0].targets[0].includeChildren &&
          cV4.vmmLayers[0].targets[0].elementName == "Skirt");

    // Backward-compatible v2/v3 Layer= with legacy slot and no Target= line
    const std::string vmmV2 =
        "[MMV.Deformer]\n"
        "Version=2\n"
        "Layer=0|3|0|old.hlsl|Main\n";
    auto cV2 = cfg::PrepareFromBytes("legacy_v2.vmm", vmmV2);
    CHECK(cV2.status == cfg::ImportStatus::Ok);
    CHECK(cV2.vmmVersion == 2u);
    CHECK(cV2.lossFlags == MMS_FORMAT_LOSS_NONE);
    CHECK(cV2.vmmLayers.size() == 1 && !cV2.vmmLayers[0].enabled);
    CHECK(cV2.vmmLayers[0].targets.size() == 1 && cV2.vmmLayers[0].targets[0].kind == 0u &&
          cV2.vmmLayers[0].targets[0].modelSlot == 3u);

    // NUL-containing VMM preserves raw bytes and returns UnsupportedVersion
    const std::string nulVmm("[MMV.Deformer]\0Layer=0|0|1|a.hlsl", 33);
    auto cNul = cfg::PrepareFromBytes("nul.vmm", nulVmm);
    CHECK(cNul.status == cfg::ImportStatus::UnsupportedVersion);
    CHECK(cNul.lossFlags == MMS_FORMAT_LOSS_UNSUPPORTED_FEATURE);
    CHECK(cNul.preservedSource == nulVmm);

    // Edge cases: orphan Target=, malformed Layer=/Target=, NaN/inf/overflow float, uint32 overflow
    const std::string edgeVmm =
        "[MMV.Deformer]\n"
        "Version=99999999999\n"
        "Target=0|0|0|0|orphan\n"
        "Layer=bad|0|1|a.hlsl\n"
        "Layer=1|4294967295|1|b.hlsl|CS|nan|inf|1e99| 1.0|2.5\n"
        "Target=1|0|bad|0|x\n"
        "Target=1|0\n";
    auto cEdge = cfg::PrepareFromBytes("edge.vmm", edgeVmm);
    CHECK(cEdge.status == cfg::ImportStatus::Ok);
    CHECK((cEdge.lossFlags & MMS_FORMAT_LOSS_PARTIAL) != 0);
    CHECK(cEdge.vmmVersion == 0u);
    CHECK(cEdge.vmmLayers.size() == 1);
    CHECK(cEdge.vmmLayers[0].params[0] == 0.0f && cEdge.vmmLayers[0].params[1] == 0.0f &&
          cEdge.vmmLayers[0].params[2] == 0.0f && cEdge.vmmLayers[0].params[3] == 0.0f &&
          cEdge.vmmLayers[0].params[4] == 2.5f);
    CHECK(cEdge.vmmLayers[0].targets.empty());
    CHECK(cEdge.diagnostics.size() == 9);
}

void TestLimitsAndUnsupported() {
    auto empty = cfg::PrepareFromBytes("a.emm", "");
    CHECK(empty.status == cfg::ImportStatus::InvalidInput);

    auto unk = cfg::PrepareFromBytes("a.bin", "data");
    CHECK(unk.status == cfg::ImportStatus::UnsupportedFormat);

    std::string huge(cfg::kMaxConfigBytes + 1, 'x');
    auto tooBig = cfg::PrepareFromBytes("big.emm", huge);
    CHECK(tooBig.status == cfg::ImportStatus::TooLarge);
}

void TestEmmEdgeCasesAndCp932Preservation() {
    // CP932-encoded model name + spaces in quoted path + invalid subset indices + duplicate Owner
    const std::string doc =
        "[Object]\n"
        "Pmd0 = \"models/my miku\\\x83\x7E\x83\x4E.pmx\"\n"
        "[Effect]\n"
        "Pmd0[-1] = bad_neg.fx\n"
        "Pmd0[9999999999] = bad_overflow.fx\n"
        "Pmd0[abc] = bad_alpha.fx\n"
        "Default.show = false\n"
        "[Effect@RT0]\n"
        "Owner = Pmd0\n"
        "Owner = Pmd1\n"
        "Pmd0[0] = ok.fx\n";

    auto cand = cfg::PrepareFromBytes("edge.emm", doc);
    CHECK(cand.status == cfg::ImportStatus::Ok);
    CHECK(cand.preservedSource == doc);
    CHECK(cand.objects.size() == 1);
    CHECK(cand.objects[0].path == "models/my miku\\\x83\x7E\x83\x4E.pmx");
    CHECK(cand.effects.size() == 1);
    CHECK(cand.effects[0].objectKey == "Default" && cand.effects[0].visibilityFlag && cand.effects[0].value == "false");
    CHECK(cand.offscreenSections.size() == 1);
    CHECK(cand.offscreenSections[0].owner == "Pmd0");
    CHECK(cand.offscreenSections[0].assignments.size() == 1 && cand.offscreenSections[0].assignments[0].value == "ok.fx");
    CHECK((cand.lossFlags & MMS_FORMAT_LOSS_PARTIAL) != 0);
    CHECK(cand.diagnostics.size() == 4);
}

} // namespace

int main() {
    TestProbe();
    TestEmmValidWithBomAndSubsets();
    TestEmmMalformedRejectedAndPreserved();
    TestEmdValidAndInvalid();
    TestVmmAndVemPreservedWithoutSilentDrop();
    TestLimitsAndUnsupported();
    TestEmmEdgeCasesAndCp932Preservation();
    std::printf("legacy_config_import_tests: %u checks passed\n", checks);
    return 0;
}
