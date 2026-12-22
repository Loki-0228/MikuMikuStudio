#include "render_job.hpp"

#include <mach-o/dyld.h>
#include <filesystem>
#include <stdexcept>

namespace mikumikustudio::metal {
namespace {
std::string LibraryPath() {
    std::uint32_t capacity = 1024;
    std::vector<char> path(capacity);
    if (_NSGetExecutablePath(path.data(), &capacity)) {
        path.resize(capacity);
        if (_NSGetExecutablePath(path.data(), &capacity))
            throw std::runtime_error("Cannot locate the Metal shader library");
    }
    return (std::filesystem::canonical(path.data()).parent_path() / "scene.metallib").string();
}
}

RenderJob::RenderJob(const core::Model& model, std::uint32_t width, std::uint32_t height)
    : mesh_(model, width, height), pass_(width, height, LibraryPath()) {}

} // namespace mikumikustudio::metal
