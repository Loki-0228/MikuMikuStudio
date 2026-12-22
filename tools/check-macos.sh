#!/bin/sh
# Run from a native Apple Silicon terminal. Keep module, CPU and Metal outputs separate.
set -eu
if [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
    echo "This check requires a native Apple Silicon macOS process." >&2
    exit 2
fi
cd "$(dirname "$0")/.."
root=$(pwd -P)
work="$root/build/macos-arm64"
plugin="$work/plugin"
cpu="$work/cpu"
metal="$work/metal"
jobs=${MMS_JOBS:-4}

configure() {
    source_dir=$1
    binary_dir=$2
    shift 2
    cmake -S "$source_dir" -B "$binary_dir" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_ARCHITECTURES=arm64 -DBUILD_TESTING=ON "$@"
}

check() {
    ctest --test-dir "$1" -C Release -R "$2" --no-tests=error --output-on-failure --output-junit results.xml
}

configure "$root/../Bullet3-MMS" "$plugin" -DMMS_SDK_DIR="$root/sdk/mms" \
    -DBULLET3_SOURCE_DIR="$root/third_party/bullet3"
cmake --build "$plugin" --config Release --parallel "$jobs" --target bullet3_mms_smoke \
    bullet3_thickness_collision_tests bullet3_initial_clearance_tests bullet3_hull_joint_optimization_tests
module="$plugin/Release/Bullet3/MmsBullet3.so"
lipo -verify_arch arm64 "$module"
nm -gU "$module" | grep ' _MMSPluginGetApi$'
check "$plugin" '^bullet3_'

configure "$root" "$cpu" -DMMS_MACOS_TARGET=cpu -DMMS_TEST_SOLVER_PLUGIN="$module"
cmake --build "$cpu" --config Release --parallel "$jobs" --target mms_core core_scene_tests \
    core_camera_tests core_physics_tests core_skeleton_tests core_soft_tests core_edge_tests \
    core_motion_edit_tests core_motion_export_tests core_solver_module_tests core_solver_scene_tests
check "$cpu" '^(core_.*|native_solver_module)$'
cmake --install "$cpu" --config Release --prefix "$cpu/run"
lipo -verify_arch arm64 "$cpu/run/bin/mms_core"
otool -L "$cpu/run/bin/mms_core" > "$cpu/dependencies.txt"
if grep -Ei 'Vulkan|Qt[0-9]|Metal.framework|AppKit.framework' "$cpu/dependencies.txt"; then
    echo "Unexpected CPU job dependency" >&2
    exit 1
fi

xcrun -sdk macosx --find metal
xcrun -sdk macosx --find metallib
configure "$root" "$metal" -DMMS_MACOS_TARGET=offscreen -DMMS_TEST_SOLVER_PLUGIN="$module"
cmake --build "$metal" --config Release --parallel "$jobs" --target mms_render_checks
check "$metal" '^(metal_.*|core_edge|core_camera|core_cli)$'
cmake --install "$metal" --config Release --prefix "$metal/run"
lipo -verify_arch arm64 "$metal/run/bin/mms_render"
otool -L "$metal/run/bin/mms_render" > "$metal/dependencies.txt"
test -s "$metal/run/bin/scene.metallib"
"$metal/run/bin/mms_render" "$metal/render-cli/sample.pmx" --size 99x73 --image "$metal/installed.exr"
echo "Native module, CPU and installed Metal job checks passed."
