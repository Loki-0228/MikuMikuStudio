#pragma once

#include "mikumikustudio/image_sequence_export.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include <Windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace mikumikustudio::image_sequence::detail {

inline void StraightAlpha(void* data, UINT width, UINT height, std::size_t pitch) {
    for (UINT y = 0; y < height; ++y) {
        auto* pixel = static_cast<BYTE*>(data) + y * pitch;
        for (UINT x = 0; x < width; ++x, pixel += 4) {
            const unsigned alpha = pixel[3];
            if (alpha == 255) continue;
            for (int channel = 0; channel < 3; ++channel)
                pixel[channel] = alpha ? static_cast<BYTE>(std::min(255u,
                    (unsigned(pixel[channel]) * 255 + alpha / 2) / alpha)) : 0;
        }
    }
}

#if !MMD_ORIGINAL_PROFILE
// Single recording-thread producer. Workers own only copied pixels, immutable
// output settings, and their own COM apartment. They never retain a GPU mapping.
class ImageWriter {
public:
    struct Failure { std::uint64_t number = 0; DWORD code = 0; };
    explicit ImageWriter(const Options& options) : options_(options) {}
    ~ImageWriter() { Close(false); }

    bool Start() {
        constexpr std::size_t budget = 192u * 1024 * 1024;
        const auto bytes = std::size_t(options_.width) * options_.height * 4;
        const auto workers = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u);
        const auto capacity = std::min<std::size_t>({budget / bytes, workers * 2,
            static_cast<std::size_t>(FrameCount(options_))});
        if (!capacity) return false;
        slots_.resize(capacity);
        for (auto& slot : slots_) slot.reset(new BYTE[bytes]);
        const auto count = std::min<std::size_t>(workers, capacity);
        for (std::size_t i = 0; i < count; ++i)
            threads_.emplace_back([this] { Worker(); });
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [&] { return cancelled_ || ready_ == count; });
        return !cancelled_;
    }

    Failure Queue(const void* pixels, std::size_t pitch) {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [&] { return cancelled_ || submitted_ - published_ < slots_.size(); });
        if (cancelled_) return failure_;
        auto* dst = slots_[submitted_ % slots_.size()].get();
        lock.unlock();
        const std::size_t row = options_.width * 4;
        if (pitch == row) {
            std::memcpy(dst, pixels, row * options_.height);
        } else {
            for (int y = 0; y < options_.height; ++y)
                std::memcpy(dst + y * row, static_cast<const BYTE*>(pixels) + y * pitch, row);
        }
        lock.lock();
        if (!cancelled_) {
            ++submitted_;
            changed_.notify_all();
        }
        return failure_;
    }

    Failure Close(bool drain) {
        {
            std::lock_guard lock(mutex_);
            closing_ = true;
            if (!drain) cancelled_ = true;
        }
        changed_.notify_all();
        for (auto& thread : threads_) thread.join();
        threads_.clear();
        return failure_;
    }

private:
    const GUID& Container() const {
        return options_.format == 2 ? GUID_ContainerFormatPng :
            options_.format == 1 ? GUID_ContainerFormatJpeg : GUID_ContainerFormatBmp;
    }

    HRESULT Encode(IWICImagingFactory* factory, const wchar_t* path, BYTE* pixels) const {
        using Microsoft::WRL::ComPtr;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> settings;
        HRESULT hr = factory->CreateStream(&stream);
        if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path, GENERIC_WRITE);
        if (SUCCEEDED(hr)) hr = factory->CreateEncoder(Container(), nullptr, &encoder);
        if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
        if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, &settings);
        if (SUCCEEDED(hr) && options_.format == 1 && settings) {
            PROPBAG2 property{};
            wchar_t quality[] = L"ImageQuality";
            property.pstrName = quality;
            VARIANT value{};
            value.vt = VT_R4;
            // Match the JPEG quantization tables of the D3DX surface writer.
            value.fltVal = 0.95f;
            hr = settings->Write(1, &property, &value);
        }
        const UINT width = options_.width, height = options_.height;
        const bool alpha = options_.format == 2;
        const auto& requested = alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
        auto format = requested;
        if (SUCCEEDED(hr)) hr = frame->Initialize(settings.Get());
        if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
        if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
        if (FAILED(hr)) return hr;
        if (!IsEqualGUID(format, requested)) return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
        if (alpha) {
            StraightAlpha(pixels, width, height, width * 4);
        } else {
            // Compact in place. Opaque formats ignore the render target's alpha.
            for (UINT i = 0; i < width * height; ++i) {
                pixels[3*i] = pixels[4*i];
                pixels[3*i+1] = pixels[4*i+1];
                pixels[3*i+2] = pixels[4*i+2];
            }
        }
        const UINT stride = width * (alpha ? 4u : 3u);
        hr = frame->WritePixels(height, stride, stride * height, pixels);
        if (SUCCEEDED(hr)) hr = frame->Commit();
        if (SUCCEEDED(hr)) hr = encoder->Commit();
        return hr;
    }

    void Worker() {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
        HRESULT hr = com;
        if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr)) {
            Microsoft::WRL::ComPtr<IWICBitmapEncoder> probe;
            hr = factory->CreateEncoder(Container(), nullptr, &probe);
        }
        {
            std::lock_guard lock(mutex_);
            if (FAILED(hr)) cancelled_ = true; // Fall back before accepting any frame.
            ++ready_;
            changed_.notify_all();
        }
        if (SUCCEEDED(hr)) Process(factory.Get());
        factory.Reset();
        if (SUCCEEDED(com)) CoUninitialize();
    }

    void Process(IWICImagingFactory* factory) {
        for (;;) {
            std::unique_lock lock(mutex_);
            changed_.wait(lock, [&] { return closing_ || cancelled_ || claimed_ < submitted_; });
            if (cancelled_ || claimed_ == submitted_) return;
            const auto number = ++claimed_;
            auto* pixels = slots_[(number - 1) % slots_.size()].get();
            lock.unlock();

            wchar_t temporary[MAX_PATH]{};
            const bool created = GetTempFileNameW(options_.directory.c_str(), L"MMS", 0, temporary) != 0;
            DWORD error = created ? ERROR_SUCCESS : GetLastError();
            std::wstring path;
            if (created) {
                try {
                    path = FramePath(options_, number);
                    const auto hr = Encode(factory, temporary, pixels);
                    if (FAILED(hr)) error = static_cast<DWORD>(hr);
                } catch (...) {
                    error = ERROR_NOT_ENOUGH_MEMORY;
                }
            }

            // Encode independently, then publish a contiguous prefix only.
            // Keep the slot until publication so slow I/O also bounds the queue.
            lock.lock();
            changed_.wait(lock, [&] { return cancelled_ || published_ + 1 == number; });
            if (!cancelled_) {
                // Only this ordinal can advance published_. Do not stall the
                // producer on disk flushes while there are still free slots.
                lock.unlock();
                if (!error && !MoveFileExW(temporary, path.c_str(), MOVEFILE_WRITE_THROUGH))
                    error = GetLastError();
                if (!error)
                    runtime_log::Trace("DX12 image sequence saved output=%d size=%dx%d",
                        static_cast<int>(number - 1), options_.width, options_.height);
                lock.lock();
                if (!error) {
                    ++published_;
                    changed_.notify_all();
                    continue;
                }
                failure_ = {number, error};
                cancelled_ = true;
                changed_.notify_all();
            }
            lock.unlock();
            if (created) DeleteFileW(temporary);
            return;
        }
    }

    const Options options_;
    std::vector<std::unique_ptr<BYTE[]>> slots_;
    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::size_t ready_ = 0;
    std::uint64_t submitted_ = 0, claimed_ = 0, published_ = 0;
    bool closing_ = false, cancelled_ = false;
    Failure failure_;
};
#endif

} // namespace mikumikustudio::image_sequence::detail
