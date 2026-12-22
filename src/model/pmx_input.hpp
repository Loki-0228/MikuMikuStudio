#pragma once
#include <cstdint>

namespace mikumikustudio {
class D3DRenderer;
struct PathResolutionWorkspace;
namespace fileio { struct DescriptorCallbacks; }

// Takes ownership of the descriptor after the three-byte PMX signature.
bool LoadPMXWithCallbacks(unsigned char* model, D3DRenderer* renderer, std::uint8_t showInfo,
                          std::uint8_t englishUI, PathResolutionWorkspace& paths, int descriptor,
                          const fileio::DescriptorCallbacks* callbacks);
}
