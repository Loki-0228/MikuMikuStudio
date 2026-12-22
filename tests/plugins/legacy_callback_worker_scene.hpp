#pragma once

// Wire data shared by the callback fixture and its test executable. Addresses
// are observed for identity only. Only the plugin dereferences its getter.
struct WorkerSceneSample {
    const void* root{};
    const void* model{};
    const void* bones{};
    const void* keys{};
    const void* accessory{};
    const void* mesh{};
    int frame{};
    float camera{}, bone{}, key{};
    int keyFrame{}, spareKeyFrame{};
    unsigned globalRows{};
};
using ReadWorkerScene = void(__cdecl*)(WorkerSceneSample*, bool);
