#pragma once
#include <stdint.h>
#include <stddef.h>
// Optional EXE export, resolved by GetProcAddress("MMSGetModelNameW").
// modelId is the opaque ID from ExpGetPmdID or, for material names, ExpGetAcsID.
// kind: 0 bone, 1 morph, 2 material. language: 0 native, 1 English,
// 2 current MMS UI preference. display: 0 identity, 1 UI label.
// Returns required wchar_t count INCLUDING NUL; 0 means unavailable/invalid.
// No partial text: insufficient capacity leaves output empty. Call on the host
// UI thread; copy the result before changing scenes. No borrowed strings.
// Existing identity exports are unchanged. Old plugins must explicitly use
// this query for localized UI; it does not rewrite arbitrary plugin controls.
enum MmsModelNameKind { MMS_NAME_BONE = 0, MMS_NAME_MORPH = 1, MMS_NAME_MATERIAL = 2 };
enum MmsModelNameLanguage { MMS_NAME_NATIVE = 0, MMS_NAME_ENGLISH = 1, MMS_NAME_UI_LANGUAGE = 2 };
enum MmsModelNameMode { MMS_NAME_IDENTITY = 0, MMS_NAME_DISPLAY = 1 };
typedef uint32_t (__cdecl *MmsGetModelNameWFn)(uint32_t modelId, uint32_t kind,
    uint32_t index, uint32_t language, uint32_t display, wchar_t* output, uint32_t capacity);
