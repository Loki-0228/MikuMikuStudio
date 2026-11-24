"""Run model deletion and GPU readback on a separate non-input desktop."""
import argparse
from pathlib import Path
import shutil
import sys
import tempfile

from run_camera_motion_write_probe import isolated_env
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import private_desktop, gui_test_host
from mme_display_fixtures import fixture


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('host', type=Path, help='scene_lifecycle_tests.exe')
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix='delete-confirm-', dir=args.output)).resolve()
    exe = Path(shutil.copy2(args.host, root))
    model = root / 'model.pmx'
    model.write_bytes(fixture(material_color=(0, 0, 1)))
    log = root / 'probe.log'
    with private_desktop() as desktop:
        command = [str(exe), str(model), '1', '--delete-prompt-view', '--test-desktop=' + desktop]
        with gui_test_host(command, root, desktop, isolated_env(root), log, allow_windowless_exit=True) as child:
            status = child.wait(60)
    print(log)
    return 0 if status == 0 and 'PASS model delete prompt viewport and undo' in log.read_text(errors='replace') else 1


if __name__ == '__main__':
    raise SystemExit(main())
