"""Verify frozen accessory motion on ordinary project startup, save, reopen and replacement."""

import argparse
import ctypes as c
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop
from run_camera_motion_write_probe import digest, isolated_env
from run_negative_environment_author_probe import BASE, POSITIVE, pmm_records
from run_signed_scene_probe import SignedSceneEditor


FIXTURES = ('accessory-motion-authored.pmm', 'accessory-motion-native.pmm', 'accessory-motion-empty.pmm',
            'accessory-parent-rig.pmx', 'triangle.x')
CHECKS = (
    'accessory motion discovered with the complete unified 1.0 table and capability bit',
    'accessory motion 1.0 verified signed registration, hidden curves, rational cuts and BIND parents',
    'accessory motion 1.0 verified worker reads, capture ownership, failure output and memory limit',
    'accessory motion 1.0 verified ordinary save and reopen with authored and registered keys',
    'accessory motion 1.0 verified native sparse playback after slot reuse and immutable earlier authored capture',
    'accessory motion 1.0 verified an old snapshot after the live accessory and its parent were removed',
    'accessory motion 1.0 retained source released on normal shutdown',
)
WORLD_CHECKS = (
    'accessory world 1.27 verified version and capability with guarded 1.26 prefix',
    'accessory world 1.27 verified hidden parent cuts and signed rigid matrices with nonzero rest origins',
    'accessory world 1.27 verified worker-safe rational pairing and atomic invalid frame rejection',
    'accessory world 1.27 matched native attachment renderer on ordinary positive seek',
    'accessory world 1.27 matched native attachment renderer on ordinary negative seek',
    'accessory world 1.27 verified reloaded pair and stale cross-project rejection',
    'accessory world 1.27 verified frozen pair after both live objects were removed',
)


class AccessoryEditor(SignedSceneEditor):
    probe_class = 'MMSAccessoryMotionProbe'

    def probe(self):
        current = None
        while current := self.api.FindWindowExW(c.c_void_p(-3), current, self.probe_class, None):
            if self.owns(current):
                return current

    def verify(self, probe, stage):
        status = self.send(probe, 0x8074, stage)
        if status in (-7, -8):
            return False
        if status:
            raise RuntimeError(f'accessory motion probe stage {stage}: status {status}')
        return True

    def seek(self, main, frame):
        timeline = self.api.GetDlgItem(main, 0x1a1)
        if not timeline:
            raise RuntimeError('missing current frame input for native world comparison')
        value = c.create_unicode_buffer(str(frame))
        self.send(timeline, 0xc, 0, c.addressof(value))
        self.send(timeline, 0x100, 13)


def generate(generator, case, world=False):
    folder = case / 'fixture-generator'
    folder.mkdir()
    exe = Path(shutil.copy2(generator, folder / generator.name))
    output = folder / 'generated'
    log = folder / 'result.log'
    env = dict(isolated_env(folder), MIKUMIKUSTUDIO_TRACE_FILE=str(folder / 'host.log'))
    env['MMS_TEST_ACCESSORY_WORLD_FIXTURES' if world else 'MMS_TEST_ACCESSORY_MOTION_FIXTURES'] = '1'
    env['MMS_TEST_DISABLE_IME'] = '1'
    receipt = dict(passed=False, source=str(generator), sourceSha256=digest(generator),
                   executable=str(exe), executableSha256=digest(exe), timeoutSeconds=60,
                   receivesInput=False, completed=False)
    try:
        with private_desktop() as desktop:
            command = [str(exe), '--ordinary-global-delete-fixture', str(output), '--test-desktop=' + desktop]
            receipt.update(command=command, privateDesktop=desktop)
            with gui_test_host(command, folder, desktop, env, log, allow_windowless_exit=True) as child:
                receipt.update(pid=child.pid, observedDesktop=child.actual_desktop)
                result = child.wait(60)
                receipt.update(exitCode=result, completed=True, passed=result == 0)
        if result:
            raise RuntimeError(f'fixture generator returned {result}, see {log}')
    except Exception as error:
        receipt['error'] = repr(error)
        raise
    finally:
        receipt['sourceUnchanged'] = digest(generator) == receipt['sourceSha256']
        receipt['executableUnchanged'] = digest(exe) == receipt['executableSha256']
        receipt['passed'] = receipt['passed'] and receipt['sourceUnchanged'] and receipt['executableUnchanged']
        (folder / 'launch.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
    if not receipt['passed']:
        raise RuntimeError('Fixture generator inputs changed during private execution')
    return output


def main(world=False):
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing MikuMikuStudio.exe and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', type=Path, required=True, help='Compiled accessory host probe DLL')
    fixture = parser.add_mutually_exclusive_group(required=True)
    fixture.add_argument('--fixture-generator', type=Path, help='Built pmm_project_settings_tests.exe')
    fixture.add_argument('--fixture-dir', type=Path, help='Generated PMMs and their X and PMX resources')
    parser.add_argument('--out', type=Path, required=True, help='Output for isolated MMS startup and verification')
    parser.add_argument('--native-dx12', action='store_true', help='Require a presented frame from the default DX12 viewport')
    args = parser.parse_args()

    host = (args.host or args.install / 'MikuMikuStudio.exe').resolve()
    support = (args.support_dir or args.install or host.parent).resolve()
    dlls = tuple(support / name for name in ('MMDFacade.dll', 'MMHack.dll'))
    required = [host, args.probe, *dlls]
    if args.fixture_generator:
        required.append(args.fixture_generator)
    if args.fixture_dir:
        required.extend(args.fixture_dir / name for name in FIXTURES)
    for path in required:
        if not path.is_file():
            parser.error(f'required file does not exist: {path}')

    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='accessory-world-' if world else 'accessory-motion-', dir=args.out.resolve()))
    print(case, flush=True)
    fixtures = args.fixture_dir.resolve() if args.fixture_dir else generate(args.fixture_generator.resolve(), case, world)
    exe = Path(shutil.copy2(host, case / host.name))
    for path in dlls:
        shutil.copy2(path, case / path.name)
    (case / 'data').mkdir()
    package = case / ('PLUGINS/AccessoryWorldProbe' if world else 'PLUGINS/AccessoryMotionProbe')
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package / ('accessory_world_host_probe.dll' if world
                                                    else 'accessory_motion_host_probe.dll')))
    copied = tuple(Path(shutil.copy2(fixtures / name, case / name)) for name in FIXTURES)
    authored, native, empty, *_ = copied
    hashes = {path.name: digest(path) for path in copied}
    authored_records = pmm_records(authored)
    native_records = pmm_records(native)
    if BASE not in authored_records or POSITIVE not in authored_records or authored_records[BASE] != native_records.get(BASE) or POSITIVE in native_records:
        raise RuntimeError('authored and native fixtures must share the signed registrations and differ in positive authors')

    trace = case / 'host.log'
    argv = [str(exe)] if args.native_dx12 else [str(exe), '--dx9']
    argv.append(str(authored))
    report = {'passed': False, 'argv': argv, 'hostSha256': digest(exe), 'probeSha256': digest(plugin),
              'fixtureSha256': hashes, 'stages': []}
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = AccessoryEditor(proc)
    if world:
        editor.probe_class = 'MMSAccessoryWorldProbe'

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    def verify(probe, stage, label):
        editor.wait(lambda: editor.verify(probe, stage), label)
        report['stages'].append(label)

    try:
        main_window = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                                  if kind == 'Polygon Movie Maker' and authored.name in title), None),
                                  'ordinary authored accessory PMM startup')
        editor.api.SetWindowPos(main_window, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless accessory motion probe')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        if args.native_dx12:
            editor.wait(lambda: 'DX12 viewport presented first frame' in log(), 'native DX12 presented frame')
            report['nativeDx12Presented'] = True
        verify(probe, 1, 'startup registrations, hidden author samples, version/capability, worker and budget')
        if world:
            editor.seek(main_window, 7)
            verify(probe, 5, 'positive frozen world matrix matched the native attachment transform')
            editor.seek(main_window, -6)
            verify(probe, 6, 'negative frozen world matrix matched the native attachment transform')
            editor.seek(main_window, 0)

        resaved = case / 'accessory-motion-resaved.pmm'
        editor.save_as(main_window, resaved)
        report['savedSha256'] = digest(resaved)
        saved_records = pmm_records(resaved)
        if BASE not in saved_records or POSITIVE not in saved_records:
            raise RuntimeError('ordinary save lost attachment registrations or authoring')
        editor.open(main_window, resaved)
        verify(probe, 2, 'ordinary reopen preserved registrations and authored behavior, advanced object lifetime')
        editor.open(main_window, native)
        verify(probe, 3, 'replacement reused the slot with sparse native motion and retained the authored snapshot')
        editor.open(main_window, empty)
        verify(probe, 4, 'empty replacement removed both objects while retained pose data remained readable')
        editor.post(main_window, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        checks = CHECKS + WORLD_CHECKS if world else CHECKS
        if report['exitCode'] or any(marker not in log() for marker in checks):
            raise RuntimeError('missing accessory motion assertions or normal shutdown')
        for path in copied:
            if digest(path) != hashes[path.name] or digest(fixtures / path.name) != hashes[path.name]:
                raise RuntimeError(f'input changed: {path.name}')
        if digest(resaved) != report['savedSha256']:
            raise RuntimeError('ordinary open modified the saved PMM')
        report['checks'] = checks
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
