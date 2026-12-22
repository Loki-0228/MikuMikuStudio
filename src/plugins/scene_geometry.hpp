#pragma once
#include "scene_identity.hpp"
#include <mms/render_image.h>
#include <array>
namespace mikumikustudio { class D3DRenderer; }
namespace mikumikustudio::plugins {
using GeometryDigests = std::map<uint32_t, std::array<unsigned char, 32>>;
// Internal digest key only. The public MESH channel contains both arrays.
constexpr uint32_t bindTopologyDigest = 0;
constexpr uint64_t bindGeometryChannels = MMS_CHANNEL_MESH | MMS_CHANNEL_BINDING |
    MMS_CHANNEL_MATERIALS | MMS_CHANNEL_TEXTURES;
MmsResult CaptureBindGeometry(SceneIdentity&, SceneData&, SceneData::Channels&,
    const void* token, uint32_t kind, uint64_t channels, GeometryDigests&, D3DRenderer* renderer = nullptr);
MmsResult CopySceneTextureImage(D3DRenderer*, const MmsTextureV1&, const MmsRenderImageApiV1&, MmsHandle* out);
}
