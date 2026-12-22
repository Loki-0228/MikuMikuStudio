#include "mikumikustudio/core_scene.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "core/module_step.hpp"
#include "core/solver_module.hpp"
#ifdef MMS_VULKAN_COMPUTE
#include "vulkan/skinning.hpp"
#endif
#ifdef MMS_IMAGE_OUTPUT
#include "core/image_exr.hpp"
#ifdef MMS_VULKAN_OFFSCREEN
#include "vulkan/render_job.hpp"
#elif defined(MMS_METAL_OFFSCREEN)
#include "metal/render_job.hpp"
#endif
#include "mikumikustudio/camera_projection.hpp"
#include <optional>
#include <set>
#endif

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <type_traits>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using namespace mikumikustudio;
namespace fs = std::filesystem;

constexpr std::string_view indexToken = "{index}";
#ifdef MMS_IMAGE_OUTPUT
constexpr auto program = "mms_render";
#elif defined(MMS_VULKAN_COMPUTE)
constexpr auto program = "mms_compute";
#else
constexpr auto program = "mms_core";
#endif
constexpr auto usage =
    " MODEL.pmx [--motion MODEL.vmd] [--frame N]... [--physics HZ] [--obj PATH]\n"
#ifdef MMS_IMAGE_OUTPUT
    "  --image PATH writes premultiplied RGBA and opaque depth Z to EXR instead of OBJ.\n"
    "  --size WxH (640x480), --focus X Y Z (0 10 0), --distance D (45), --fov DEG (30),\n"
    "  --yaw DEG, --pitch DEG, --roll DEG (all zero), --orthographic.\n"
    "  --camera CAMERA.vmd replaces the manual camera settings, sampling the same frame.\n"
    "  Draws unlit PMX diffuse colors without textures. Multiple images require {index}.\n"
#endif
#ifdef MMS_VULKAN_COMPUTE
    "  --device NAME selects a Vulkan device by exact name. --allow-software permits a CPU driver.\n"
#endif
    "  Repeat --frame to sample in order, at 30 author frames per second (default 0).\n"
    "  --physics enables fixed-step simulation from zero and requires nonnegative frames.\n"
    "  --solver ABS_PATH --solver-id ID explicitly selects a native rigid solver with --physics.\n"
    "  The solver accepts 1 to 1000 Hz, rigid PMX scenes and joint types 0 and 1.\n"
    "  --obj exports MMD left-handed positions, normals, original winding and base UVs.\n"
    "  For multiple samples use a filename such as 'pose-{index}.obj' (zero-based).\n"
    "  Completed files replace existing regular outputs. Input limit is 512 MiB per file.\n";

struct Options {
#ifdef MMS_VULKAN_COMPUTE
    std::string device;
    bool allowSoftware = false;
#endif
#ifdef MMS_IMAGE_OUTPUT
    bool image = false;
    std::uint32_t width = 640, height = 480;
    core::CameraPose camera;
    std::string cameraFile;
#endif
    std::string model, motion, output, solver, solverId;
    std::vector<double> frames;
    unsigned rate = 0;
};

template<class T>
T Number(std::string_view text) {
    T value{};
    if constexpr (std::is_floating_point_v<T>) {
        // Some target libc++ versions only expose integer from_chars.
        std::istringstream input{std::string(text)};
        input.imbue(std::locale::classic());
        if (!text.empty() && text.front() != '+' && (input >> std::noskipws >> value) &&
            input.eof() && std::isfinite(value)) return value;
    } else {
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec == std::errc{} && parsed.ptr == end) return value;
    }
    throw std::invalid_argument("invalid number: " + std::string(text));
}

Options Parse(int argc, char** argv) {
    Options options;
#ifdef MMS_IMAGE_OUTPUT
    std::set<std::string_view> viewOptions;
#endif
    bool positional = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view option = argv[i];
        if (!positional && option == "--") {
            positional = true;
#ifdef MMS_VULKAN_COMPUTE
        } else if (!positional && option == "--allow-software" && !options.allowSoftware) {
            options.allowSoftware = true;
#endif
#ifdef MMS_IMAGE_OUTPUT
        } else if (!positional && option == "--orthographic" && viewOptions.insert(option).second) {
            options.camera.orthographic = true;
#endif
        } else if (positional || option.substr(0, 1) != "-") {
            if (!options.model.empty() || option.empty())
                throw std::invalid_argument("expected one PMX model");
            options.model = option;
        } else {
            if (++i >= argc || !*argv[i])
                throw std::invalid_argument("missing value for " + std::string(option));
            if (option == "--motion" && options.motion.empty()) options.motion = argv[i];
#ifdef MMS_VULKAN_COMPUTE
            else if (option == "--device" && options.device.empty()) options.device = argv[i];
#endif
#ifdef MMS_IMAGE_OUTPUT
            else if (option == "--image" && options.output.empty()) {
                options.output = argv[i];
                options.image = true;
            } else if (option == "--camera" && options.cameraFile.empty()) {
                options.cameraFile = argv[i];
            } else if (option == "--size" && viewOptions.insert(option).second) {
                const std::string_view size = argv[i];
                auto x = size.find('x');
                if (x == size.npos) throw std::invalid_argument("expected WxH");
                options.width = Number<std::uint32_t>(size.substr(0, x));
                options.height = Number<std::uint32_t>(size.substr(x + 1));
                if (!options.width || !options.height ||
                    std::uint64_t(options.width) * options.height > 33554432)
                    throw std::invalid_argument("expected 1 to 33554432 pixels");
            } else if (option == "--focus" && viewOptions.insert(option).second) {
                if (argc - i < 3) throw std::invalid_argument("expected --focus X Y Z");
                options.camera.focus = {Number<float>(argv[i]), Number<float>(argv[i+1]), Number<float>(argv[i+2])};
                i += 2;
            } else if ((option == "--yaw" || option == "--pitch" || option == "--roll" ||
                        option == "--distance" || option == "--fov") && viewOptions.insert(option).second) {
                const float value = Number<float>(argv[i]);
                if (option == "--yaw") options.camera.yaw = camera_projection::FovRadians(value);
                if (option == "--pitch") options.camera.pitch = camera_projection::FovRadians(value);
                if (option == "--roll") options.camera.roll = camera_projection::FovRadians(value);
                if (option == "--distance") options.camera.distance = -value;
                if (option == "--fov") options.camera.fov = value;
            }
#endif
            else if (option == "--obj" && options.output.empty()) options.output = argv[i];
            else if (option == "--solver" && options.solver.empty()) options.solver = argv[i];
            else if (option == "--solver-id" && options.solverId.empty()) options.solverId = argv[i];
            else if (option == "--frame") {
                const auto frame = Number<double>(argv[i]);
                if (!std::isfinite(frame) || frame < frame_limits::minimum || frame > frame_limits::maximum)
                    throw std::invalid_argument("frame out of range");
                options.frames.push_back(frame);
            } else if (option == "--physics" && !options.rate) {
                options.rate = Number<unsigned>(argv[i]);
                if (!options.rate || options.rate > unsigned(std::numeric_limits<int>::max()))
                    throw std::invalid_argument("expected positive integer Hz");
            } else throw std::invalid_argument("unknown or repeated option: " + std::string(option));
        }
    }
    if (options.model.empty()) throw std::invalid_argument("missing PMX model");
    if (options.solver.empty() != options.solverId.empty())
        throw std::invalid_argument("--solver and --solver-id must be used together");
    if (!options.solver.empty() && (!options.rate || options.rate > 1000 || !fs::path(options.solver).is_absolute()))
        throw std::invalid_argument("--solver requires an absolute path and --physics 1 to 1000");
    if (options.frames.empty()) options.frames.push_back(0.0);
    if (options.rate && *std::min_element(options.frames.begin(), options.frames.end()) < 0)
        throw std::invalid_argument("physics cannot start before frame zero");
#ifdef MMS_IMAGE_OUTPUT
    if ((!viewOptions.empty() || !options.cameraFile.empty()) && !options.image)
        throw std::invalid_argument("camera and size require --image");
    if (!options.cameraFile.empty() && viewOptions.size() > viewOptions.count("--size"))
        throw std::invalid_argument("manual camera settings conflict with --camera");
    const auto& c = options.camera;
    if (!std::isfinite(c.yaw) || !std::isfinite(c.pitch) || !std::isfinite(c.roll) ||
        !std::isfinite(c.distance) || c.distance >= 0 || !(c.fov > 0 && c.fov < 180) ||
        !std::all_of(c.focus.begin(), c.focus.end(), [](float n) { return std::isfinite(n); }) ||
        (c.orthographic && viewOptions.count("--fov")))
        throw std::invalid_argument("invalid or conflicting camera settings");
#endif
    if (!options.output.empty() && options.frames.size() > 1 &&
        fs::path(options.output).filename().string().find(indexToken) == std::string::npos)
        throw std::invalid_argument("multiple samples require {index} in the output filename");
    return options;
}

core::Bytes Read(const std::string& path) {
    struct Input {
        int fd;
        ~Input() { if (fd >= 0) close(fd); }
    } file{open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)};
    struct stat info{};
    if (file.fd < 0 || fstat(file.fd, &info))
        throw std::system_error(errno, std::generic_category(), path);
    if (!S_ISREG(info.st_mode) || info.st_size <= 0 || info.st_size > 512 * 1024 * 1024)
        throw std::runtime_error(path + ": expected a nonempty regular file up to 512 MiB");
    core::Bytes bytes(static_cast<std::size_t>(info.st_size));
    for (std::size_t offset = 0; offset < bytes.size();) {
        const auto n = read(file.fd, bytes.data() + offset, bytes.size() - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) throw std::system_error(errno, std::generic_category(), path);
        if (!n) throw std::runtime_error(path + ": unexpected end of file");
        offset += static_cast<std::size_t>(n);
    }
    return bytes;
}

fs::path OutputPath(const Options& options, std::size_t sample) {
    const fs::path path(options.output);
    auto name = path.filename().string();
    const auto token = name.find(indexToken);
    if (token != std::string::npos) name.replace(token, indexToken.size(), std::to_string(sample));
    const auto target = path.parent_path() / name;
    const auto status = fs::symlink_status(target);
    if (fs::exists(status) && (!fs::is_regular_file(status) || fs::equivalent(target, options.model) ||
                               (!options.motion.empty() && fs::equivalent(target, options.motion)) ||
#ifdef MMS_IMAGE_OUTPUT
                               (!options.cameraFile.empty() && fs::equivalent(target, options.cameraFile)) ||
#endif
                               (!options.solver.empty() && fs::equivalent(target, options.solver))))
        throw std::runtime_error("refusing to replace input or non-regular file: " + target.string());
    return target;
}

// Only delay interrupts while a staging file needs cleanup. During lengthy
// simulation the process retains normal shell signal handling.
volatile std::sig_atomic_t interrupted = 0;
void Interrupt(int) { interrupted = 1; }

template<class Encode>
void Publish(const fs::path& target, Encode encode) {
    struct WriteSignals {
        using Handler = void (*)(int);
        Handler previousInt = std::signal(SIGINT, Interrupt);
        Handler previousTerm = std::signal(SIGTERM, Interrupt);
        ~WriteSignals() {
            if (previousInt != SIG_ERR) std::signal(SIGINT, previousInt);
            if (previousTerm != SIG_ERR) std::signal(SIGTERM, previousTerm);
        }
    } signals;
    // Publish only complete frames. Keep the staging file on the same filesystem.
    struct Staging {
        std::string path;
        std::FILE* out = nullptr;
        ~Staging() {
            if (out) std::fclose(out);
            if (!path.empty()) unlink(path.c_str());
        }
    } tmp{(target.parent_path() / ".mms-core-XXXXXX").string()};
    const int fd = mkstemp(tmp.path.data());
    if (fd < 0) {
        tmp.path.clear();
        throw std::system_error(errno, std::generic_category(), target.string());
    }
    tmp.out = fdopen(fd, "wb");
    if (!tmp.out) {
        const int code = errno;
        close(fd);
        throw std::system_error(code, std::generic_category(), target.string());
    }
    encode(tmp.out);
    if (std::fflush(tmp.out) || std::ferror(tmp.out) || fsync(fd))
        throw std::system_error(errno, std::generic_category(), target.string());
    const int result = std::fclose(tmp.out);
    tmp.out = nullptr;
    if (interrupted) throw std::runtime_error("export cancelled");
    if (result || std::rename(tmp.path.c_str(), target.c_str()))
        throw std::system_error(errno, std::generic_category(), target.string());
    tmp.path.clear();
}

void WriteObj(std::FILE* out, const core::Model& model, const core::Pose& pose, double frame) {
    auto write = [&](const char* format, auto... values) {
        if (interrupted) throw std::runtime_error("OBJ export cancelled");
        if (std::fprintf(out, format, values...) < 0)
            throw std::system_error(errno, std::generic_category(), "write OBJ");
    };
    write("# MMD left-handed, Y up, original PMX winding and base UVs, frame %.17g\n", frame);
    for (const auto& p : pose.positions) write("v %.9g %.9g %.9g\n", p[0], p[1], p[2]);
    for (const auto& v : model.vertices) write("vt %.9g %.9g\n", v.uv[0], v.uv[1]);
    for (const auto& n : pose.normals) write("vn %.9g %.9g %.9g\n", n[0], n[1], n[2]);
    for (std::size_t i = 0; i < model.indices.size(); i += 3) {
        const unsigned a = model.indices[i] + 1;
        const unsigned b = model.indices[i + 1] + 1;
        const unsigned c = model.indices[i + 2] + 1;
        write("f %u/%u/%u %u/%u/%u %u/%u/%u\n", a, a, a, b, b, b, c, c, c);
    }
}

void Run(const Options& options) {
    core::Model model;
    core::Motion motion;
    std::string error;
    if (!core::DecodePmx(Read(options.model), model, error))
        throw std::runtime_error(options.model + ": " + error);
    if (!options.motion.empty() && !core::DecodeVmd(Read(options.motion), motion, error))
        throw std::runtime_error(options.motion + ": " + error);
#ifdef MMS_IMAGE_OUTPUT
    core::CameraTrack track;
    if (!options.cameraFile.empty() && !core::DecodeCameraVmd(Read(options.cameraFile), track, error))
        throw std::runtime_error(options.cameraFile + ": " + error);
#endif
#ifdef MMS_VULKAN_COMPUTE
#ifdef MMS_VULKAN_OFFSCREEN
    vulkan::Skinning backend(options.device, options.allowSoftware, options.image);
    std::optional<vulkan::RenderJob> render;
    if (options.image) {
        render.emplace(backend.Device().View(), model, options.width, options.height);
        std::cout << "render=diffuse size=" << options.width << 'x' << options.height << " channels=RGBAZ\n";
    }
#else
    vulkan::Skinning backend(options.device, options.allowSoftware);
#endif
    auto* skinner = &backend;
    std::cout << "skinning=vulkan device=" << std::quoted(backend.Device().DeviceName())
              << " software=" << backend.Device().Software() << ' ' << backend.Device().DeviceInfo() << '\n';
#else
    core::VertexSkinner* skinner = nullptr;
#ifdef MMS_METAL_OFFSCREEN
    std::optional<metal::RenderJob> render;
    if (options.image) {
        render.emplace(model, options.width, options.height);
        std::cout << "render=diffuse size=" << options.width << 'x' << options.height << " channels=RGBAZ\n"
                  << "skinning=cpu graphics=metal device=" << std::quoted(render->DeviceName()) << '\n';
    }
#endif
#endif
    std::cout << "vertices=" << model.vertices.size() << " triangles=" << model.indices.size() / 3
              << " bones=" << model.bones.size() << " rigid_bodies=" << model.bodies.size()
              << " soft_bodies=" << model.softBodies.size()
              << " bone_tracks=" << motion.bones.size() << " morph_tracks=" << motion.morphs.size()
              << " ik_tracks=" << motion.ik.size() << " physics_hz=" << options.rate << '\n'
              << std::setprecision(17);

    std::size_t sample = 0;
    auto consume = [&](double frame, const core::Pose& pose) {
        try {
            const auto target = options.output.empty() ? fs::path{} : OutputPath(options, sample);
            const char* label = " obj=";
#ifdef MMS_IMAGE_OUTPUT
            if (render) {
                auto camera = options.camera;
                if (!options.cameraFile.empty() && !core::EvaluateCamera(track, frame, camera, error))
                    throw std::runtime_error(error);
                const auto image = render->Render(pose, camera);
                Publish(target, [&](std::FILE* out) { core::WriteExr(out, image); });
                label = " image=";
            } else
#endif
            if (!target.empty()) Publish(target, [&](std::FILE* out) { WriteObj(out, model, pose, frame); });
            std::cout << "sample=" << sample << " frame=" << frame;
            if (!pose.positions.empty()) {
                auto low = pose.positions.front(), high = low;
                for (const auto& v : pose.positions)
                    for (unsigned i = 0; i < 3; ++i) {
                        low[i] = std::min(low[i], v[i]);
                        high[i] = std::max(high[i], v[i]);
                    }
                std::cout << " min=" << low[0] << ',' << low[1] << ',' << low[2]
                          << " max=" << high[0] << ',' << high[1] << ',' << high[2];
            }
            if (!target.empty()) std::cout << label << target;
            std::cout << std::endl;
            if (!std::cout) throw std::runtime_error("cannot write sample summary");
            if (interrupted) throw std::runtime_error("sequence cancelled after export");
            ++sample;
            return true;
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    };
    if (!options.solver.empty()) {
        core::SolverModule module;
        if (const auto status = module.Open(options.solver, options.solverId, error))
            throw std::runtime_error(options.solver + ": " + error + " (" + std::to_string(status) + ")");
        std::cout << "solver=" << options.solverId << '\n';
        const bool ok = core::SimulateWithSolver(module, model, motion, options.frames, options.rate, consume, error, skinner);
        auto closed = module.Close();
        if (closed == MMS_E_BUSY) closed = module.Close();
        if (closed) {
            if (!error.empty()) error += ", ";
            error += "native solver close failed (" + std::to_string(closed) + ")";
        }
        if (!ok || closed) throw std::runtime_error(error);
    } else if (options.rate) {
        if (!core::SimulateSequence(model, motion, options.frames, options.rate, consume, error, skinner))
            throw std::runtime_error(error);
    } else {
        core::Pose pose;
        for (const auto frame : options.frames)
            if (!core::Evaluate(model, motion, frame, pose, error, skinner) || !consume(frame, pose))
                throw std::runtime_error(error);
    }
}
} // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << "Usage: " << program << usage;
        return 0;
    }
    // A file size limit must surface as a write error so staging is cleaned up.
    std::signal(SIGXFSZ, SIG_IGN);
    Run(Parse(argc, argv));
    return 0;
} catch (const std::invalid_argument& e) {
    std::cerr << program << ": " << e.what() << "\nUsage: " << program << usage;
    return 2;
} catch (const std::exception& e) {
    std::cerr << program << ": " << e.what() << '\n';
    return 1;
}
