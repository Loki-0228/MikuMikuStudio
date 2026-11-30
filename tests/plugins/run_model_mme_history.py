"""Check model deletion history using the real MME mapping dialog on a private desktop."""
import argparse
import configparser
import ctypes as c
import json
from pathlib import Path
import shutil
import sys
import tempfile
import time
import traceback

from run_camera_motion_write_probe import digest, isolated_env
from run_legacy_mme_probe import FX
from run_model_import_probe import ModelImportEditor

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mme_display_fixtures import fixture
from private_ui_desktop import gui_test_host, private_desktop


class MappingEditor(ModelImportEditor):
    def effect_switch(self, main):
        menu = self.api.GetMenu(main)
        for cmd in (40006, 40020):  # original and English MME
            state = self.api.GetMenuState(menu, cmd, 0)
            if state != 0xffffffff:
                return cmd, bool(state & 8)
        raise RuntimeError('MME effect enable menu missing')

    def toggle_effects(self, main, enabled):
        command, old = self.effect_switch(main)
        if old != enabled:
            self.send(main, 0x111, command)
        if self.effect_switch(main)[1] != enabled:
            raise RuntimeError('MME effect switch did not change')

    def confirm_backend(self, trace, on12):
        expected = 'MME_BACKEND D3D12 active via D3D9On12' if on12 else 'MME_BACKEND DX9 selected explicitly'
        def check():
            if trace.is_file():
                for line in trace.read_text(errors='replace').splitlines():
                    if 'MME_BACKEND ' in line:
                        if expected not in line:
                            raise RuntimeError(f'{expected} requested, host reported {line}')
                        return True
            return False
        self.wait(check, 'MME device startup')

    def pick(self, path):
        edit, button = self.wait(self.file_dialog, 'file picker', timeout=15)
        value = c.create_unicode_buffer(str(path))
        if not self.send(edit, 0xc, 0, c.addressof(value)):
            raise RuntimeError(f'picker rejected {path}')
        self.post(button, 0xf5)
        self.wait(lambda: not self.api.IsWindow(edit), 'file picker closed')

    def mapping(self, main):
        def find():
            for hwnd, _, title in self.windows():
                if hwnd == main or not self.api.IsWindowVisible(hwnd):
                    continue
                lists = []

                @self.callback
                def child(h, _):
                    if self.classname(h) == 'SysListView32' and self.api.IsWindowVisible(h):
                        lists.append(h)
                    return True
                self.api.EnumChildWindows(hwnd, child, 0)
                if len(lists) == 1:
                    return hwnd, lists[0]

        self.post(main, 0x111, 40005)
        return self.wait(find, 'original MME Effect Mapping dialog', timeout=18)

    def row(self, view, index):
        self.send(view, 0x100, 0x24)  # Home
        for _ in range(index):
            self.send(view, 0x100, 0x28)  # Down
        if self.send(view, 0x100c, -1, 2) != index:  # LVM_GETNEXTITEM / LVNI_SELECTED
            raise RuntimeError(f'cannot select MME mapping row {index}')

    def assign(self, dialog, view, index, effect):
        self.row(view, index)
        self.post(dialog, 0x111, 40007)
        self.pick(effect)

    def close_mapping(self, dialog):
        self.post(dialog, 0x111, 40011)
        self.wait(lambda: not self.api.IsWindowVisible(dialog), 'MME editor close', timeout=10)

    def confirm_first_removal(self, main):
        self.choose(main, 436, 1)
        self.post(main, 0x111, 437)
        prompt = self.wait(lambda: next((h for h, cls, title in self.windows()
                             if cls == '#32770' and title in ('Delete model', 'モデル削除', '删除模型')
                             and self.api.IsWindowVisible(h)), None), 'delete model confirmation')
        self.post(self.api.GetDlgItem(prompt, 1), 0xf5)
        self.wait(lambda: not self.api.IsWindow(prompt) and self.api.IsWindowEnabled(main),
                  'delete model confirmation closed')

    def main_ready(self, count):
        main = self.wait(lambda: next((h for h, cls, _ in self.windows()
                         if cls == 'Polygon Movie Maker'), None), 'host startup')
        self.wait(lambda: self.api.GetDlgItem(main, 436), 'model selector initialized')
        self.wait_for_models(main, count, 'initial PMX model count')
        self.wait(lambda: self.api.IsWindowEnabled(main), 'editor ready')
        return main

    def snapshot(self, main, projects, name, report):
        pmm = projects / (name + '.pmm')
        self.post(main, 0x111, 208)  # File / Save As
        self.pick(pmm)
        emm = pmm.with_suffix('.emm')
        def read_saved_pair():
            try:
                if pmm.stat().st_size and emm.stat().st_size:
                    return mappings(emm)
            except (FileNotFoundError, PermissionError):
                # Background publication renames both staged files.
                return None
        values = self.wait(read_saved_pair, name + ' PMM/EMM save', timeout=20)
        report['snapshots'][name] = values
        print(name, values, flush=True)
        return values

    def finish(self, main, report, prefix):
        start = time.monotonic()
        self.post(main, 0x10)
        try:
            report[prefix + 'ExitCode'] = self.proc.wait(timeout=120)
        finally:
            report[prefix + 'ExitSeconds'] = round(time.monotonic() - start, 3)


def mappings(path):
    raw = path.read_bytes()
    text = raw.decode('utf-16' if raw.startswith((b'\xff\xfe', b'\xfe\xff')) else 'mbcs')
    ini = configparser.ConfigParser(interpolation=None, strict=False)
    ini.read_string(text)
    def local_ref(value):
        value = value.strip('"')
        if value.lower() in ('none', 'true', 'false', 'default'):
            return value.lower()
        # Resolve the emitted mapping against this PMM's directory; matching
        # basenames alone could accept an FX accidentally rebound elsewhere.
        return (path.parent / value).resolve().relative_to(path.parent).as_posix().lower()

    objects = {key: local_ref(value) for key, value in ini['Object'].items()
               if key.startswith('pmd')}
    result = {name: {} for name in objects.values()}
    for key, value in ini['Effect'].items():
        for obj, name in objects.items():
            if key == obj or key.startswith((obj + '[', obj + '.')):
                result[name][key[len(obj):]] = local_ref(value)
    return result


def run(args):
    args.out.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix='mme-model-', dir=args.out.resolve()))
    print(root, flush=True)
    exe = Path(shutil.copy2(args.install / 'MikuMikuStudio.exe', root))
    shutil.copy2(args.install / 'MMDFacade.dll', root)
    package = root / 'PLUGINS/LEGACY/MMEffect_x64_v037'
    package.mkdir(parents=True)
    mme = Path(shutil.copy2(args.originals / 'MMEffect.dll', package))
    if args.on12:
        patch_dir = root / 'PLUGINS/dx12mmepatch'
        patch_dir.mkdir()
        patch = Path(shutil.copy2(args.on12, patch_dir / 'dx12mmepatch.dll'))
    if args.remove_probe:
        probe_dir = root / 'PLUGINS/ModelImportProbe'
        probe_dir.mkdir()
        probe_module = Path(shutil.copy2(args.remove_probe, probe_dir))
    (package / 'MMEffect.ini').write_text('[System]\nSkipValidation=true\nEMMAutoSave=true\n', encoding='ascii')
    projects = root / 'scenes'
    projects.mkdir()
    for name in ('first', 'other'):
        (projects / (name + '.pmx')).write_bytes(fixture(alpha_order=True))
    for name, rgb in (('whole', '0,1,0'), ('part', '1,0,0'), ('survivor', '1,0,1'), ('changed', '0,0,1')):
        (projects / (name + '.fx')).write_text(FX.replace('float4(0,1,0,1)', f'float4({rgb},1)'), encoding='ascii')
    trace = root / 'host.log'
    env = dict(isolated_env(root), MIKUMIKUSTUDIO_TRACE_FILE=str(trace), MMS_TEST_DISABLE_IME='1')
    backend = '--dx12' if args.on12 else '--dx9'
    report = dict(passed=False, hostSha256=digest(exe), mmeSha256=digest(mme), backend=backend,
                  checkCaptureFailure=args.check_capture_failure, snapshots={})
    if args.on12:
        report['patchSha256'] = digest(patch)
    if args.remove_probe:
        report['removeProbeSha256'] = digest(probe_module)
        env['MMS_TEST_MODEL_A'] = str(projects / 'first.pmx')
    report['effectsDisabledDuringHistory'] = args.disable_effects
    obstruction = root / 'cache/mme_mesh_snapshots'
    if args.check_capture_failure:
        obstruction.parent.mkdir()
        with obstruction.open('xb') as marker:
            marker.write(b'MME history test')
    try:
        with private_desktop() as desktop, gui_test_host(
                [str(exe), backend, '--test-ui=isolated', '--test-desktop=' + desktop, str(projects / 'first.pmx')],
                root, desktop, env, root / 'process.log') as proc:
            editor = MappingEditor(proc)
            editor.confirm_backend(trace, args.on12)
            main = editor.main_ready(1)
            editor.load_model(main, projects / 'other.pmx', 2)
            print('second model loaded', flush=True)
            dialog, view = editor.mapping(main)
            count = editor.send(view, 0x1004)
            print('MME mapping rows', count, flush=True)
            if count not in (2, 3):
                raise RuntimeError(f'unexpected MME root count {count}')
            first = count - 2
            editor.assign(dialog, view, first + 1, projects / 'survivor.fx')
            editor.assign(dialog, view, first, projects / 'whole.fx')
            editor.row(view, first)
            editor.send(dialog, 0x111, 40006)  # Extract Subset
            editor.wait(lambda: editor.send(view, 0x1004) == count + 2, 'MME expanded two PMX materials', timeout=10)
            editor.assign(dialog, view, first + 1, projects / 'part.fx')
            editor.row(view, first + 2)
            editor.send(dialog, 0x111, 40013)  # Hide/Show
            editor.close_mapping(dialog)

            def snapshot(name):
                return editor.snapshot(main, projects, name, report)

            before = snapshot('before')
            if (before['other.pmx'].get('') != 'survivor.fx' or before['first.pmx'].get('') != 'whole.fx'
                    or before['first.pmx'].get('[0]') != 'part.fx'):
                raise RuntimeError('MME did not apply the manual assignments to the requested objects')
            if before['first.pmx'].get('[1].show') != 'false':
                raise RuntimeError('MME did not hide the second material')
            if args.disable_effects:
                editor.toggle_effects(main, False)
            if args.check_capture_failure:
                editor.confirm_first_removal(main)
                editor.wait(lambda: 'MME_HISTORY capture failed' in trace.read_text(errors='replace'),
                            'history capture failure reported', timeout=12)
                if editor.model_count(main) != 2 or editor.send(editor.combo(main, 436), 0x147) != 1:
                    raise RuntimeError('capture failure changed model membership or selection')
                if snapshot('rejected') != before:
                    raise RuntimeError('capture failure changed the live MME assignments')
                # This file belongs to this unique probe installation.
                obstruction.unlink()
            if args.remove_probe:
                editor.choose(main, 436, 2)
                probe = editor.wait(editor.probe, 'model removal ABI plugin')
                editor.verify(probe, 26)
                editor.wait(lambda: editor.verify(probe, 2, allow_pending=True), 'plugin removed unselected model')
            else:
                editor.confirm_first_removal(main)
            editor.wait_for_models(main, 1, 'first PMX removed')
            if args.remove_probe and editor.send(editor.combo(main, 436), 0x147) != 1:
                raise RuntimeError('removing the unselected model lost the surviving edit selection')
            removed = snapshot('deleted')
            updated = removed
            if not args.disable_effects:
                dialog, view = editor.mapping(main)
                editor.assign(dialog, view, editor.send(view, 0x1004) - 1, projects / 'changed.fx')
                editor.close_mapping(dialog)
                updated = snapshot('survivor-edit')
                if updated['other.pmx'].get('') != 'changed.fx':
                    raise RuntimeError('independent edit to the surviving model was not applied')
            expected = dict(before, **updated)
            editor.undo_redo(main, 400)
            editor.wait_for_models(main, 2, 'undo restores both PMX objects')
            if args.remove_probe and editor.send(editor.combo(main, 436), 0x147) != 2:
                raise RuntimeError('undo selected the restored model instead of the edited survivor')
            restored = snapshot('undo')
            editor.undo_redo(main, 401)
            editor.wait_for_models(main, 1, 'redo removes first PMX')
            again = snapshot('redo')
            editor.undo_redo(main, 400)
            editor.wait_for_models(main, 2, 'second undo restores both PMX objects')
            if args.disable_effects:
                if editor.effect_switch(main)[1] or snapshot('disabled-undo') != expected:
                    raise RuntimeError('history changed the disabled MME state or its assignments')
                editor.toggle_effects(main, True)
            saved = snapshot('undo-again')
            editor.finish(main, report, 'editing')
        with private_desktop() as desktop, gui_test_host(
                [str(exe), backend, '--test-ui=isolated', '--test-desktop=' + desktop, str(projects / 'undo-again.pmm')],
                root, desktop, dict(env, MIKUMIKUSTUDIO_TRACE_FILE=str(root / 'reopen.log')), root / 'reopen-process.log') as proc:
            editor = MappingEditor(proc)
            editor.confirm_backend(root / 'reopen.log', args.on12)
            main = editor.main_ready(2)
            reopened = editor.snapshot(main, projects, 'reopened', report)
            editor.finish(main, report, 'reopen')
        if removed != {'other.pmx': before['other.pmx']} or again != updated or any(x != expected for x in (restored, saved, reopened)):
            raise AssertionError('manual model assignments differ across deletion history or fresh-process PMM reopen')
        report['passed'] = report['editingExitCode'] == 0 and report['reopenExitCode'] == 0
    except Exception:
        report['error'] = traceback.format_exc()
    (root / 'result.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(report.get('error', 'PASS'), flush=True)
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('install', 'originals', 'out'):
        parser.add_argument('--' + option, type=Path, required=True)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--check-capture-failure', action='store_true',
                      help='deny the first snapshot in the private install, then retry deletion')
    mode.add_argument('--remove-probe', type=Path, metavar='MODEL_IMPORT_PROBE_DLL',
                      help='remove the unselected first model through mms.scene.edit')
    parser.add_argument('--disable-effects', action='store_true',
                        help='turn MME display off for deletion and both history cycles')
    parser.add_argument('--on12', type=Path, metavar='DX12MMEPATCH_DLL',
                        help='stage this plugin and require a confirmed D3D9On12 MME device')
    raise SystemExit(run(parser.parse_args()))
