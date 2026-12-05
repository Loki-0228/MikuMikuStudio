#pragma once
#include "shared_history.hpp"

namespace mikumikustudio {
class MMDApp;
namespace plugins {
// Internal journal shared by native commands and public edit transactions.
SharedHistory* NativeHistory(MMDApp*) noexcept;
// Isolated-host migration probe only. The ordinary Initialize path never
// calls this. Requires no active plugin runtime and an initialized main window.
// Binds native writers explicitly for migration tests. Ordinary startup
// preserves the legacy cursor checks for commands still using the model ring.
bool InitializeHistoryTestRuntime(MMDApp*) noexcept;
// Retry a post-publication UI update on the host's normal message boundary.
// Requests are accumulated; a None mask still refreshes the history controls.
// No-op without this application's initialized runtime.
void RequestBoundHistoryUiRefresh(MMDApp*, HistoryEffects effects = HistoryEffects::All) noexcept;
}
}
