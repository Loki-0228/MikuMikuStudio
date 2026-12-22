#include "offscreen.hpp"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <exception>
#include <stdexcept>

namespace mikumikustudio::metal {
namespace {

static_assert(sizeof(core::Matrix) == 64 && sizeof(core::DrawVertex) == 48);
static_assert(offsetof(core::DrawVertex, position) == 0 && offsetof(core::DrawVertex, normal) == 16 &&
              offsetof(core::DrawVertex, color) == 32);

constexpr MTLPixelFormat colorFormat = MTLPixelFormatRGBA8Unorm;
constexpr MTLPixelFormat depthFormat = MTLPixelFormatDepth32Float;

// ARC drains the pool on a normal exit only. Rethrow recoverable C++ errors
// after releasing the per-frame temporaries, including failed commands.
template<class Operation>
auto WithPool(Operation run) {
    std::exception_ptr failure;
    @autoreleasepool {
        try {
            return run();
        } catch (const std::exception&) {
            failure = std::current_exception();
        }
    }
    std::rethrow_exception(failure);
}

[[noreturn]] void Fail(const char* operation, NSError* error) {
    const char* detail = error.localizedDescription.UTF8String;
    throw std::runtime_error(detail ? std::string(operation) + ": " + detail : operation);
}

template<std::size_t N>
bool Finite(const std::array<float, N>& values) {
    return std::all_of(values.begin(), values.end(), [](float v) { return std::isfinite(v); });
}

id<MTLLibrary> LoadLibrary(id<MTLDevice> device, const std::string& path) {
    if (path.empty() || path.find('\0') != std::string::npos)
        throw std::invalid_argument("invalid Metal library path");
    NSString* file = [NSString stringWithUTF8String:path.c_str()];
    if (!file) throw std::invalid_argument("Metal library path must be UTF-8");
    if (!file.isAbsolutePath)
        file = [NSFileManager.defaultManager.currentDirectoryPath stringByAppendingPathComponent:file];
    NSError* error = nil;
    auto library = [device newLibraryWithURL:[NSURL fileURLWithPath:file isDirectory:NO] error:&error];
    if (!library) Fail("cannot open Metal shader library", error);
    return library;
}

} // namespace

struct Offscreen::Impl {
    const std::uint32_t width, height;
    NSUInteger pitch = 0, planeBytes = 0;
    std::string deviceName;
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> queue = nil;
    id<MTLRenderPipelineState> opaque = nil, transparent = nil;
    id<MTLDepthStencilState> depthWrite = nil, depthRead = nil;
    MTLRenderPassDescriptor* pass = nil;
    id<MTLBuffer> upload = nil, readback = nil;

    Impl(std::uint32_t w, std::uint32_t h, const std::string& path) : width(w), height(h) {
        // Common 2D texture limit across the targeted Apple Silicon families.
        if (!w || !h) throw std::invalid_argument("empty offscreen extent");
        if (w > 16384 || h > 16384)
            throw std::invalid_argument("offscreen extent exceeds Metal backend limit");
        device = MTLCreateSystemDefaultDevice();
        if (!device) throw std::runtime_error("no Metal device");
        const char* name = device.name.UTF8String;
        if (!name) throw std::runtime_error("cannot read Metal device name");
        deviceName = name;
        queue = [device newCommandQueue];
        if (!queue) throw std::runtime_error("cannot create Metal command queue");

        // Both formats have four bytes per pixel. Pad the GPU rows and pack
        // them tightly into core::Image only after a successful submission.
        pitch = (NSUInteger(w) * 4 + 255) & ~NSUInteger(255);
        planeBytes = pitch * h;
        if (planeBytes > device.maxBufferLength / 2)
            throw std::invalid_argument("offscreen extent exceeds Metal readback limit");

        CreatePipelines(LoadLibrary(device, path));
        pass = [MTLRenderPassDescriptor renderPassDescriptor];
        if (!pass) throw std::runtime_error("cannot create Metal render pass");
        auto color = pass.colorAttachments[0];
        color.texture = Target(colorFormat);
        color.loadAction = MTLLoadActionClear;
        color.storeAction = MTLStoreActionStore;
        color.clearColor = MTLClearColorMake(0, 0, 0, 0);
        pass.depthAttachment.texture = Target(depthFormat);
        pass.depthAttachment.loadAction = MTLLoadActionClear;
        pass.depthAttachment.storeAction = MTLStoreActionStore;
        pass.depthAttachment.clearDepth = 1.0;
        readback = SharedBuffer(planeBytes * 2);
    }

    id<MTLTexture> Target(MTLPixelFormat format) const {
        auto descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                      width:width height:height mipmapped:NO];
        descriptor.usage = MTLTextureUsageRenderTarget;
        descriptor.storageMode = MTLStorageModePrivate;
        auto result = [device newTextureWithDescriptor:descriptor];
        if (!result) throw std::runtime_error("cannot allocate Metal render attachment");
        return result;
    }

    id<MTLBuffer> SharedBuffer(NSUInteger bytes) const {
        auto result = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        if (!result || !result.contents) throw std::runtime_error("cannot allocate shared Metal buffer");
        return result;
    }

    void CreatePipelines(id<MTLLibrary> library) {
        auto descriptor = [MTLRenderPipelineDescriptor new];
        descriptor.vertexFunction = [library newFunctionWithName:@"mms_scene_vertex"];
        descriptor.fragmentFunction = [library newFunctionWithName:@"mms_scene_fragment"];
        if (!descriptor.vertexFunction || !descriptor.fragmentFunction)
            throw std::runtime_error("missing Metal scene shader entry point");
        descriptor.depthAttachmentPixelFormat = depthFormat;
        auto color = descriptor.colorAttachments[0];
        color.pixelFormat = colorFormat;
        NSError* error = nil;
        opaque = [device newRenderPipelineStateWithDescriptor:descriptor error:&error];
        if (!opaque) Fail("cannot create opaque Metal pipeline", error);
        color.blendingEnabled = YES;
        color.rgbBlendOperation = MTLBlendOperationAdd;
        color.alphaBlendOperation = MTLBlendOperationAdd;
        color.sourceRGBBlendFactor = MTLBlendFactorOne;
        color.sourceAlphaBlendFactor = MTLBlendFactorOne;
        color.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        color.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        transparent = [device newRenderPipelineStateWithDescriptor:descriptor error:&error];
        if (!transparent) Fail("cannot create transparent Metal pipeline", error);

        auto depth = [MTLDepthStencilDescriptor new];
        depth.depthCompareFunction = MTLCompareFunctionLessEqual;
        depth.depthWriteEnabled = YES;
        depthWrite = [device newDepthStencilStateWithDescriptor:depth];
        depth.depthWriteEnabled = NO;
        depthRead = [device newDepthStencilStateWithDescriptor:depth];
        if (!depthWrite || !depthRead) throw std::runtime_error("cannot create Metal depth states");
    }

    NSUInteger Prepare(const std::vector<core::DrawVertex>& vertices,
                       const std::vector<std::uint32_t>& indices, std::uint32_t split,
                       const core::Matrix& wvp) {
        if (!queue) throw std::runtime_error("Metal device unavailable after failed submission");
        if (indices.size() > UINT32_MAX || split > indices.size() || split % 3 || indices.size() % 3)
            throw std::invalid_argument("offscreen indices must be two complete triangle lists");
        if (!Finite(wvp)) throw std::invalid_argument("non-finite offscreen matrix");
        for (const auto& v : vertices)
            if (!Finite(v.position) || !Finite(v.normal) || !Finite(v.color))
                throw std::invalid_argument("non-finite offscreen vertex");
        for (auto index : indices)
            if (index >= vertices.size()) throw std::invalid_argument("offscreen vertex index out of range");
        if (indices.empty()) return 0;

        const auto vertexBytes = vertices.size() * sizeof(core::DrawVertex);
        const auto indexBytes = indices.size() * sizeof(std::uint32_t);
        const auto limit = device.maxBufferLength;
        if (vertexBytes > limit || indexBytes > limit - vertexBytes)
            throw std::length_error("offscreen geometry exceeds Metal buffer limit");
        if (!upload || upload.length < vertexBytes + indexBytes)
            upload = SharedBuffer(vertexBytes + indexBytes);
        auto* dst = static_cast<std::uint8_t*>(upload.contents);
        std::memcpy(dst, vertices.data(), vertexBytes);
        std::memcpy(dst + vertexBytes, indices.data(), indexBytes);
        return vertexBytes;
    }

    void Draw(id<MTLCommandBuffer> commands, NSUInteger indexOffset, NSUInteger count,
              NSUInteger split, const core::Matrix& wvp) const {
        auto encoder = [commands renderCommandEncoderWithDescriptor:pass];
        if (!encoder) throw std::runtime_error("cannot encode Metal render pass");
        if (count) {
            const MTLViewport viewport{0, 0, double(width), double(height), 0, 1};
            [encoder setViewport:viewport];
            [encoder setFrontFacingWinding:MTLWindingClockwise];
            [encoder setCullMode:MTLCullModeNone];
            [encoder setVertexBuffer:upload offset:0 atIndex:0];
            [encoder setVertexBytes:wvp.data() length:sizeof(wvp) atIndex:1];
            if (split) {
                [encoder setRenderPipelineState:opaque];
                [encoder setDepthStencilState:depthWrite];
                [encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:split
                    indexType:MTLIndexTypeUInt32 indexBuffer:upload indexBufferOffset:indexOffset];
            }
            if (count > split) {
                [encoder setRenderPipelineState:transparent];
                [encoder setDepthStencilState:depthRead];
                [encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:count - split
                    indexType:MTLIndexTypeUInt32 indexBuffer:upload
                    indexBufferOffset:indexOffset + split * sizeof(std::uint32_t)];
            }
        }
        [encoder endEncoding];
    }

    void Copy(id<MTLBlitCommandEncoder> blit, id<MTLTexture> source, NSUInteger offset) const {
        [blit copyFromTexture:source sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
            sourceSize:MTLSizeMake(width, height, 1) toBuffer:readback destinationOffset:offset
            destinationBytesPerRow:pitch destinationBytesPerImage:0];
    }

    core::Image Submit(NSUInteger indexOffset, NSUInteger count, NSUInteger split, const core::Matrix& wvp) {
        core::Image image{width, height, {}, {}};
        const auto pixels = std::size_t(width) * height;
        image.rgba.resize(pixels * 4);
        image.depth.resize(pixels);
        auto commands = [queue commandBuffer];
        if (!commands) throw std::runtime_error("cannot create Metal command buffer");
        Draw(commands, indexOffset, count, split, wvp);
        auto blit = [commands blitCommandEncoder];
        if (!blit) throw std::runtime_error("cannot encode Metal readback");
        Copy(blit, pass.colorAttachments[0].texture, 0);
        Copy(blit, pass.depthAttachment.texture, planeBytes);
        [blit endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        if (commands.status != MTLCommandBufferStatusCompleted) {
            queue = nil;
            Fail("Metal offscreen submission failed", commands.error);
        }

        // Tracked textures and both blits share one command buffer. Its
        // completion makes the shared storage visible before CPU access.
        const auto* src = static_cast<const std::uint8_t*>(readback.contents);
        for (NSUInteger y = 0; y < height; ++y) {
            std::memcpy(image.rgba.data() + y * width * 4, src + y * pitch, width * 4);
            std::memcpy(image.depth.data() + y * width, src + planeBytes + y * pitch, width * 4);
        }
        return image;
    }
};

Offscreen::Offscreen(std::uint32_t width, std::uint32_t height, const std::string& libraryPath)
    : impl_(WithPool([&] { return std::make_unique<Impl>(width, height, libraryPath); })) {}

Offscreen::~Offscreen() {
    @autoreleasepool {
        impl_.reset();
    }
}

std::string Offscreen::DeviceName() const { return impl_->deviceName; }

core::Image Offscreen::Render(const std::vector<core::DrawVertex>& vertices,
                             const std::vector<std::uint32_t>& indices,
                             std::uint32_t opaqueIndices, const core::Matrix& wvp) {
    return WithPool([&] {
        const auto offset = impl_->Prepare(vertices, indices, opaqueIndices, wvp);
        return impl_->Submit(offset, indices.size(), opaqueIndices, wvp);
    });
}

} // namespace mikumikustudio::metal
