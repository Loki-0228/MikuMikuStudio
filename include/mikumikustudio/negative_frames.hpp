#pragma once
#include <cstdint>
#include "mikumikustudio/pmm_extension.hpp"

namespace mikumikustudio {
class MMDApp;
namespace negative_frames {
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
bool Load(MMDApp& app,const pmm_extension::Document& document);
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
