"""Switch between Bullet and PhysX with a multi-model PMM on an isolated desktop.

Use the sample(AllStar).pmm fixture with its sibling asset folders. The PhysXMMS
directory must contain the plugin and its CUDA runtime if CUDA is enabled.
"""
import argparse
import csv
import ctypes as c
import json
from pathlib import Path
import shutil
import time

from run_camera_motion_write_probe import digest, isolated_env
from run_model_import_probe import ModelImportEditor, gui_test_host, private_desktop


def run(args):
    root = args.out.resolve()
    root.mkdir(parents=True, exist_ok=False)
    for part in ('data', 'Local', 'Roaming', 'UserFile'):
        (root / part).mkdir()
    exe = Path(shutil.copy2(args.install / 'MikuMikuStudio.exe', root))
    shutil.copy2(args.install / 'MMDFacade.dll', root)
    plugin = root / 'PLUGINS' / 'PhysXMMS'
    if args.with_peers:
        for name in ('Bullet3', 'PPFBone', 'MmsNedoPhysics.dll', 'DXFX12.dll', 'MMV.dll'):
            source = args.install / 'PLUGINS' / name
            if source.is_dir():
                shutil.copytree(source, plugin.parent / name)
            elif source.is_file():
                plugin.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, plugin.parent)
    shutil.copytree(args.plugin, plugin)
    project = Path(shutil.copy2(args.project, root / 'UserFile'))
    for folder in ('Model', 'Motion', 'Wave', 'Accessory', 'BackGround'):
        source = args.project.parent / folder
        if source.is_dir():
            shutil.copytree(source, project.parent / folder, ignore=shutil.ignore_patterns('cache', '.local'))
    settings = dict(collisionShape='mesh_hull', computeDevice='auto', contactThickness=0,
                    cpuBandwidthThreads=4, maxSubsteps=8, mmdStylePreset='mmd_faithful', simPreset='balanced')
    config = root / 'data/settings.json'
    config.write_text(json.dumps(dict(schemaVersion=1, sections=dict(
        physicsEngineSettings={'PhysX-MMS': settings}))), encoding='utf8')
    report = dict(host=digest(exe), plugin=digest(plugin / 'MmsPhysX.dll'), project=digest(project),
                  renderer=args.renderer, switches=[], passed=False)
    audit = root / 'playback.csv'
    trace = root / 'trace.log'
    env = dict(isolated_env(root), MMS_TEST_DISABLE_IME='1', MIKUMIKUSTUDIO_TRACE_FILE=str(trace),
               MIKUMIKUSTUDIO_PLAYBACK_AUDIT=str(audit))
    try:
        with private_desktop() as desktop:
            command = [str(exe), '--' + args.renderer, '--test-ui=isolated', '--test-desktop=' + desktop, str(project)]
            with gui_test_host(command, root, desktop, env, root / 'process.log') as process:
                ed = ModelImportEditor(process)
                main = ed.wait(lambda: next((h for h, cls, title in ed.windows()
                               if cls == 'Polygon Movie Maker' and project.name in title), None), 'PMM load', timeout=100)
                ed.wait(lambda: ed.model_count(main) == 11, 'AllStar model load')
                report['models'] = ed.model_count(main)

                def combo():
                    ed.post(main, 0x111, 32925)
                    dlg = ed.wait(lambda: next((h for h, cls, _ in ed.windows() if cls == '#32770' and
                                  ed.api.GetDlgItem(h, 3706) and ed.api.IsWindowVisible(h)), None), 'settings', timeout=12)
                    names = list(ed.combo_items(ed.combo(dlg, 3706)))
                    selected = ed.send(ed.combo(dlg, 3706), 0x147)
                    if not 0 <= selected < len(names):
                        raise RuntimeError(f'No engine selected in {names}')
                    return dlg, names, names[selected]

                def no_error():
                    failures = list((root / 'cache/logs').glob('error-*.log'))
                    if failures:
                        raise RuntimeError(f'Host error log: {failures[0]}')
                    return process.poll() is None

                def apply(dlg, target):
                    ed.choose_name(dlg, 3706, target)
                    ed.post(dlg, 0x111, 1)
                    ed.wait(lambda: no_error() and not ed.api.IsWindow(dlg), 'apply engine', timeout=20)
                    time.sleep(.7)
                    no_error()

                def play():
                    def control(number):
                        hwnd = ed.api.GetDlgItem(main, number)
                        if not hwnd or not ed.owns(hwnd):
                            raise RuntimeError(f'Missing playback control {number}')
                        return hwnd

                    for number, value in [(409, '0'), (410, '90')]:
                        buf = c.create_unicode_buffer(value)
                        if not ed.send(control(number), 0x0c, 0, c.addressof(buf)):
                            raise RuntimeError('play range rejected')
                    current = control(417)
                    if not ed.api.IsWindowEnabled(current):
                        raise RuntimeError('Unexpected playback state')
                    start = time.monotonic()
                    ed.post(control(408), 0xf5)
                    ed.wait(lambda: no_error() and not ed.api.IsWindowEnabled(current), 'start playback', timeout=20)
                    ed.wait(lambda: no_error() and ed.api.IsWindowEnabled(current), 'stop playback', timeout=40)
                    report['elapsed'] = time.monotonic() - start
                    if report['elapsed'] < 1.:
                        raise RuntimeError('Playback stopped before the configured end')
                    if args.renderer == 'dx9':
                        # The hidden D3D9Ex swap chain can return S_PRESENT_OCCLUDED.
                        # The frame audit records only D3D_OK on that path.
                        return
                    ed.wait(lambda: audit.is_file() and audit.stat().st_size > 1024, 'frame audit', timeout=10)
                    with audit.open(encoding='utf8') as f:
                        rows = list(csv.DictReader(f))
                    if len(rows) < 10 or not all(r['finite'] == r['ready'] == '1' for r in rows):
                        raise RuntimeError('Invalid playback poses')
                    report['frames'] = len(rows)
                    report['steps'] = int(rows[-1]['physics_step']) - int(rows[0]['physics_step'])
                    if report['steps'] <= 0:
                        raise RuntimeError('Simulation did not advance')

                dlg, names, active = combo()
                report['engines'] = names
                report['initial'] = active
                builtin = 'Bullet 2.75'
                external, = (n for n in names if 'PhysX' in n)
                if active == external:
                    apply(dlg, builtin)
                    dlg, _, active = combo()
                    if active != builtin:
                        raise RuntimeError('Could not switch to Bullet before starting the probe')
                for index, target in enumerate((external, builtin, external, active)):
                    apply(dlg, target)
                    if index == 0:
                        play()
                    dlg, _, active = combo()
                    if active != target:
                        raise RuntimeError(f'Expected {target}, got {active}')
                    report['switches'].append(target)
                ed.post(dlg, 0x111, 2)
                ed.wait(lambda: not ed.api.IsWindow(dlg), 'cancel settings')
                ed.post(main, 0x10)
                report['exitCode'] = process.wait(timeout=35)
                if report['exitCode'] != 0:
                    raise RuntimeError('Host did not exit cleanly')
        failures = [s for s in trace.read_text(encoding='utf8', errors='replace').splitlines()
                    if 'CRASH code=' in s or ('PHYSICS' in s and 'reject' in s)]
        if failures:
            raise RuntimeError(str(failures[:3]))
        report['settings'] = json.loads(config.read_text(encoding='utf8'))['sections']['physicsEngineSettings']['PhysX-MMS']
        if report['settings'].get('collisionShape') != 'mesh_hull':
            raise RuntimeError('Mesh hull setting changed')
        report['passed'] = True
        print('PASS', args.renderer, report['engines'], report['switches'])
    finally:
        (root / 'result.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('install', 'plugin', 'project', 'out'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--renderer', choices=('dx9', 'dx12'), default='dx9')
    parser.add_argument('--with-peers', action='store_true', help='Include other installed physics and viewport plugins')
    run(parser.parse_args())
