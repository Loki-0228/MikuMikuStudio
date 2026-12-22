"""Exercise media_render_tests and decode all frames with FFmpeg and NumPy.

From MMS-ABI after building media_render_tests and encoded_timeline_probe:
python tests/verify_encoded_timeline.py build/modern/tests/media/Release/MikuMikuDance.exe build/pipeline-check/win-video-run --probe build/modern/tests/media/probe/Release/encoded_timeline_probe.dll
The work directory must be new. Omit --probe for the DX9-only run.
"""
import argparse
from fractions import Fraction
import json
import math
import os
from pathlib import Path
import shutil
import subprocess

import numpy as np


def export(host, root, probe):
    plugins = root / "plugins"
    plugins.mkdir(parents=True)
    binary = root / "MikuMikuDance.exe"
    shutil.copyfile(host, binary)
    if probe:
        shutil.copyfile(probe, plugins / "encoded_timeline_probe.dll")
    mode = "--encoded-timeline-dx12" if probe else "--encoded-timeline"
    env = dict(os.environ, MMS_PLUGIN_TEST_DIR=str(plugins), MIKUMIKUSTUDIO_TRACE_FILE=str(root / "trace.log"))
    with (root / "host.log").open("wb") as log:
        subprocess.run([binary, root / "clips", mode], cwd=root, env=env, stdout=log,
                       stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW,
                       check=True, timeout=180)


def verify(path, fps, native):
    def check(valid, detail):
        if not valid:
            raise AssertionError(f"{path}: {detail}")

    alpha = path.suffix == ".mov"
    info = json.loads(subprocess.check_output([
        "ffprobe", "-v", "error", "-show_entries",
        "stream=codec_name,pix_fmt,width,height,nb_frames,avg_frame_rate,time_base,duration_ts:"
        "frame=best_effort_timestamp", "-of", "json", path], timeout=30))
    stream, = info["streams"]
    encoding = ("png", "rgba") if alpha else ("h264", "yuv420p")
    check((stream["codec_name"], stream["pix_fmt"]) == encoding, "video codec or pixel format")
    check((stream["width"], stream["height"]) == (320, 240), "dimensions")
    check(Fraction(stream["avg_frame_rate"]) == fps and int(stream["nb_frames"]) == fps, "rate or count")
    tick = Fraction(stream["time_base"])
    check(abs(stream["duration_ts"] * tick - 1) <= tick, "inclusive frame range must last one second")
    pts = [frame["best_effort_timestamp"] * tick for frame in info["frames"]]
    check(len(pts) == fps and pts[0] == 0 and all(a < b for a, b in zip(pts, pts[1:])), "PTS sequence")
    check(all(abs(t - Fraction(i, fps)) <= tick for i, t in enumerate(pts)), "PTS drift")
    raw = subprocess.check_output([
        "ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", path, "-map", "0:v:0",
        "-fps_mode", "passthrough", "-pix_fmt", "rgba", "-f", "rawvideo", "pipe:1"], timeout=60)
    check(len(raw) == fps * 320 * 240 * 4, "decoded frame count")
    rgba = np.frombuffer(raw, np.uint8).reshape(fps, 240, 320, 4)
    red, green, blue, opacity = np.moveaxis(rgba, -1, 0)

    # The postprocess-only DLL writes a moving cyan square above the PMX.
    # A stale readback, a DX9 fallback or an upside-down frame misses it.
    marker = (red < 60) & (green > 190) & (blue > 190) & (opacity > 245)
    marker_count = marker.sum((1, 2))
    if native:
        check(np.all((marker_count > 224) & (marker_count < 288)), "postprocess marker coverage")
        mx = marker.sum(1) @ np.arange(320) / marker_count
        my = marker.sum(2) @ np.arange(240) / marker_count
        check(np.max(abs(mx - (15.5 + 4 * np.arange(fps)))) < 1 and np.max(abs(my - 15.5)) < 1,
              "wrong postprocess frame or image orientation")
    else:
        check(not marker.any(), "unexpected postprocess in the plugin-free export")

    if alpha:
        check(not rgba[:, 200:].any() and not rgba[:, 32:60].any(), "MOV background must be transparent")
        mask = opacity > 60
    else:
        check(np.all(opacity == 255) and rgba[:, 200:, :, :3].min() > 238, "MP4 white background")
        mask = red.astype(np.int16) - green > 32
    mask[:, :32] = False
    count = mask.sum((1, 2))
    check(np.all((count > 4600) & (count < 5300)), "PMX coverage")
    check(np.all(mask[:, 120:].sum((1, 2)) > 2 * mask[:, :120].sum((1, 2))), "triangle orientation")
    x = mask.sum(1) @ np.arange(320) / count
    y = mask.sum(2) @ np.arange(240) / count
    center = rgba[np.arange(fps), 135, np.rint(x).astype(int)].astype(np.int16)
    target = [255, 102, 102, 128] if alpha else [255, 179, 179, 255]
    check(np.max(abs(center - target)) <= (3 if alpha else 18), "straight alpha or white compositing")
    # Default camera looks at y=10, distance 45, vertical field of view 30
    # degrees. Root x goes from -10 to +10 in two seconds starting at frame 0.
    scale = 120 / (45 * math.tan(math.pi / 12))
    expected = 160 + scale * 10 * (np.arange(fps) / fps - .5)
    error = max(np.max(abs(x - expected)), np.max(abs(y - (120 + scale * 5 / 3))))
    check(error < 1 and np.all(np.diff(x) > 0), f"stale or mistimed PMX sample, error={error:.3f}px")
    print(f"PASS {path.parent.parent.name} {path.name} frames={fps} duration={float(stream['duration_ts'] * tick):.6f}s "
          f"center_alpha={center[0, 3]} marker_frames={np.count_nonzero(marker_count)} max_error={error:.3f}px")
    return np.column_stack((x, y))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", type=Path)
    parser.add_argument("work", type=Path)
    parser.add_argument("--probe", type=Path)
    args = parser.parse_args()
    if not all(shutil.which(tool) for tool in ("ffprobe", "ffmpeg")):
        parser.error("ffprobe and ffmpeg must be on PATH")
    work = args.work.resolve()
    work.mkdir(parents=True)
    positions = {}
    total = 0
    for name, probe in [("dx9", None)] + ([("dx12", args.probe)] if args.probe else []):
        root = work / name
        export(args.host, root, probe)
        for fps in (24, 30, 60):
            for ext in ("mov", "mp4"):
                data = verify(root / "clips" / f"timeline-{fps}.{ext}", fps, probe is not None)
                total += len(data)
                for i, point in enumerate(data):
                    positions.setdefault(Fraction(i, fps), []).append(point)
    drift = max(np.ptp(points, axis=0).max() for points in positions.values())
    if drift >= 1:
        raise AssertionError(f"same timestamp moved by {drift:.3f} pixels across outputs")
    print(f"PASS decoded={total} distinct_times={len(positions)} max_same_time_delta={drift:.3f}px")


if __name__ == "__main__":
    main()
