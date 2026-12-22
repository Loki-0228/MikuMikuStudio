"""Verify native scene model import and shared host history in a normal launch."""

import argparse
from ctypes import wintypes
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile

from run_accessory_motion_probe import AccessoryEditor
from run_camera_motion_write_probe import digest, isolated_env
from run_geometry_probe import pmd
from run_signed_dependency_probe import DependencyEditor, write_rig
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop


class ModelImportEditor(DependencyEditor):
    probe_class = 'MMSModelImportProbe'
    probe = AccessoryEditor.probe


def expand_driver_mesh(path, history_mib):
    """Keep write_rig's skeleton, physics and triangle while exceeding the undo limit in vertices alone."""
    data = bytearray(path.read_bytes())
    if data[:4] != b'PMX ' or data[8:17] != bytes((8, 0, 0, 1, 1, 1, 1, 1, 1)):
        raise ValueError('Unexpected driver PMX header')
    offset = 17
    for _ in range(4):  # model names and comments
        offset += 4 + struct.unpack_from('<I', data, offset)[0]
    start = offset + 4
    end = start + 3 * struct.calcsize('<8fBBf')  # three BDEF1 vertices
    if struct.unpack_from('<I', data, offset)[0] != 3 or struct.unpack_from('<I3B', data, end) != (3, 0, 1, 2):
        raise ValueError('Unexpected driver PMX geometry')
    copies = 32768
    count = 3 * copies
    working_bytes = count * 188  # sizeof(mdl::PmxVertex) in subrecord_layout.hpp
    if working_bytes <= history_mib * 1024 * 1024:
        raise ValueError('Driver working mesh must exceed the history limit')
    data[11] = 4  # use 32-bit vertex indices and reference the last vertex
    data[offset:end + 7] = struct.pack('<I', count) + data[start:end] * copies + struct.pack('<4I', 3, 0, 1, count - 1)
    path.write_bytes(data)
    return {'vertexCount': count, 'workingVertexBytes': working_bytes, 'sourceSha256': digest(path)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('install', 'probe', 'out'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--entry', choices=('plugin', 'window', 'drop'), default='plugin')
    parser.add_argument('--dx12', action='store_true')
    parser.add_argument('--path-budget', action='store_true',
                        help='Exercise offline model replay with a PMX vertex table larger than a 16 MiB undo budget')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='model-import-', dir=args.out.resolve()))
    print(case, flush=True)
    for name in ('MikuMikuStudio.exe', 'MMDFacade.dll'):
        shutil.copy2(args.install / name, case)
    (case / 'data').mkdir()
    history_mib = 16 if args.path_budget else 256
    (case / 'data/settings.json').write_text(json.dumps({'schemaVersion': 1, 'sections': {
        'history': {'steps': 32, 'memoryMiB': history_mib}}}), encoding='utf-8')
    package = case / 'PLUGINS/ModelImportProbe'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package))
    model = case / 'external/UserFile/Model/模型.pmx'
    decoy = case / 'UserFile/Model' / model.name
    for path in (model, decoy):
        path.parent.mkdir(parents=True)
    decoy.write_bytes(b'invalid model at an alternate UserFile root')
    write_rig(model, follower=False, with_physics=True)
    large_mesh = expand_driver_mesh(model, history_mib) if args.path_budget else None
    replacement = case / 'Replacement.pmd'
    replacement.write_bytes(pmd())
    (case / 'color.bmp').write_bytes(struct.pack('<2sIHHI', b'BM', 58, 0, 0, 54) +
        struct.pack('<IIIHHIIIIII', 40, 1, 1, 1, 24, 0, 4, 0, 0, 0, 0) + bytes((0, 255, 0, 0)))
    for folder in (model.parent, case):
        (folder / 'invalid.pmx').write_bytes(b'invalid geometry\n')
    trace = case / 'host.log'
    host = case / 'MikuMikuStudio.exe'
    env = dict(isolated_env(case), MMS_TEST_MODEL_A=str(model), MMS_TEST_MODEL_B=str(replacement),
               MMS_TEST_DISABLE_IME='1', MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    report = {'passed': False, 'hostSha256': digest(host), 'probeSha256': digest(plugin), 'entry': args.entry,
              'renderer': 'dx12' if args.dx12 else 'dx9', 'historyMiB': history_mib, 'steps': []}
    if large_mesh:
        report['pathBudgetMesh'] = large_mesh
    try:
        with private_desktop() as desktop:
            command = [str(host), '--test-ui=isolated', '--test-desktop=' + desktop,
                       '--dx12' if args.dx12 else '--dx9']
            with gui_test_host(command, case, desktop, env, case / 'process.log') as process:
                report.update(desktop=process.actual_desktop, pid=process.pid)
                exercise_history(args, case, model, replacement, trace, process, report)
    except Exception as error:
        report.update(passed=False, error=repr(error))
    finally:
        (case / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
        print(json.dumps(report), flush=True)
    return 0 if report['passed'] else 1


def exercise_history(args, case, model, replacement, trace, process, report):
    editor = ModelImportEditor(process)
    editor.api.GetMenu.argtypes = [wintypes.HWND]
    editor.api.GetMenu.restype = wintypes.HMENU
    editor.api.GetMenuState.argtypes = [wintypes.HMENU, wintypes.UINT, wintypes.UINT]
    editor.api.GetMenuState.restype = wintypes.UINT

    def step(code, label):
        editor.wait(lambda: editor.verify(probe, code, allow_pending=True), label, timeout=20)
        report['steps'].append(label)

    def model_count(count, label):
        editor.wait_for_models(window, count, label)
        expected_row = 1 if count else 0
        if editor.send(editor.combo(window, 436), 0x147) != expected_row:
            raise RuntimeError(f'{label} did not refresh the edit selection')
        model_command = editor.api.GetMenuState(editor.api.GetMenu(window), 0xfd, 0)
        if model_command == 0xffffffff or bool(model_command & 3) == bool(count):
            raise RuntimeError(f'{label} did not refresh the model command state')

    try:
        window = editor.wait(lambda: next((hwnd for hwnd, kind, _ in editor.windows()
                                           if kind == 'Polygon Movie Maker'), None), 'ordinary empty startup')
        probe = editor.wait(editor.probe, 'discover native model import probe')
        step(3, 'ordinary empty scene before import')
        if args.entry == 'plugin':
            step(1, 'reject direct and background calls before queuing model import')
            step(2, 'reject malformed paths and bad assets without changing the output')
        elif args.entry == 'window':
            editor.load_model(window, model, 1)
        else:
            editor.verify(probe, 12, lparam=window)
        model_count(1, 'publish the imported PMX and edit selection')
        step(4, 'capture the selected path rather than the same-named UserFile decoy, plus mesh and physics')
        if args.dx12:
            editor.wait(lambda: trace.is_file() and 'DX12 viewport presented first frame' in
                        trace.read_text(encoding='utf-8', errors='replace'), 'native DX12 presents the imported scene')

        model_bytes = model.read_bytes()
        model.write_bytes(b'original PMX unavailable during history replay')
        editor.undo_redo(window, 400)
        model_count(0, 'undo the first import and restore camera mode')
        step(3, 'the removed model is absent and the frozen mesh remains readable')
        editor.undo_redo(window, 401)
        model_count(1, 'redo the first import and select the model again')
        step(5, 'redo restores the retained PMX, mesh and two rigid bodies with its source unavailable')

        step(11, 'queue removal of the restored PMX')
        step(2, 'remove the restored PMX in a separate history step')
        model_count(0, 'remove the first model')
        step(10, 'queue a PMD import into the vacated slot')
        step(2, 'import the PMD through the public interface')
        model_count(1, 'publish the PMD in the vacated slot')
        step(6, 'the PMD has a fresh logical identity and an independent mesh')
        replacement_bytes = replacement.read_bytes()
        replacement.write_bytes(b'replacement PMD unavailable during history replay')
        editor.undo_redo(window, 400)
        model_count(0, 'undo the replacement import first')
        step(9, 'undo emits the replacement model reference')
        editor.undo_redo(window, 400)
        model_count(1, 'undo the prior PMX removal')
        step(5, 'undo restores the original slot, logical model and rigid joint without rereading the file')
        editor.undo_redo(window, 401)
        model_count(0, 'redo the prior PMX removal')
        editor.undo_redo(window, 401)
        model_count(1, 'redo the replacement PMD import')
        step(7, 'redo uses the retained PMD although both source meshes are unavailable')
        model.write_bytes(model_bytes)
        replacement.write_bytes(replacement_bytes)
        project = case / 'import-restored.pmm'
        editor.save_as(window, project)
        editor.open(window, project)
        step(8, 'save and reopen the replacement with the same logical ID and a new generation')
        report['projectSha256'] = digest(project)
        editor.post(window, 0x10)
        # Wait for native window teardown on the isolated desktop as well as plugin shutdown.
        report['exitCode'] = process.wait(timeout=60)
        report['passed'] = report['exitCode'] == 0
    except Exception as error:
        report.update(error=repr(error), windows=editor.windows())


if __name__ == '__main__':
    raise SystemExit(main())
