"""Run model and accessory deletion and GPU readback on a separate non-input desktop."""
import argparse
from pathlib import Path
import shutil
import sys
import tempfile

from run_camera_motion_write_probe import isolated_env
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import private_desktop, gui_test_host
from mme_display_fixtures import fixture
from run_legacy_mme_probe import X_MESH


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('host', type=Path, help='scene_lifecycle_tests.exe')
    parser.add_argument('output', type=Path)
    parser.add_argument('--backend', choices=('dx9', 'dx12', 'dx9-readback'), default='dx9',
                        help='dx9-readback also checks occluded backbuffers on a private desktop')
    parser.add_argument('--warp', action='store_true', help='use the DX12 software adapter')
    args = parser.parse_args()
    if args.warp and args.backend != 'dx12':
        parser.error('--warp requires --backend dx12')
    args.output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix='delete-confirm-', dir=args.output)).resolve()
    mode = {'dx9': '--delete-prompt-view', 'dx12': '--dx12-delete-prompt-view',
            'dx9-readback': '--dx9-delete-prompt-readback'}[args.backend]
    for kind in ('model', 'accessory'):
        directory = root / kind
        directory.mkdir()
        if kind == 'model':
            source = directory / 'model.pmx'
            source.write_bytes(fixture(material_color=(0, 0, 1)))
        else:
            source = directory / 'accessory.x'
            source.write_text(X_MESH, encoding='ascii')
        env = isolated_env(directory)
        env.pop('MMS_TEST_DELETE_DX12_WARP', None)
        if args.warp:
            env['MMS_TEST_DELETE_DX12_WARP'] = '1'
        exe = Path(shutil.copy2(args.host, directory))
        log = directory / 'probe.log'
        print(log, flush=True)
        with private_desktop() as desktop:
            command = [str(exe), str(source), '1', mode, '--test-desktop=' + desktop]
            with gui_test_host(command, directory, desktop, env, log, allow_windowless_exit=True) as child:
                status = child.wait(120)
        check = 'delete prompt readback and undo' if args.backend == 'dx9-readback' else 'delete prompt viewport and undo'
        if status or f'PASS {kind} {check}' not in log.read_text(errors='replace'):
            return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
