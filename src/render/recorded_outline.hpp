#pragma once

struct IDirect3DVertexShader9;
struct IDirect3DPixelShader9;

namespace mikumikustudio {
class MMDApp;
namespace antialias {
struct RecordedOutlineShaders {
    IDirect3DVertexShader9* vertex;
    IDirect3DPixelShader9* pixel;
};
bool DrawRecordedOutline(MMDApp* app, unsigned char* model, unsigned firstIndex,
                         unsigned indexCount, const float* color, const RecordedOutlineShaders& stock);
}
}
