"""Exercise registered bone motion through an isolated production host on a non-input desktop."""

import argparse
import ctypes as c
import json
from pathlib import Path
import shutil
import sys
import tempfile

from run_camera_motion_write_probe import Editor, digest, isolated_env

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop


class BoneEditor(Editor):
    def probe(self):
        current = None
        while current := self.api.FindWindowExW(c.c_void_p(-3), current, 'MMSBoneMotionWriteProbe', None):
            if self.owns(current):
                return current

    def check(self, probe, action):
        status = self.send(probe, 0x8052, action)
        if status:
            raise RuntimeError(f'bone motion action {action} returned {status}')

    def open(self, main, project):
        self.post(main, 0x111, 205)
        edit, button = self.wait(self.file_dialog, 'File Open dialog')
        name = c.create_unicode_buffer(str(project))
        if not self.send(edit, 0x0c, 0, c.addressof(name)):
            raise RuntimeError('File Open did not accept the project path')
        self.post(button, 0xf5)


def exercise(editor, main, case, project, report):
    trace = case / 'host.log'

    def log():
        text = trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''
        if 'motion ABI verification failed' in text:
            raise RuntimeError(f'probe rejected the host, see {trace}')
        return text

    def evidence(marker, count=1):
        editor.wait(lambda: log().count(marker) >= count, marker)
        report['steps'].append(marker)

    evidence('motion verified evaluation 1.0 table and unchanged output on rejected queries')
    if report['curves']:
        evidence('motion curve edit denied without manifest capability')
        evidence('motion independent Euler verified')
        editor.open(main, case / 'ordinary-bone-quaternion.pmm')
        evidence('motion independent quaternion verified')
        evidence('motion previous sampling lease verified', 1)
        editor.open(main, project)
        evidence('motion independent Euler verified', 2)
        evidence('motion previous sampling lease verified', 2)
        report['queries'] = [line.split('motion previous ')[1] for line in log().splitlines()
                             if 'motion previous sampling lease verified' in line]
    elif report['values']:
        evidence('motion native Rate verified')
        editor.open(main, case / 'ordinary-signed-bone-value.pmm')
        evidence('motion Value X verified')
        evidence('motion frozen mask=0 queries=16384')
        editor.open(main, project)
        evidence('motion native Rate verified', 2)
        evidence('motion frozen mask=1 queries=16384')
        report['queries'] = [line.split('motion frozen ')[1] for line in log().splitlines() if 'motion frozen ' in line]
    elif not report['write'] and not report['editCurves']:
        evidence('motion ABI verified frame=-5 ')
        editor.open(main, case / 'signed-model-17.pmm')
        evidence('motion verified retained keys and stale model generation after reopen')
        evidence('motion ABI verified frame=17 ')
    else:
        evidence('motion write project opened')
        probe = editor.wait(editor.probe, 'bone motion write plugin')
        if report['editCurves']:
            select_other, edit_z, original, edit_x, only_z, stale, both, reopened = range(1, 9)
            editor.check(probe, select_other)
            editor.check(probe, edit_z)
            evidence('motion curve edit unselected root, bare stage, registration and worker guards verified')
            evidence('motion curve edit previews=4096')
            report['previewNs'] = float(next(line.split('ns/preview=')[1].split()[0] for line in log().splitlines()
                                             if 'motion curve edit previews=4096' in line))
            evidence('motion curve edit pure preview, Step, scale, adjacency, generation and prepared cancel verified')
            evidence('motion curve edit Z outgoing committed after release')
            editor.check(probe, only_z)
            editor.check(probe, stale)
            evidence('motion curve edit retained source readable but stale for preview and stage')
            editor.check(probe, edit_x)
            evidence('motion curve edit X linear to Bezier committed after release')
            editor.check(probe, both)
            for control, expected in ((400, only_z), (400, original), (401, only_z), (401, both)):
                editor.undo_redo(main, control)
                editor.check(probe, expected)
            report['steps'].append('two ordinary undos and redos restored nine axes, quaternion and fractional poses')
        else:
            editor.check(probe, 2)
            editor.check(probe, 1)
            evidence('motion write committed atomically and stale retry refused')
            editor.check(probe, 3)
            editor.undo_redo(main, 400)
            editor.check(probe, 2)
            editor.undo_redo(main, 401)
            editor.check(probe, 3)
            report['steps'].append('ordinary undo and redo restored the expected keys')
        if digest(project) != report['inputs'][project.name]:
            raise RuntimeError('edits changed the project file before Save')
        editor.post(main, 0x111, 207)
        evidence('motion write project saved')
        report['savedSha256'] = digest(project)
        if report['savedSha256'] == report['inputs'][project.name]:
            raise RuntimeError('Save left the edited PMM unchanged')
        editor.open(main, project)
        evidence('motion write project opened', 2)
        if report['editCurves']:
            editor.check(probe, reopened)
            editor.check(probe, stale)
            evidence('motion curve edit retained source readable but stale for preview and stage', 2)
            report['steps'].append('saved nine-axis controls, quaternion and fractional poses survived reopen')
        else:
            editor.check(probe, 3)
            editor.check(probe, 4)
            report['steps'].append('saved keys survived reopen and the previous capture was stale for writes')
    editor.post(main, 0x10)
    report['exitCode'] = editor.proc.wait(timeout=20)
    if report['exitCode'] or 'motion snapshot released on normal stop' not in log():
        raise RuntimeError('host exit or retained snapshot release failed')
    report['steps'].append('motion snapshot released on normal stop')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--install', type=Path, required=True, help='Directory with MikuMikuStudio.exe and MMDFacade.dll')
    parser.add_argument('--probe', type=Path, required=True, help='Compiled bone_motion_host_probe.dll')
    parser.add_argument('--fixtures', type=Path, required=True,
                        help='Signed-gesture roundtrip output or a model folder from ordinary-model-timeline-drag')
    parser.add_argument('--out', type=Path, required=True)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--write', choices=('positive', 'signed'), help='Exercise range edits instead of snapshot reads')
    mode.add_argument('--values', choices=('pmx', 'pmd'), help='Reopen Rate and Value PMM fixtures')
    mode.add_argument('--curves', choices=('pmx', 'pmd'), help='Reopen Euler and quaternion PMM fixtures')
    mode.add_argument('--edit-curves', choices=('pmx', 'pmd'), help='Edit unselected bone handles and reopen the PMM')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='bone-motion-', dir=args.out.resolve()))
    print(case, flush=True)
    exe = Path(shutil.copy2(args.install / 'MikuMikuStudio.exe', case))
    shutil.copy2(args.install / 'MMDFacade.dll', case)
    (case / 'data').mkdir()
    package = case / 'PLUGINS' / 'BoneMotion'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package / 'bone_motion_host_probe.dll'))
    # replaceBoneMotionRange also requires a nonnegative playhead.
    project = case / ('signed-model-17.pmm' if args.write == 'positive' else 'signed-model--5.pmm')
    names = ('signed-model--5.pmm', 'signed-model-17.pmm', 'signed-rig.pmx')
    if args.values:
        project = case / 'ordinary-signed-bone-rate.pmm'
        names = (project.name, 'ordinary-signed-bone-value.pmm', 'model.' + args.values)
    if args.curves:
        project = case / 'ordinary-bone-euler.pmm'
        names = (project.name, 'ordinary-bone-quaternion.pmm', 'model.' + args.curves)
    if args.edit_curves:
        project = case / 'ordinary-bone-quaternion.pmm'
        names = (project.name, 'model.' + args.edit_curves)
        services = ('mms.ui', 'mms.selection', 'mms.scene', 'mms.scene.evaluate', 'mms.edit', 'mms.animation.bone_curve')
        manifest = dict(schemaVersion=1, id='org.mms.test.bonecurve', name='Bone curve probe', version='1.0.0',
                        kind='native', abi=dict(major=1, minMinor=0), entry=plugin.name, architecture='x64',
                        minWindows='6.1.7601', dependencies=[], nativeDependencies=[], reloadPolicy='restart',
                        capabilities=['ui.command', 'selection.timeline.edit', 'scene.evaluate', 'animation.bone_curve.edit'],
                        requiresServices=[dict(id=name, major=1, minMinor=0) for name in services])
        (package / 'plugin.json').write_text(json.dumps(manifest), encoding='utf-8')
    inputs = {}
    for name in names:
        source = args.fixtures / name
        inputs[name] = digest(source)
        shutil.copy2(source, case)

    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(case / 'host.log'), MMS_TEST_DISABLE_IME='1')
    for key in ('MMS_TEST_MORPH_MOTION', 'MMS_TEST_MORPH_MOTION_WRITE', 'MMS_TEST_MOTION_WRITE',
                'MMS_TEST_MOTION_SIGNED', 'MMS_TEST_MOTION_FRESH', 'MMS_TEST_MOTION_LIVE_PHYSICS',
                'MMS_TEST_MOTION_VALUES', 'MMS_TEST_BONE_CURVES', 'MMS_TEST_BONE_CURVE_EDIT'):
        env.pop(key, None)
    if args.values:
        env['MMS_TEST_MOTION_VALUES'] = '1'
    if args.curves:
        env['MMS_TEST_BONE_CURVES'] = '1'
    if args.edit_curves:
        env['MMS_TEST_BONE_CURVE_EDIT'] = '1'
    if args.write:
        env['MMS_TEST_MOTION_WRITE'] = '1'
        if args.write == 'signed':
            env['MMS_TEST_MOTION_SIGNED'] = '1'
    report = dict(passed=False, write=args.write, values=args.values, curves=args.curves, editCurves=args.edit_curves,
                  steps=[], inputs=inputs,
                  hostSha256=digest(exe), probeSha256=digest(plugin))
    try:
        with private_desktop() as desktop:
            argv = [str(exe), '--dx9', '--test-ui=isolated', '--test-desktop=' + desktop, str(project)]
            report['argv'] = argv
            with gui_test_host(argv, case, desktop, env, case / 'process.log') as child:
                report['verifiedDesktop'] = child.actual_desktop
                editor = BoneEditor(child)
                window = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                                      if kind == 'Polygon Movie Maker' and project.name in title), None), 'PMM startup')
                exercise(editor, window, case, project, report)
        for name, original in inputs.items():
            expected = report.get('savedSha256', original) if name == project.name else original
            if digest(args.fixtures / name) != original or digest(case / name) != expected:
                raise RuntimeError(f'unexpected file change for {name}')
        report['passed'] = True
    finally:
        (case / 'verification.json').write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
        print(json.dumps(report, ensure_ascii=False), flush=True)


if __name__ == '__main__':
    main()
