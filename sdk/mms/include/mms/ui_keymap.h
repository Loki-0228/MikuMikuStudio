#ifndef MMS_UI_KEYMAP_H
#define MMS_UI_KEYMAP_H
#include "plugin.h"

#define MMS_UI_KEYMAP_SERVICE "mms.ui.keymap"

/* Modifier bitmask for MmsUiKeyBindingV1 and resolveKey. */
#define MMS_UI_KEYMOD_NONE  0u
#define MMS_UI_KEYMOD_CTRL  1u
#define MMS_UI_KEYMOD_SHIFT 2u
#define MMS_UI_KEYMOD_ALT   4u
#define MMS_UI_KEYMOD_META  8u
/* Hold Fn (n = 1..24) and click the left mouse button (virtualKey = 1).
   This field is an index, not a set of bits. Use it without other modifiers. */
#define MMS_UI_KEYMOD_FUNCTION(n)   ((uint32_t)(n) << 8u)
#define MMS_UI_KEYMOD_FUNCTION_MASK 0x1f00u

/* Binding flags for MmsUiKeyBindingV1 and MmsUiKeyResolveResultV1. */
#define MMS_UI_KEYMAP_FLAG_USER_OVERRIDE      1u
#define MMS_UI_KEYMAP_FLAG_ALLOW_IN_TEXT_INPUT 2u
#define MMS_UI_KEYMAP_FLAG_REPEAT             4u
#define MMS_UI_KEYMAP_FLAG_CONFLICT           8u
/* A different command in this scope uses the standalone F-key or its
   F-key + left-click counterpart. This does not increase conflictCount. */
#define MMS_UI_KEYMAP_FLAG_PREFIX_CONFLICT    16u

/* Fixed buffer and capacity limits. */
#define MMS_UI_KEYMAP_ID_MAX       64u
#define MMS_UI_KEYMAP_MAX_BINDINGS 512u
#define MMS_UI_KEYMAP_MAX_SCOPES   32u

#pragma pack(push, 8)
/* One context-scoped shortcut binding. virtualKey is in [1, 255]; modifiers
   is a combination of MMS_UI_KEYMOD_*. commandId and scope are NUL-terminated
   UTF-8 strings up to 63 bytes (e.g. "global", "viewport.3d", "timeline",
   "curve_editor", "text_input"). Plain keys without CTRL/ALT/META cannot set
   MMS_UI_KEYMAP_FLAG_ALLOW_IN_TEXT_INPUT. */
typedef struct MmsUiKeyBindingV1 {
    MmsHeader h;
    uint32_t virtualKey, modifiers, flags, priority;
    char commandId[64];
    char scope[64];
} MmsUiKeyBindingV1;

/* Result of resolving a key press against the active focus scope stack.
   When matched == 0, the key is unhandled or deferred to text input / IME.
   conflictCount counts other distinct eligible commands on the exact chord
   in the winning scope. Multiple bindings of one command do not conflict. */
typedef struct MmsUiKeyResolveResultV1 {
    MmsHeader h;
    uint32_t matched, conflictCount, flags, reserved;
    uint64_t keymapRevision;
    char commandId[64];
    char scope[64];
} MmsUiKeyResolveResultV1;

/* Context-layered shortcut map (1.0). All calls run on the UI thread.
   Bindings registered by a plugin are owned by that plugin and automatically
   removed on retire. When "text_input" is present in the active scope stack:
   - Keys without CTRL/ALT/META always defer to text input / IME (matched == 0).
   - Keys with CTRL/ALT/META match only bindings carrying
     MMS_UI_KEYMAP_FLAG_ALLOW_IN_TEXT_INPUT.
   Within a scope, USER_OVERRIDE takes precedence over higher priority.
   resolveKey reports conflicts after text input filtering. queryBindings
   reports potential conflicts within each scope regardless of current focus.
   queryBindings supports (scopeFilter, nullptr, 0, &count, &revision) to probe
   required capacity and returns MMS_E_MEMORY without modifying out when
   capacity is insufficient. */
typedef struct MmsUiKeymapApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *registerBinding)(void*, const MmsUiKeyBindingV1* binding, MmsHandle* out);
    MmsResult (MMS_CALL *unregisterBinding)(void*, MmsHandle binding);
    MmsResult (MMS_CALL *setActiveScopes)(void*, const MmsString* scopes, uint32_t count);
    MmsResult (MMS_CALL *resolveKey)(void*, uint32_t virtualKey, uint32_t modifiers,
        MmsUiKeyResolveResultV1* out);
    MmsResult (MMS_CALL *queryBindings)(void*, MmsString scopeFilter, MmsUiKeyBindingV1* out,
        uint32_t capacity, uint32_t* count, uint64_t* revision);
    MmsResult (MMS_CALL *setUserOverride)(void*, MmsString commandId, MmsString scope,
        uint32_t virtualKey, uint32_t modifiers);
    MmsResult (MMS_CALL *clearUserOverride)(void*, MmsString commandId, MmsString scope);
} MmsUiKeymapApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsUiKeyBindingV1) == 152 &&
              offsetof(MmsUiKeyBindingV1, virtualKey) == 8 &&
              offsetof(MmsUiKeyBindingV1, modifiers) == 12 &&
              offsetof(MmsUiKeyBindingV1, flags) == 16 &&
              offsetof(MmsUiKeyBindingV1, priority) == 20 &&
              offsetof(MmsUiKeyBindingV1, commandId) == 24 &&
              offsetof(MmsUiKeyBindingV1, scope) == 88);
static_assert(sizeof(MmsUiKeyResolveResultV1) == 160 &&
              offsetof(MmsUiKeyResolveResultV1, matched) == 8 &&
              offsetof(MmsUiKeyResolveResultV1, conflictCount) == 12 &&
              offsetof(MmsUiKeyResolveResultV1, flags) == 16 &&
              offsetof(MmsUiKeyResolveResultV1, keymapRevision) == 24 &&
              offsetof(MmsUiKeyResolveResultV1, commandId) == 32 &&
              offsetof(MmsUiKeyResolveResultV1, scope) == 96);
static_assert(sizeof(MmsUiKeymapApiV1) == 72 &&
              offsetof(MmsUiKeymapApiV1, registerBinding) == 16 &&
              offsetof(MmsUiKeymapApiV1, unregisterBinding) == 24 &&
              offsetof(MmsUiKeymapApiV1, setActiveScopes) == 32 &&
              offsetof(MmsUiKeymapApiV1, resolveKey) == 40 &&
              offsetof(MmsUiKeymapApiV1, queryBindings) == 48 &&
              offsetof(MmsUiKeymapApiV1, setUserOverride) == 56 &&
              offsetof(MmsUiKeymapApiV1, clearUserOverride) == 64);
#endif
#endif
