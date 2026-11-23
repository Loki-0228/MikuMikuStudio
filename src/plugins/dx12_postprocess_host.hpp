#pragma once
#include <mms/dx12_postprocess.h>

namespace mikumikustudio {
void QuiesceD3D12Postprocess() noexcept;
namespace plugins {
struct Dx12PostprocessCommandSink {
    void* context;
    ID3D12GraphicsCommandList* (*begin)(void*) noexcept;
    bool (*finish)(void*, bool recorded) noexcept;
};
bool HasDx12Postprocess(uint32_t exportMode = 0) noexcept;
MmsResult RecordDx12Postprocess(MmsDx12PostprocessFrameV1_1, const Dx12PostprocessCommandSink&) noexcept;
void RetireDx12Postprocess(uint64_t deviceGeneration) noexcept;
}
}
