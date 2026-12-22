#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "mikumikustudio/progress_dialog.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace mikumikustudio::progress_dialog;

namespace {
void Check(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}
}  // namespace

int main() {
    try {
        // 1. Validate ABI header size/version checks.
        MmsUiProgressDescV1 badDesc{};
        badDesc.h = {sizeof(badDesc), 2, 0};
        MmsHandle handle = 0;
        Check(Begin(1, badDesc, handle, false) == MMS_E_ARGUMENT && handle == 0,
              "reject bad ABI version");

        // 2. Begin -> Update (fraction + count + UTF-8 stage/item) -> SetTopmost -> End.
        MmsUiProgressDescV1 desc{};
        desc.h = {sizeof(desc), 1, 0};
        desc.flags = MMS_UI_PROGRESS_FLAG_TOPMOST_DEFAULT | MMS_UI_PROGRESS_FLAG_ALLOW_MINIMIZE;
        desc.titleUtf8 = "Test Load";
        desc.initialStageUtf8 = "Stage 0";
        Check(Begin(100, desc, handle, false) == MMS_OK && handle != 0, "begin succeeds");

        SessionState st{};
        Check(QueryState(handle, st) && st.open && st.topmost && st.title == L"Test Load" && st.stage == L"Stage 0",
              "initial state matches");

        MmsUiProgressUpdateV1 u{};
        u.h = {sizeof(u), 1, 0};
        u.progress = 0.42f;
        u.flags = MMS_UI_PROGRESS_UPDATE_FRACTION;
        u.stageTextUtf8 = "正在载入模型";
        u.itemTextUtf8 = "miku.pmx";
        Check(Update(100, handle, u) == MMS_OK, "fraction update succeeds");
        Check(QueryState(handle, st) && std::fabs(st.progress - 0.42f) < 1e-4f &&
              st.stage == L"正在载入模型" && st.item == L"miku.pmx",
              "fraction and UTF-8 text recorded");

        // Reject NaN progress.
        u.progress = std::numeric_limits<float>::quiet_NaN();
        Check(Update(100, handle, u) == MMS_E_ARGUMENT, "reject NaN progress");

        // Cross-owner update/end rejected.
        u.progress = 0.5f;
        Check(Update(200, handle, u) == MMS_E_CONFLICT, "reject wrong owner update");
        Check(End(200, handle, MMS_OK, nullptr) == MMS_E_CONFLICT, "reject wrong owner end");

        // Count-based update (video export style).
        MmsUiProgressUpdateV1 c{};
        c.h = {sizeof(c), 1, 0};
        c.current = 30;
        c.total = 120;
        c.itemTextUtf8 = "Frame 30 / 120";
        Check(Update(100, handle, c) == MMS_OK, "count update succeeds");
        Check(QueryState(handle, st) && std::fabs(st.progress - 0.25f) < 1e-4f &&
              st.current == 30 && st.total == 120 && st.item == L"Frame 30 / 120",
              "count ratio computed accurately");

        // Toggle topmost off.
        Check(SetTopmost(100, handle, false) == MMS_OK && QueryState(handle, st) && !st.topmost,
              "setTopmost toggles state");

        // End and verify closed.
        Check(End(100, handle, MMS_OK, "Done") == MMS_OK && !QueryState(handle, st),
              "end closes handle");
        Check(End(100, handle, MMS_OK, nullptr) == MMS_E_NOT_FOUND, "double end returns NOT_FOUND");

        // 3. Per-plugin quota & CloseOwner unload cleanup.
        MmsHandle handles[MMS_UI_PROGRESS_MAX_PER_PLUGIN]{};
        for (unsigned i = 0; i < MMS_UI_PROGRESS_MAX_PER_PLUGIN; ++i) {
            Check(Begin(777, desc, handles[i], false) == MMS_OK, "within per-plugin quota");
        }
        MmsHandle extra = 0;
        Check(Begin(777, desc, extra, false) == MMS_E_BUSY, "exceeding per-plugin quota rejected");
        CloseOwner(777);
        for (unsigned i = 0; i < MMS_UI_PROGRESS_MAX_PER_PLUGIN; ++i) {
            Check(!QueryState(handles[i], st), "CloseOwner retired open handle");
        }

        std::cout << "PASS progress_dialog_tests\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
