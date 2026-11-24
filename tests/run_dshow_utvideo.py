"""Exercise the real DirectShow graph on a non-input desktop and decode each UtVideo AVI."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

from private_ui_desktop import private_desktop, gui_test_host


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="utvideo-yuv-", dir=args.output)).resolve()
    with private_desktop() as desktop, gui_test_host(
        [str(args.host.resolve()), str(root / "avi")], root, desktop, os.environ,
        root / "graph.log", allow_windowless_exit=True
    ) as child:
        status = child.wait(120)
    if status:
        raise RuntimeError(f"DirectShow test failed; see {root / 'graph.log'}")
    records = []
    for path in sorted((root / "avi").glob("*.avi")):
        stream = json.loads(subprocess.check_output([
            "ffprobe", "-v", "error", "-select_streams", "v:0", "-show_streams",
            "-of", "json", str(path)
        ]))["streams"][0]
        video = subprocess.check_output([
            "ffmpeg", "-v", "error", "-i", str(path), "-f", "rawvideo",
            "-pix_fmt", "rgba", "pipe:1"
        ])
        width, height = stream["width"], stream["height"]
        assert (width, height) == (128, 64) and len(video) == width * height * 4 * 3
        samples = []
        for frame in range(3):
            alpha = stream["codec_tag_string"] in ("ULRA", "UMRA", "UQRA")
            for y, expected in ((16, (255, 0, 0, 192 if alpha else 255)), (48, (0, 0, 255, 64 if alpha else 255))):
                offset = ((frame * height + y) * width + 16) * 4
                rgb = list(video[offset:offset + 4])
                if max(abs(actual - wanted) for actual, wanted in zip(rgb, expected)) > 5:
                    raise ValueError(f"{path.name}, frame {frame}, row {y}: expected {expected}, got {rgb}")
                samples.append(rgb)
        records.append(dict(file=path.name, codec=stream["codec_tag_string"], format=stream["pix_fmt"],
                            width=width, height=height, frames=3, samples=samples))
    if not records:
        raise RuntimeError("No UtVideo export found")
    report = root / "decoded.json"
    report.write_text(json.dumps(records, indent=2), encoding="utf-8")
    print(f"{len(records)} UtVideo encoders passed DirectShow export and decoding. {report}")


if __name__ == "__main__":
    main()
