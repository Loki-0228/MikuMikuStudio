#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include "mikumikustudio/pmm_extension.hpp"
#include "mikumikustudio/pmm_model_adaptation.hpp"

namespace mikumikustudio {
class MMDApp;
namespace negative_frames {
namespace authoring { class Curves; class KeyData; }
enum class Global { Camera=2,Light,Shadow,Gravity };
bool RegisterGlobal(MMDApp* app,Global kind,int frame);
bool RegisterAccessory(MMDApp* app,int slot,int frame);
bool RegisterDisplay(unsigned char* model,int frame);
void EvaluateGlobals(MMDApp* app,double frame);
inline constexpr char kPmmKey[]="org.mikudancestudio.timeline.negative_keys.v1";
inline constexpr char kPmmSelectionKey[]="org.mikudancestudio.timeline.negative_selection.v1";
bool RegisterBone(unsigned char* model,int bone,int frame);
bool RegisterSelectedBones(unsigned char* model,int frame);
bool RegisterMorph(unsigned char* model,int morph,int frame,float value);
struct RegisteredBoneKey {
    int bone, frame;
    bool selected, nativeControls, physicsKnown, physicsDisabled;
    std::array<double,16> values;
    std::array<std::uint8_t,16> interpolation;
    std::array<std::uint8_t,4> scaleInterpolation;
    std::shared_ptr<const authoring::KeyData> authorIdentity;
    std::uint64_t authorBytes;
};
// UI thread, outside scene edits. The visitor must not mutate the key store.
void VisitRegisteredBoneKeys(const MMDApp&, const unsigned char* model,
    void* context, void (*visit)(void*, const RegisteredBoneKey&));
struct RegisteredMorphKey {
    int morph, frame;
    float weight;
    bool selected;
};
void VisitRegisteredMorphKeys(const MMDApp&, const unsigned char* model,
    void* context, void (*visit)(void*, const RegisteredMorphKey&));
struct RegisteredCameraKey {
    int frame;
    bool selected, nativeControls, curveOverride;
    std::array<double, 11> values;
    std::array<std::uint8_t, 24> interpolation;
    std::shared_ptr<const authoring::Curves> curves;
};
// Same UI-thread and read-only visitor contract as the model key visitors.
void VisitRegisteredCameraKeys(const MMDApp&, void*, void (*)(void*, const RegisteredCameraKey&));
void EvaluateModel(unsigned char* model,double frame);
void Reset(MMDApp* app);
// A failed native copy invalidates the whole source batch, not live keys/history.
void ClearClipboard(MMDApp* app) noexcept;
enum class CopyResult { Empty, Copied, Memory, Failed };
// Explicit outcome for the side clipboard. Command's bool only means handled.
// Failure invalidates the old side clipboard without changing keys/history.
CopyResult CopySelected(MMDApp* app, bool refreshControls = true) noexcept;
void ForgetModel(unsigned char* model);
void RefreshControls(MMDApp* app);
void Capture(const MMDApp& app,pmm_extension::Document& document);
bool Load(MMDApp& app,const pmm_extension::Document& document,
          const std::vector<PmmModelAdaptation>& adaptations = {});
void SelectRange(MMDApp* app,int first,int last);
// The window command consumes the owned copy receipt in a bound history session.
// Internal/legacy callers can still exercise the original side clipboard.
bool Command(MMDApp* app,unsigned id,bool useCopyReceipt = false);
void Draw(MMDApp* app,void* dc,void* icons,int columns,int height);
bool SelectCell(MMDApp* app,int frame,int row,bool additive);
bool CellSelected(MMDApp* app,int frame,int row);
void BeginDrag(MMDApp* app);
void Drag(MMDApp* app,int offset);
void EndDrag(MMDApp* app);
void CancelDrag(MMDApp* app) noexcept;
bool BoundDragActive(MMDApp* app) noexcept;
// Render-only offset; native pools stay unchanged until release.
int NativeDragOffset(MMDApp* app) noexcept;
void SelectBox(MMDApp* app,std::int64_t first,std::int64_t last,int top,int bottom,bool selected,bool additive);
void SelectColumns(MMDApp* app);
std::size_t Count(const MMDApp* app);
int Earliest(const MMDApp* app);
}
}
