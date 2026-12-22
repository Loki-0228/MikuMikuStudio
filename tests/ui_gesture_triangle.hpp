#pragma once
#include "mikumikustudio/model.hpp"

namespace gesture_fixture {
namespace mdl = mikumikustudio::mdl;
// Deliberately permute the indices to detect sorted or reordered corners.
struct Triangle {
    mdl::ModelRecord model{};
    mdl::BoneRecord bone{};
    mdl::PmdVertex vertices[3]{};
    uint32_t indices[3]{2, 0, 1};
    mdl::ModelMaterialRecord material{};
    Triangle(float depth, uint8_t index) {
        bone.matInit[0] = bone.matInit[5] = bone.matInit[10] = bone.matInit[15] = 1;
        bone.matInit[14] = depth;
        model.boneCount = 1;
        model.boneTable = &bone;
        model.rawVertices = vertices;
        model.vertexCount = model.indexCount = 3;
        model.indices = indices;
        model.loadComplete = 1;
        model.comboSelIndex = index;
        model.materialCount = 1;
        model.materials = &material;
        material.diffuse[3] = .5f;
        material.faceVertexCount = 3;
        vertices[2].position[0] = -2;
        vertices[2].position[1] = -2;
        vertices[0].position[1] = 2;
        vertices[1].position[0] = 2;
        vertices[1].position[1] = -2;
        for (auto& v : vertices) {
            v.weightPercent = 100;
            v.normal[2] = -1;
        }
    }
};
}
