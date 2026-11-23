"""Verify ordinary accessory deletion, optional slot reuse, and PMM recovery."""

import argparse
import ctypes as c
from ctypes import wintypes as w
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import traceback

from run_accessory_motion_probe import AccessoryEditor
from run_accessory_author_probe import SELECTION, SIGNED
from run_camera_motion_write_probe import digest, isolated_env
from run_negative_environment_author_probe import BASE, POSITIVE, pmm_records


class DeleteEditor(AccessoryEditor):
    probe_class = 'MMSAccessoryDeleteProbe'

    def __init__(self, process):
        super().__init__(process)
        self.api.GetMenu.argtypes = [w.HWND]
        self.api.GetMenu.restype = w.HMENU
        self.api.GetMenuState.argtypes = [w.HMENU, w.UINT, w.UINT]
        self.api.GetMenuState.restype = w.UINT

    def combo(self, main, control, message, row=0):
        widget = self.api.GetDlgItem(main, control)
        if not widget:
            raise RuntimeError(f'missing combo {control}')
        return self.send(widget, message, row)

    def select(self, main, control, row):
        if self.combo(main, control, 0x14e, row) != row:
            raise RuntimeError(f'could not select combo {control} row {row}')

    def accessory_order_available(self, main):
        state = self.api.GetMenuState(self.api.GetMenu(main), 249, 0)
        if state == 0xffffffff:
            raise RuntimeError('accessory order command is missing')
        return not state & 3

    def confirm_delete(self, main, answer):
        self.post(main, 0x111, 473, self.api.GetDlgItem(main, 473))
        dialog = self.wait(lambda: next((hwnd for hwnd, kind, _ in self.windows()
                    if kind == '#32770' and self.api.IsWindowVisible(hwnd)
                    and self.api.GetDlgItem(hwnd, 1) and self.api.GetDlgItem(hwnd, 2)), None),
                    'ordinary accessory delete confirmation')
        label = self.api.GetDlgItem(dialog, 0xffff)
        text = c.create_unicode_buffer(1024)
        if not label or not self.send(label, 0x0d, len(text), c.addressof(text)):
            raise RuntimeError('missing deletion confirmation text')
        if not any(marker in text.value for marker in ('可以撤销', '元に戻せます', 'can undo')):
            raise RuntimeError(f'missing undo notice in accessory confirmation: {text.value}')
        self.post(dialog, 0x111, answer)
        self.wait(lambda: not self.api.IsWindow(dialog), 'accessory confirmation closed')

    def save_project(self, main, path):
        self.post(main, 0x111, 208)
        edit, button = self.wait(self.file_dialog, 'ordinary File Save As')
        value = c.create_unicode_buffer(str(path))
        if not self.send(edit, 0xc, 0, c.addressof(value)):
            raise RuntimeError('Save As did not accept the project file name')
        self.post(button, 0xf5)
        self.wait(lambda: not self.api.IsWindow(button) and path.is_file(),
                  'ordinary Save As completed')

    def import_accessory(self, main, path):
        self.post(main, 0x111, 472, self.api.GetDlgItem(main, 472))
        edit, button = self.wait(self.file_dialog, 'ordinary accessory load dialog')
        value = c.create_unicode_buffer(str(path))
        if not self.send(edit, 0xc, 0, c.addressof(value)):
            raise RuntimeError('accessory load dialog did not accept the file name')
        self.post(button, 0xf5)
        self.wait(lambda: not self.api.IsWindow(button), 'ordinary accessory load dialog closed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('install', 'probe', 'fixture', 'out'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--native-dx12', action='store_true')
    parser.add_argument('--plugin-delete', action='store_true', help='Use the scene editing service for deletion')
    parser.add_argument('--plugin-import', action='store_true', help='Use the scene editing service for the replacement')
    parser.add_argument('--expected-host-sha256')
    parser.add_argument('--replacement-format', choices=('x', 'vac', 'obj', 'fbx', 'abc'),
                        help='Import a replacement into the slot vacated by deletion')
    parser.add_argument('--replacement-source', type=Path, help='Fixture for a dynamic FBX or Alembic replacement')
    parser.add_argument('--replacement-drop', action='store_true',
                        help='Drop the replacement onto the editor window')
    args = parser.parse_args()
    if args.replacement_drop and not args.replacement_format:
        parser.error('--replacement-drop requires --replacement-format')
    if args.plugin_import and (not args.replacement_format or args.replacement_drop):
        parser.error('--plugin-import requires --replacement-format and cannot use --replacement-drop')
    if args.replacement_format in ('fbx', 'abc') and not (args.replacement_source and args.replacement_source.is_file()):
        parser.error('dynamic replacement requires an existing --replacement-source')
    exe = args.install / 'MikuMikuStudio.exe'
    support = tuple(args.install / name for name in ('MMDFacade.dll', 'MMHack.dll'))
    fixture = args.fixture.resolve()
    assets = (fixture, fixture.with_name('accessory-parent-rig.pmx'), fixture.with_name('triangle.x'))
    for path in (exe, args.probe, *support, *assets):
        if not path.is_file():
            parser.error(f'missing test input {path}')
    sha = digest(exe)
    if args.expected_host_sha256 and args.expected_host_sha256.lower() != sha:
        parser.error(f'unexpected Release executable SHA-256 {sha}')

    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='accessory-delete-', dir=args.out.resolve()))
    print(case, flush=True)
    host = Path(shutil.copy2(exe, case))
    if digest(host) != sha:
        raise RuntimeError('Release host changed during copy')
    for path in (*support, *assets):
        shutil.copy2(path, case)
    package = case / 'PLUGINS/AccessoryDeleteProbe'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package))
    (case / 'data').mkdir()
    original = case / fixture.name
    records = pmm_records(original)
    if any(key not in records for key in (BASE, SELECTION, SIGNED, POSITIVE)):
        raise RuntimeError('fixture must have registered and authored data on both sides of zero')
    trace = case / 'host.log'
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    argv = [str(host)] if args.native_dx12 else [str(host), '--dx9']
    argv.append(str(original))
    report = {'passed': False, 'hostSha256': sha, 'probeSha256': digest(plugin), 'steps': []}
    report['deletionEntry'] = 'mms.scene.edit scheduled UI task' if args.plugin_delete else 'accessory delete button'
    replacement = None
    saved_replacement = None
    if args.replacement_format:
        stem = 'replacement-附件' if args.plugin_import and args.replacement_format == 'obj' else 'replacement'
        replacement = case / f'{stem}.{args.replacement_format}'
        if args.replacement_format in ('x', 'vac'):
            mesh = replacement.with_suffix('.x')
            shutil.copy2(case / 'triangle.x', mesh)
            if args.replacement_format == 'vac':
                replacement.write_text('Replacement\nreplacement.x\n1\n0,0,0\n0,0,0\n',
                                       encoding='ascii')
        elif args.replacement_format == 'obj':
            replacement.write_text('o Replacement\nv 0 0 0\nv 2 0 0\nv 0 2 0\n'
                                   'vn 0 0 1\nf 1//1 2//1 3//1\n', encoding='ascii')
        else:
            shutil.copy2(args.replacement_source, replacement)
        report['replacementFormat'] = args.replacement_format
        report['replacementSha256'] = digest(replacement)
        report['replacementEntry'] = 'WM_DROPFILES' if args.replacement_drop else 'accessory load dialog'
        if args.plugin_import:
            report['replacementEntry'] = 'mms.scene.edit scheduled UI task'
            report['replacementName'] = replacement.name
            (case / 'invalid.x').write_bytes(b'invalid X fixture\n')
        if args.replacement_drop or args.plugin_import:
            env['MMS_TEST_ACCESSORY_DROP_PATH'] = str(replacement)
    process = subprocess.Popen(argv, cwd=case, env=env)
    editor = DeleteEditor(process)

    def verify(stage, description):
        editor.wait(lambda: editor.verify(probe, stage), description)
        report['steps'].append(description)

    def project(name):
        return next((hwnd for hwnd, kind, title in editor.windows()
                     if kind == 'Polygon Movie Maker' and name in title), None)

    def check_lists(count, expected_scope=None):
        def list_counts():
            return editor.combo(window, 471, 0x146), editor.combo(window, 434, 0x146)
        expected = (count, count + 4 if expected_scope is None else expected_scope)
        try:
            editor.wait(lambda: list_counts() == expected, 'refresh both accessory lists', timeout=8)
        except RuntimeError as error:
            raise RuntimeError(f'{error}; accessory list counts {list_counts()} != {expected}') from error

    def require_unchanged_playhead():
        field = editor.api.GetDlgItem(window, 0x1a1)
        text = c.create_unicode_buffer(32)
        if not field or not editor.send(field, 0x0d, len(text), c.addressof(text)) or text.value.strip() != '-6':
            raise RuntimeError('accessory history unexpectedly changed the negative playhead')

    def check_restored_controls():
        if editor.combo(window, 471, 0x147) != 0 or editor.combo(window, 434, 0x147) != 4:
            raise RuntimeError('Undo did not restore accessory selection and timeline scope')
        if not editor.api.IsWindowEnabled(editor.api.GetDlgItem(window, 473)) or not editor.accessory_order_available(window):
            raise RuntimeError('Undo did not re-enable the accessory deletion and order controls')

    def check_imported_selection():
        if editor.combo(window, 471, 0x147) != 0:
            raise RuntimeError('the imported or restored replacement was not selected')
        require_unchanged_playhead()

    try:
        window = editor.wait(lambda: project(original.name), 'ordinary signed PMM startup')
        editor.api.SetWindowPos(window, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover accessory removal probe')
        if args.native_dx12:
            editor.wait(lambda: trace.is_file() and 'DX12 viewport presented first frame' in
                        trace.read_text(encoding='utf-8', errors='replace'), 'native DX12 presented a frame')
        verify(1, 'capture the initial object, parent, and signed authored motion')
        editor.select(window, 436, 0)
        editor.send(window, 0x111, (1 << 16) | 436, editor.api.GetDlgItem(window, 436))
        editor.seek(window, -6)
        initial_scope = editor.combo(window, 434, 0x146)
        check_lists(1, initial_scope)
        editor.select(window, 471, 0)
        editor.select(window, 434, 4)
        editor.confirm_delete(window, 2)
        check_lists(1, initial_scope)
        verify(2, 'cancellation preserves the object and emits no removal event')
        if editor.api.IsWindowEnabled(editor.api.GetDlgItem(window, 400)):
            raise RuntimeError('cancelled deletion created history')

        if args.plugin_delete:
            verify(14, 'reject direct window and background edits and schedule the native plugin task')
            verify(15, 'reject invalid IDs and model references and commit one accessory deletion')
        else:
            editor.confirm_delete(window, 1)
        check_lists(0)
        verify(3, 'delete removes the object from the public scene and emits its former object reference')
        require_unchanged_playhead()
        if editor.api.IsWindowEnabled(editor.api.GetDlgItem(window, 473)):
            raise RuntimeError('Delete accessory remains enabled after the last accessory is removed')
        if editor.accessory_order_available(window):
            raise RuntimeError('accessory order menu remains enabled after deleting the last accessory')

        if replacement:
            if args.plugin_import:
                verify(17, 'reject direct window and background imports and schedule the native plugin task')
                verify(15, 'reject malformed paths, unsupported formats, missing files and corrupt geometry before importing')
            elif args.replacement_drop:
                status = editor.send(probe, 0x8075, window)
                if status:
                    raise RuntimeError(f'same-process accessory drop delivery failed: status {status}')
            else:
                editor.import_accessory(window, replacement)
            check_lists(1)
            verify(8, 'import replacement B with a new identity and clean motion in the empty slot')
            check_imported_selection()
            editor.undo_redo(window, 400)
            check_lists(0)
            verify(9, 'first Undo removes B and emits its exact pre-removal identity')
            editor.undo_redo(window, 400)
            check_lists(1)
            verify(10, 'second Undo restores A with its original authored keys, parent and logical identity')
            check_restored_controls()
            replacement_source = replacement.read_bytes()
            replacement.write_bytes(b'invalid replacement source after Undo\n')
            report['replacementUnavailableSha256'] = digest(replacement)
            editor.undo_redo(window, 401)
            check_lists(0)
            verify(11, 'first Redo removes the restored generation of A')
            editor.undo_redo(window, 401)
            check_lists(1)
            verify(12, 'second Redo restores B from history despite the invalid on-disk source')
            check_imported_selection()
            if args.plugin_import:
                saved_replacement = case / 'plugin-import-restored.pmm'
                editor.save_project(window, saved_replacement)
                if args.replacement_format == 'abc':
                    caches = list(case.glob(f'{saved_replacement.stem}.*.mdsmesh.abc'))
                    if len(caches) != 1 or not caches[0].stat().st_size:
                        raise RuntimeError('saved Alembic import is missing its PMM cache')
                    report['savedAlembicCacheSha256'] = digest(caches[0])
                else:
                    replacement.write_bytes(replacement_source)
            editor.undo_redo(window, 400)
            check_lists(0)
            verify(13, 'Undo removes the restored generation of B')
            editor.undo_redo(window, 400)
            check_lists(1)
            verify(10, 'Undo restores A again with the original authoring and marks')
            check_restored_controls()
        else:
            editor.send(window, 0x111, 452, editor.api.GetDlgItem(window, 452))
            editor.undo_redo(window, 400)
            check_lists(0)
            verify(3, 'Undo first reverses the newer private camera registration')
            editor.undo_redo(window, 400)
            check_lists(1)
            verify(4, 'one additional Undo restores the same accessory, parents, and signed motion')
            check_restored_controls()

            editor.undo_redo(window, 401)
            check_lists(0)
            verify(5, 'Redo removes the restored generation and fires exactly one new removal event')
            editor.undo_redo(window, 400)
            check_lists(1)
            verify(6, 'Undo after Redo restores the original authoring and selection marks')
        if args.plugin_delete:
            verify(16, 'schedule a deletion with the original generation after restoring the same logical accessory')
            verify(15, 'reject the retired generation and keep the restored accessory')
            check_lists(1)
        require_unchanged_playhead()

        saved = case / 'accessory-delete-restored.pmm'
        editor.save_project(window, saved)
        saved_records = pmm_records(saved)
        for key in (BASE, SELECTION, SIGNED, POSITIVE):
            if saved_records.get(key) != records[key]:
                raise RuntimeError(f'PMM changed restored accessory record {key.decode()}')
        report['restoredPmmSha256'] = digest(saved)
        editor.open(window, saved)
        editor.wait(lambda: project(saved.name), 'reopen saved accessory')
        verify(7, 'PMM reopening preserves accessory identity, parents, and sampled authoring')
        editor.wait(lambda: editor.combo(window, 471, 0x146) == 1, 'restore the reopened accessory list')
        require_unchanged_playhead()
        if saved_replacement:
            editor.open(window, saved_replacement)
            editor.wait(lambda: project(saved_replacement.name), 'reopen the imported accessory project')
            verify(18, 'PMM reopening preserves the imported accessory ID and creates a fresh runtime generation')
        editor.post(window, 0x10)
        report['exitCode'] = process.wait(timeout=25)
        if report['exitCode'] or digest(original) != digest(fixture):
            raise RuntimeError('test did not exit normally or changed its input PMM')
        report['passed'] = True
    except Exception as error:
        report.update(error=repr(error), traceback=traceback.format_exc(), windows=editor.windows())
    finally:
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=10)
        (case / 'verification.json').write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n',
                                                encoding='utf-8')
        print(json.dumps(report, ensure_ascii=False), flush=True)
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
