#pragma once
#include <mms/ui_curve_edit.h>
#include <functional>
#include <memory>

namespace mikumikustudio {
class MMDApp;
namespace plugins {
// Only host-owned implementations cross this internal boundary. The input
// router retains a single isolated draft for the captured primary pointer.
struct UiCurveDraft {
    virtual ~UiCurveDraft() = default;
    virtual bool Current() const noexcept = 0;
    virtual MmsResult Update(MmsUiGeometryPointV1 value, MmsUiGeometryPointV1& effective) = 0;
    virtual void Paint() const noexcept = 0;
    virtual MmsResult Commit() = 0;
};
using UiCurveDraftFactory = std::function<MmsResult(const MmsUiCurveViewV1&, unsigned,
    std::unique_ptr<UiCurveDraft>&)>;
using UiParameterDraftFactory = std::function<MmsResult(const MmsUiCurveParametersV1&, unsigned,
    std::unique_ptr<UiCurveDraft>&)>;
enum class CurveRead { Selection, Published };
using CurveParameterReader = std::function<MmsResult(MmsUiCurveParametersV1&, CurveRead)>;
using CurveParameterPreview = std::function<MmsResult(const MmsUiCurveParametersV1&, unsigned,
    MmsUiGeometryPointV1, MmsUiGeometryPointV1&)>;
using CurveParameterCommit = std::function<MmsResult(const MmsUiCurveParametersV1&, unsigned,
    MmsUiGeometryPointV1, MmsUiGeometryPointV1)>;
using CurveSettingsReader = std::function<MmsResult(MmsUiCurveSettingsV1&)>;
using CurveSettingsCommit = std::function<MmsResult(const MmsUiCurveSettingsV1&, const MmsUiCurveOptionsV1&)>;
}
namespace curve_host {
MmsResult ApplyEditorOptions(MMDApp&, const MmsUiCurveOptionsV1&);
MmsResult CreateValueDraft(MMDApp&, const MmsUiCurveParametersV1&, unsigned,
    std::unique_ptr<plugins::UiCurveDraft>&);
MmsResult CommitValueParameter(MMDApp&, const MmsUiCurveParametersV1&, unsigned,
    MmsUiGeometryPointV1, MmsUiGeometryPointV1);
}
namespace interpolation_ui {
MmsResult ReadCurveSettings(MMDApp&, MmsUiCurveSettingsV1&);
MmsResult CommitCurveSettings(MMDApp&, const MmsUiCurveSettingsV1&, const MmsUiCurveOptionsV1&);
MmsResult ReadCurveParameters(MMDApp&, MmsUiCurveParametersV1&, plugins::CurveRead);
MmsResult PreviewCurveParameter(const MmsUiCurveParametersV1&, unsigned, MmsUiGeometryPointV1, MmsUiGeometryPointV1&);
MmsResult CommitCurveParameter(MMDApp&, const MmsUiCurveParametersV1&, unsigned,
    MmsUiGeometryPointV1, MmsUiGeometryPointV1);
MmsResult CreateParameterDraft(MMDApp&, const MmsUiCurveParametersV1&, unsigned,
    std::unique_ptr<plugins::UiCurveDraft>&);
MmsResult CreateCurveDraft(MMDApp&, const MmsUiCurveViewV1&, unsigned,
    std::unique_ptr<plugins::UiCurveDraft>&);
}
}
