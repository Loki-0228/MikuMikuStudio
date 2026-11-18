"""Observe ABI4 effect callbacks during the existing real MME PMM roundtrip."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--fixture', type=Path, required=True)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--ainakawari-app', type=Path, required=True)
    parser.add_argument('--device-bridge', action='store_true', help='Require current MMHack and paired viewport/render-state device callbacks')
    parser.add_argument('--manifestless', action='store_true', help='Load the unregistered observer through generic automatic discovery')
    parser.add_argument('--accessory-memory', action='store_true', help='Require real accessory snapshot records and owned CPU arrays')
    parser.add_argument('--ordinary-getter', action='store_true', help='Check the reference ABI getter through normal startup and PMM reopen')
    parser.add_argument('--exe', type=Path, help='Use this host executable for a baseline comparison')
    args = parser.parse_args()
    build, fixture = args.build.resolve(), args.fixture.resolve()
    exe = args.exe.resolve() if args.exe else build / 'Release/MikuMikuStudio.exe'
    provider = fixture / 'PLUGINS/LEGACY/MMDPlugin.dll'
    expected_provider = build / 'Release/PLUGINS/LEGACY/MMDPlugin.dll'
    if provider.read_bytes() != expected_provider.read_bytes():
        raise RuntimeError('Disposable fixture needs the matching MMDPlugin.dll before this run')
    if args.device_bridge and (fixture / 'MMHack.dll').read_bytes() != (build / 'Release/MMHack.dll').read_bytes():
        raise RuntimeError('Device bridge probe requires the matching disposable MMHack.dll')
    record = Path(tempfile.mkdtemp(prefix='legacy-effect-product-', dir=build.parent))
    package = fixture / 'PLUGINS/test-effect-observer-v4'
    package.mkdir()  # Refuse to replace a pre-existing package.
    generated = []
    getter_package = None
    try:
        dll = package / 'observer.dll'
        shutil.copy2(build / 'tests/plugins/callbacks/Release/legacy_callback_fixture_v4.dll', dll)
        generated.append((dll, dll.read_bytes()))
        manifest = dict(schemaVersion=1, id='test.effect-observer-v4', name='Effect callback probe', version='1.0.0',
                        kind='legacy_mmdplugin', profile='window_observer_v4', entry=dll.name,
                        sha256=hashlib.sha256(dll.read_bytes()).hexdigest(), architecture='x64',
                        minWindows='6.1.0', reloadPolicy='restart')
        configuration = package / 'plugin.json'
        if not args.manifestless:
            configuration.write_text(json.dumps(manifest), encoding='utf-8')
            generated.append((configuration, configuration.read_bytes()))
        for path, _ in generated:
            shutil.copy2(path, record / path.name)
        trace = record / 'effect-callbacks.tsv'
        env = os.environ.copy()
        env.update(MMDFACADE_TEST_EFFECT='8', MMS_EFFECT_FIXTURE_TRACE=str(trace))
        env.pop('MMS_TEST_ORDINARY_GETTER', None)
        if args.ordinary_getter:
            getter = fixture / 'PLUGINS/test-ordinary-scene-getter'
            getter.mkdir()
            getter_package = getter
            for source in ['legacy_scene_dispatch_fixture.dll', 'native_auto_dependency.dll']:
                target = getter_package / source
                shutil.copy2(build / 'Release' / source, target)
                generated.append((target, target.read_bytes()))
                shutil.copy2(target, record / source)
            env['MMS_TEST_ORDINARY_GETTER'] = '1'
        env.pop('MMS_TEST_DEVICE_BRIDGE', None)
        if args.device_bridge:
            env['MMS_TEST_DEVICE_BRIDGE'] = '1'
        for key in ('MMDFACADE_TEST_WRONG_VERSION', 'MMDFACADE_TEST_PEER', 'MMDFACADE_TEST_PEER_THROW',
                    'MMDFACADE_TEST_TITLE_THROW', 'MMDFACADE_TEST_ARRAY_NULL', 'MMDFACADE_TEST_ARRAY_COUNT'):
            env.pop(key, None)
        command = [sys.executable, str(Path(__file__).with_name('run_legacy_memory_snapshot.py')),
                   '--fixture', str(fixture), '--exe', str(exe),
                   '--project', str(args.project.resolve()), '--ainakawari-app', str(args.ainakawari_app.resolve()),
                   '--write-roundtrip', '--check-geometry']
        if args.accessory_memory:
            command.append('--check-accessories')
        if args.ordinary_getter:
            command.append('--check-ordinary-getter')
        run = subprocess.run(command, env=env, capture_output=True, timeout=240,
                             creationflags=subprocess.CREATE_NO_WINDOW)
        (record / 'result.log').write_bytes(run.stdout + run.stderr)
        rows = [line.split('\t', 3) for line in trace.read_text(encoding='utf-8').splitlines()] if trace.exists() else []
        stacks, failures = {}, []
        pre, post, methods = 0, 0, 0
        device_phases = {}
        for phase, result, thread, source in rows:
            stack = stacks.setdefault(thread, [])
            if phase == '90':
                pre += 1
                stack.append(source)
            elif phase == '91':
                post += 1
                if not stack or stack.pop() != source:
                    failures.append(dict(reason='unpaired callback', source=source))
                if int(result, 16) & 0x80000000:
                    failures.append(dict(reason='compiler failure', source=source, result=result))
            elif phase == '97':
                methods += 1
                if int(result, 16) & 0x80000000:
                    failures.append(dict(reason='Effect method failure', source=source, result=result))
            elif args.device_bridge and phase in ['1000', '1001', '1002', '1003']:
                device_phases[phase] = device_phases.get(phase, 0) + 1
                if int(result, 16) & 0x80000000:
                    failures.append(dict(reason='device method failure', source=source, result=result))
            else:
                failures.append(dict(reason='unknown phase', phase=phase))
        if args.device_bridge and device_phases != {str(i): 1 for i in range(1000, 1004)}:
            failures.append(dict(reason='missing/duplicate device callback phase', observed=device_phases))
        if args.manifestless and configuration.exists():
            failures.append(dict(reason='automatic loading wrote a package manifest'))
        report = dict(accessoryMemory=args.accessory_memory, manifestless=args.manifestless, ordinaryGetter=args.ordinary_getter,
                      passed=run.returncode == 0 and pre > 0 and pre == post and methods > 0 and not failures and not any(stacks.values()),
                      exitCode=run.returncode, preCallbacks=pre, postCallbacks=post,
                      effectMethodCallbacks=methods, deviceCallbacks=device_phases,
                      mmhackSha256=hashlib.sha256((fixture / "MMHack.dll").read_bytes()).hexdigest(),
                      threads=list(stacks), sources=sorted({r[3] for r in rows}), failures=failures,
                      exeSha256=hashlib.sha256(exe.read_bytes()).hexdigest(),
                      providerSha256=hashlib.sha256(provider.read_bytes()).hexdigest())
        (record / 'summary.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
        print(run.stdout.decode('utf-8', errors='replace'))
        print(json.dumps({k: v for k, v in report.items() if k != 'sources'}, ensure_ascii=False))
        print(record / 'summary.json')
        return 0 if report['passed'] else 1
    finally:
        # Delete only the exact files created here, after checking that nobody
        # replaced them. Keep the archived manifest and DLL with the report.
        for path, contents in reversed(generated):
            if path.exists() and path.read_bytes() == contents:
                path.unlink()
        if package.exists() and not any(package.iterdir()):
            package.rmdir()
        if getter_package is not None and not any(getter_package.iterdir()):
            getter_package.rmdir()


if __name__ == '__main__':
    raise SystemExit(main())
