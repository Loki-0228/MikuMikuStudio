"""Verify negative-frame outside-parent and IK evaluation in an ordinary MMS launch."""

import argparse
import ctypes as c
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

from run_camera_motion_write_probe import digest, isolated_env
from run_signed_scene_probe import SignedSceneEditor


class DependencyEditor(SignedSceneEditor):
    def probe(self):
        current = None
        while current := self.api.FindWindowExW(c.c_void_p(-3), current, 'MMSSignedDependencyProbe', None):
            if self.owns(current):
                return current

    def verify(self, probe, stage, allow_pending=False, lparam=0):
        status = self.send(probe, 0x8069, stage, lparam)
        if allow_pending and status in (-7, -8):
            return False
        if status:
            raise RuntimeError(f'signed dependency stage {stage}: status {status}')
        return True

    def combo_items(self, combo):
        count = self.send(combo, 0x146)  # CB_GETCOUNT
        if count < 0:
            raise RuntimeError('combo box did not expose its item count')
        for row in range(count):
            length = self.send(combo, 0x149, row)  # CB_GETLBTEXTLEN
            if length < 0:
                raise RuntimeError(f'could not measure combo row {row}')
            text = c.create_unicode_buffer(length + 1)
            if self.send(combo, 0x148, row, c.addressof(text)) < 0:  # CB_GETLBTEXT
                raise RuntimeError(f'could not read combo row {row}')
            yield text.value

    def combo(self, window, control):
        combo = self.api.GetDlgItem(window, control)
        if not combo or self.classname(combo).lower() != 'combobox':
            raise RuntimeError(f'missing combo box {control}')
        return combo

    def choose(self, window, control, row):
        combo = self.combo(window, control)
        if self.send(combo, 0x14e, row) != row:  # CB_SETCURSEL
            raise RuntimeError(f'combo {control} did not select row {row}')
        self.send(window, 0x111, (1 << 16) | control, combo)  # WM_COMMAND / CBN_SELCHANGE

    def choose_name(self, window, control, name):
        items = list(self.combo_items(self.combo(window, control)))
        if items.count(name) != 1:
            raise RuntimeError(f'expected one {name} in combo {control}: {items}')
        self.choose(window, control, items.index(name))

    def model_count(self, main):
        return self.send(self.combo(main, 436), 0x146) - 1

    def dismiss_model_information(self):
        for hwnd, kind, title in self.windows():
            if kind != '#32770' or title not in ('Model Infomation', 'モデル情報', '模型信息'):
                continue
            if not self.api.IsWindowVisible(hwnd):
                continue
            button = self.api.GetDlgItem(hwnd, 1)
            if not button:
                raise RuntimeError('model information dialog had no OK button')
            self.post(button, 0xf5)
            return True
        return False

    def wait_for_models(self, main, count, label):
        self.wait(lambda: not self.dismiss_model_information() and self.model_count(main) == count,
                  label, timeout=20)

    def load_model(self, main, path, count):
        self.post(main, 0x111, 435)
        edit, button = self.wait(self.file_dialog, 'ordinary model load dialog')
        value = c.create_unicode_buffer(str(path))
        if not self.send(edit, 0x0c, 0, c.addressof(value)):  # WM_SETTEXT
            raise RuntimeError('model load dialog rejected its PMX path')
        self.post(button, 0xf5)  # BM_CLICK
        self.wait_for_models(main, count, 'ordinary model load')

    def seek(self, main, frame):
        timeline = self.api.GetDlgItem(main, 0x1a1)
        if not timeline:
            raise RuntimeError('missing timeline frame control')
        value = c.create_unicode_buffer(str(frame))
        if not self.send(timeline, 0x0c, 0, c.addressof(value)):
            raise RuntimeError(f'timeline rejected frame {frame}')
        self.send(timeline, 0x100, 13)  # WM_KEYDOWN / VK_RETURN

    def set_ik(self, main, enabled):
        self.choose(main, 443, 0)
        control = 444 if enabled else 445
        self.send(main, 0x111, control, self.api.GetDlgItem(main, control))

    def register_display(self, main):
        self.send(main, 0x111, 438, self.api.GetDlgItem(main, 438))

    def register_outside_parent(self, main):
        self.post(main, 0x111, 442)
        dialog = self.wait(lambda: next((hwnd for hwnd, kind, _ in self.windows()
                                        if kind == '#32770' and self.api.IsWindowVisible(hwnd)
                                        and all(self.api.GetDlgItem(hwnd, i) for i in (669, 673, 677, 632))), None),
                           'ordinary outside-parent dialog')
        self.choose(dialog, 669, 0)  # The global root selector applies to the entire Follower model.
        self.choose_name(dialog, 673, 'Driver')
        self.choose_name(dialog, 677, 'DriverRoot')
        # OP register copies the staged selectors and registers display/IK.
        # Apply Bone Attach bakes a compensating transform into a bone key.
        self.send(dialog, 0x111, 632, self.api.GetDlgItem(dialog, 632))
        self.post(dialog, 0x111, 2)  # IDCANCEL, equivalent to the dialog's Escape command.
        self.wait(lambda: not self.api.IsWindow(dialog), 'outside-parent dialog closed')

    def delete_driver(self, main):
        self.choose_name(main, 436, 'Driver')
        self.post(main, 0x111, 437)
        titles = ('モデル削除', 'Delete model', '删除模型')
        dialog = self.wait(lambda: next((hwnd for hwnd, kind, title in self.windows()
                                        if kind == '#32770' and title in titles and self.api.IsWindowVisible(hwnd)), None),
                           'ordinary Delete model confirmation')
        button = self.api.GetDlgItem(dialog, 1)
        if not button:
            raise RuntimeError('model deletion confirmation had no OK button')
        self.post(button, 0xf5)
        self.wait(lambda: not self.api.IsWindow(dialog) and self.model_count(main) == 1, 'ordinary Driver deletion')


def write_rig(path, follower, with_physics=False):
    """Write a one-triangle PMX 2.0 with either DriverRoot or the Follower IK fixture."""
    name = 'Follower' if follower else 'Driver'
    bones = [
        ('Attach', (0, 0, 0), -1, 0x1e),
        ('IkLink', (0, 0, 0), -1, 0x1a),
        ('Tip', (2, 0, 0), 1, 0x1a),
        ('Goal', (0, 2, 0), -1, 0x3e),
    ] if follower else [('DriverRoot', (0, 0, 0), -1, 0x1e)]
    data = bytearray(b'PMX ')

    def put(layout, *values):
        data.extend(struct.pack('<' + layout, *values))

    def put_names(value):
        for _ in range(2):
            encoded = value.encode('utf-16le')
            put('I', len(encoded))
            data.extend(encoded)

    put('f9B', 2.0, 8, 0, 0, 1, 1, 1, 1, 1, 1)
    put_names(name)
    put_names('')
    put('i', 3)
    vertices = [((0, 0, 0), (0, 0), 0), ((1, 0, 0), (1, 0), 0), ((0, 1, 0), (0, 1), 0)]
    if follower:
        vertices[1] = ((2, 0, 0), (1, 0), 2)  # The triangle records both Attach and Tip motion.
    for position, uv, bone in vertices:
        put('8fBBf', *position, 0, 0, 1, *uv, 0, bone, 1.0)
    put('i3B', 3, 0, 1, 2)
    put('ii', 0, 1)  # No textures, one material.
    put_names('Surface')
    put('11fB5fbbBBB', .2, .3, .4, 1, 0, 0, 0, 1, .1, .1, .1,
        1, 0, 0, 0, 1, 1, -1, -1, 0, 1, 0)
    put('Iii', 0, 3, len(bones))  # Empty material memo, three face indices.
    for bone, position, parent, flags in bones:
        put_names(bone)
        put('3fbiH3f', *position, parent, 0, flags, 0, 1, 0)
        if flags & 0x20:
            # Goal has one unrestricted link, rotating IkLink to move Tip to Goal.
            put('bifibB', 2, 16, .5, 1, 1, 0)
    put('ii', 0, 1)  # No morphs, one bone display group.
    put_names('Bones')
    put('Bi', 0, len(bones))
    for index in range(len(bones)):
        put('BB', 0, index)
    if with_physics:
        put('i', 2)
        put_names('Driver Anchor')
        put('bBHB14fB', 0, 0, 0, 0, .4, 0, 0, 0, 3, 0, 0, 0, 0, 0, .1, .1, 0, .5, 0)
        put_names('Driver Weight')
        put('bBHB14fB', -1, 1, 0, 0, .25, 0, 0, 0, 2, 0, 0, 0, 0, 1, .1, .1, 0, .5, 1)
        put('i', 1)
        put_names('Driver Spring')
        pose = (0, 2.5, 0, 0, 0, 0)
        limits = (-.1,) * 3 + (.1,) * 3 + (-.25,) * 3 + (.25,) * 3
        put('Bbb24f', 0, 0, 1, *pose, *limits, 2, 3, 4, 0, 0, 0)
    else:
        put('ii', 0, 0)
    path.write_bytes(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing the host and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', required=True, type=Path, help='Built signed_dependency_host_probe.dll')
    parser.add_argument('--out', required=True, type=Path, help='Writable directory for isolated runs and evidence')
    parser.add_argument('--check-dx12-view', action='store_true', help='Also compare to ordinary native DX12 geometry')
    parser.add_argument('--remove-model', choices=('plugin', 'window'), help='Verify model deletion with host Undo and Redo')
    parser.add_argument('--remove-unselected', action='store_true', help='Keep Follower selected while the plugin removes Driver')
    parser.add_argument('--rigid-driver', action='store_true', help='Give Driver two rigid bodies and a spring joint')
    args = parser.parse_args()
    if args.remove_unselected and args.remove_model != 'plugin':
        parser.error('--remove-unselected requires --remove-model plugin')

    host = (args.host or args.install / 'MikuMikuStudio.exe').resolve()
    support = (args.support_dir or args.install or host.parent).resolve()
    for path in [host, support / 'MMDFacade.dll', support / 'MMHack.dll', args.probe]:
        if not path.is_file():
            parser.error(f'required file does not exist: {path}')
    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='signed-dependency-', dir=args.out.resolve()))
    print(case, flush=True)
    exe = Path(shutil.copy2(host, case / 'MikuMikuStudio.exe'))
    for name in ('MMDFacade.dll', 'MMHack.dll'):
        shutil.copy2(support / name, case / name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/SignedDependencyProbe'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package / 'signed_dependency_host_probe.dll'))
    driver, follower = case / 'driver.pmx', case / 'follower.pmx'
    write_rig(driver, follower=False, with_physics=args.rigid_driver)
    write_rig(follower, follower=True)
    project = case / 'signed-dependency.pmm'
    trace = case / 'host.log'
    argv = [str(exe), '--dx12' if args.check_dx12_view else '--dx9', str(driver)]
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    if args.check_dx12_view:
        env['MMS_PROBE_SIGNED_DEPENDENCY_DX12'] = '1'
    if args.remove_model:
        env['MMS_PROBE_UNDOABLE_MODEL_REMOVAL'] = '1'
    if args.rigid_driver:
        env['MMS_PROBE_MODEL_RIGIDS'] = '1'
    report = {'passed': False, 'argv': argv, 'hostSha256': digest(exe), 'probeSha256': digest(plugin),
              'driverSha256': digest(driver), 'followerSha256': digest(follower), 'checks': []}
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = DependencyEditor(proc)

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    def stage(probe, number, description):
        editor.wait(lambda: editor.verify(probe, number, allow_pending=True), description, timeout=20)
        report['checks'].append(description)

    try:
        main_window = editor.wait(lambda: next((hwnd for hwnd, kind, _ in editor.windows()
                                  if kind == 'Polygon Movie Maker'), None), 'ordinary startup')
        editor.api.SetWindowPos(main_window, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless signed dependency probe')
        editor.wait_for_models(main_window, 1, 'Driver PMX startup load')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        editor.load_model(main_window, follower, 2)
        editor.choose_name(main_window, 436, 'Driver')
        editor.seek(main_window, -12)
        stage(probe, 1, 'seed Driver negative motion through public ABI')
        editor.choose_name(main_window, 436, 'Follower')
        editor.seek(main_window, -12)
        editor.set_ik(main_window, False)
        editor.register_display(main_window)
        editor.seek(main_window, -6)
        editor.set_ik(main_window, True)
        editor.register_outside_parent(main_window)
        stage(probe, 2, 'evaluate frozen negative IK and cross-model parent at the exact cut')
        if args.check_dx12_view:
            timeline = editor.api.GetDlgItem(main_window, 0x1a1)
            if not timeline:
                raise RuntimeError('missing timeline control for DX12 observation')
            editor.verify(probe, 8, lparam=timeline)
        editor.seek(main_window, -12)
        stage(probe, 3, 'compare before the cut at ordinary playhead -12')
        editor.seek(main_window, -6)
        stage(probe, 4, 'compare after the cut at ordinary playhead -6')
        editor.save_as(main_window, project)
        reopened = case / 'reopened.pmm'
        shutil.copy2(project, reopened)
        report['savedSha256'] = digest(reopened)
        editor.open(main_window, reopened)
        stage(probe, 5, 'verify signed dependency and retained snapshots after ordinary PMM reopen')
        if args.remove_model:
            selected = 'Follower' if args.remove_unselected else 'Driver'
            editor.choose_name(main_window, 436, selected)
            model_combo = editor.combo(main_window, 436)
            original_order = list(editor.combo_items(model_combo))

            def check_selected(name, driver_removed=False):
                choices = list(editor.combo_items(model_combo))
                row = editor.send(model_combo, 0x147)
                expected_order = [entry for entry in original_order if not driver_removed or entry != 'Driver']
                if choices != expected_order or row != choices.index(name):
                    raise RuntimeError(f'expected selection {name}, found {row} in {choices}')

            if args.remove_model == 'plugin':
                stage(probe, 9, 'reject model edits from a direct callback and a worker, then queue the UI task')
                stage(probe, 10, 'admit the plugin model deletion into host history')
                editor.wait_for_models(main_window, 1, 'plugin Driver deletion')
            else:
                editor.delete_driver(main_window)
            if args.remove_unselected:
                check_selected('Follower', driver_removed=True)
            elif editor.send(model_combo, 0x147) != 0:
                raise RuntimeError('deleting the selected model did not switch to camera mode')
            stage(probe, 14, 'deliver the exact pre-removal model reference once')
            stage(probe, 6, 'detach the deleted Driver and preserve frozen source and Follower IK')
            driver_source = driver.read_bytes()
            driver.write_bytes(b'invalid PMX source during deletion history replay\n')
            report['unavailableDriverSha256'] = digest(driver)

            editor.undo_redo(main_window, 400)
            editor.wait_for_models(main_window, 2, 'undo Driver deletion')
            check_selected(selected)
            stage(probe, 11, 'undo restores model identity, external parent and signed IK with an invalid source file')
            stage(probe, 12, 'queue an edit with the retired model generation')
            stage(probe, 10, 'reject the retired generation and preserve the live model')
            editor.undo_redo(main_window, 401)
            editor.wait_for_models(main_window, 1, 'redo Driver deletion')
            if args.remove_unselected:
                check_selected('Follower', driver_removed=True)
            stage(probe, 15, 'redo emits the second removal event with the restored generation')
            stage(probe, 6, 'redo detaches the same external parent in the live scene')
            editor.undo_redo(main_window, 400)
            editor.wait_for_models(main_window, 2, 'second undo of Driver deletion')
            check_selected(selected)
            stage(probe, 11, 'undo again restores the model and the selected edit target')

            driver.write_bytes(driver_source)
            restored = case / 'undo-restored-model.pmm'
            editor.save_as(main_window, restored)
            editor.open(main_window, restored)
            stage(probe, 13, 'restored model and its external parent survive PMM save and reopen')
            report['restoredSha256'] = digest(restored)
            report['removeEntry'] = args.remove_model
            report['selectedBeforeRemoval'] = selected
            if args.rigid_driver:
                report['restoredPhysics'] = {'rigidBodies': 2, 'springJoints': 1}
        else:
            editor.delete_driver(main_window)
            editor.choose_name(main_window, 436, 'Follower')
            stage(probe, 6, 'detach the deleted Driver and preserve frozen source and Follower IK')
            editor.load_model(main_window, driver, 2)
            editor.choose_name(main_window, 436, 'Driver')
            stage(probe, 7, 'verify reimported Driver does not alias the detached selector')
            editor.save_as(main_window, case / 'after-slot-reuse.pmm')
        editor.post(main_window, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        if report['exitCode']:
            raise RuntimeError('ordinary host shutdown failed')
        markers = [
            'signed dependency seeded real Driver PMX negative bone motion',
            'signed dependency 1.20 verified a real two-model external parent and IK at an exact negative cut and on a worker',
            'signed dependency ordinary timeline reached frame -12',
            'signed dependency ordinary timeline reached frame -6',
            'signed dependency preserved negative selector and IK after ordinary PMM reopen and retained the original scene',
            'signed dependency ordinary target deletion detached negative selector and preserved IK and old snapshots',
            'signed dependency released retained frame and source on normal stop',
        ]
        if not args.remove_model:
            markers.append('signed dependency replacement Driver motion did not hijack the detached negative selector')
        if args.check_dx12_view:
            markers.extend(f'signed dependency ordinary DX12 pose agrees at frame {frame}' for frame in (-12, -6))
        trace_text = log()
        missing = [marker for marker in markers if marker not in trace_text]
        if missing:
            raise RuntimeError(f'missing probe verification markers: {missing}')
        report['probeChecks'] = markers
        if digest(driver) != report['driverSha256'] or digest(follower) != report['followerSha256']:
            raise RuntimeError('source PMX rig changed')
        report['passed'] = True
    except Exception as error:
        report['error'] = repr(error)
        report['windows'] = editor.windows()
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=10)
        (case / 'verification.json').write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
        print(json.dumps(report, ensure_ascii=False), flush=True)
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
