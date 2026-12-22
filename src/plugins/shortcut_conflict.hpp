#pragma once
#include <mms/ui_keymap.h>
#include <string>

namespace mikumikustudio::plugins {
// Read-only lookup. Probing a plugin's command callback would execute it.
std::string ShortcutConflict(unsigned key, unsigned modifiers, bool viewport);
}
