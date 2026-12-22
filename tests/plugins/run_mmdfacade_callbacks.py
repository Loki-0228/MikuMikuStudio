"""Windows x64 Release callback matrix; uses isolated copies, never a user install."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


DUPLICATE_MODES = ('duplicate-zh', 'duplicate-en', 'duplicate-ja', 'invalid-manifest')
DUPLICATE_ID = 'io.github.mmd-next.bullet3-mms'


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--output-parent', type=Path, help='Directory for isolated test installations and results')
    parser.add_argument('--modes', nargs='+', help='Run selected modes, including opt-in device-only for --reset-abi')
    parser.add_argument('--observer-abi', type=int, choices=[3, 4], default=3)
    parser.add_argument('--reset-abi', type=int, choices=[1, 2], default=2)
    parser.add_argument('--effects', action='store_true', help='ABI4 effect callback suite')
    parser.add_argument('--private-desktop', action='store_true', help='Verify each host on a non-input Windows desktop')
    parser.add_argument('--d3d9ex', action='store_true', help='Use an explicit D3D9Ex device for Effect compilation')
    args = parser.parse_args()
    if args.effects and args.reset_abi != 2:
        parser.error('effect fixture requires reset ABI 2')
    if args.d3d9ex and not args.effects:
        parser.error('--d3d9ex requires --effects')
    if args.private_desktop:
        sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
        from private_ui_desktop import gui_test_host, private_desktop
    build = args.build.resolve()
    root = Path(tempfile.mkdtemp(prefix='mmdfacade-callbacks-', dir=args.output_parent or build.parent))
    cases = []
    modes = ['enabled', 'disabled', 'unsupported', 'wrong-version', 'create-null', 'create-throw', 'throw', 'post-throw', 'stop', 'title-stop', 'peer', 'array', 'window-stop', 'window-throw', 'queue-stop', 'queue-throw', 'filter-stop', 'filter-throw', 'mouse-stop', 'mouse-throw', 'key-stop', 'key-throw', 'nested-stop', 'nested-throw', 'cwp-stop', 'cwp-throw']
    if args.effects:
        args.observer_abi = 4
        modes = ['effect', 'pre-throw', 'pre-stop', 'post-throw', 'post-stop', 'array', 'late-d3dx-w', 'late-d3dx-exw']
    if args.modes:
        if not args.effects:
            modes.append('device-only')
            modes.extend(DUPLICATE_MODES)
        if any(mode not in modes for mode in args.modes):
            parser.error('unknown matrix mode')
        modes = list(dict.fromkeys(args.modes))
    for mode in modes:
        observer_abi = None if mode == 'device-only' else args.observer_abi
        for layout in ['PLUGINS/LEGACY', 'PLUGINS/legacy-mmdplugin', 'legacy-mmdplugin']:
            for name in ['MikuMikuDance.exe', 'Renamed Studio.exe', '中文工作室.exe']:
                directory = root / str(len(cases))
                directory.mkdir()
                exe = directory / name
                test_exe = 'legacy_effect_callback_tests.exe' if args.effects else 'legacy_callback_tests.exe'
                shutil.copy2(build / 'tests/Release' / test_exe, exe)
                shutil.copy2(build / 'Release/MMDFacade.dll', directory)
                provider = directory / layout / 'MMDPlugin.dll'
                provider.parent.mkdir(parents=True)
                provider.write_bytes(b'Independent MMDPlugin files are ignored by MMS')
                ids = []
                fixtures = [(args.reset_abi, 'reset.dll', f'device_reset_v{args.reset_abi}')]
                if observer_abi is not None:
                    fixtures.append((observer_abi, 'observer.dll', f'window_observer_v{observer_abi}'))
                if mode == 'peer':
                    fixtures.append((args.observer_abi, 'observer-peer.dll', f'window_observer_v{args.observer_abi}'))
                for abi, dll, profile in fixtures:
                    suffix = '-peer' if dll == 'observer-peer.dll' else ''
                    package = directory / 'PLUGINS' / f'fixture{abi}{suffix}'
                    package.mkdir(parents=True)
                    dup_abi = args.reset_abi if mode in DUPLICATE_MODES else abi
                    variant = f'array{dup_abi}' if mode == 'array' and abi == args.observer_abi else f'v{dup_abi}'
                    shutil.copy2(build / f'tests/plugins/callbacks/Release/legacy_callback_fixture_{variant}.dll', package / dll)
                    identity = DUPLICATE_ID if mode in DUPLICATE_MODES else f'test.fixture{abi}{suffix}'
                    ids.append(identity)
                    eff_profile = f'device_reset_v{args.reset_abi}' if mode in DUPLICATE_MODES else (profile if mode != 'unsupported' else 'full_abi4')
                    manifest = dict(schemaVersion=1, id=identity, name=identity, version='1.0.0',
                                    kind='legacy_mmdplugin', profile=eff_profile,
                                    entry=dll, sha256=hashlib.sha256((package / dll).read_bytes()).hexdigest(),
                                    architecture='x64', minWindows='6.1.0', reloadPolicy='restart')
                    (package / 'plugin.json').write_text(json.dumps(manifest), encoding='utf-8')
                if mode == 'invalid-manifest':
                    invalid = directory / 'PLUGINS' / '坏插件_日本語😀'
                    invalid.mkdir()
                    bad = dict(manifest, id='test.invalid-profile', profile='full_abi4')
                    shutil.copy2(package / dll, invalid / dll)
                    (invalid / 'plugin.json').write_text(json.dumps(bad), encoding='utf-8')
                (directory / 'PLUGINS/config.json').write_text(json.dumps(dict(schemaVersion=1, maxDepth=3,
                    disabledPlugins=ids if mode == 'disabled' else [])), encoding='utf-8')
                import os
                env = os.environ.copy()
                env.pop('MMS_PLUGIN_TEST_DIR', None)
                env.pop('MMDFACADE_TEST_EFFECT', None)
                if args.effects:
                    env['MMDFACADE_TEST_EFFECT'] = str({'effect': 1, 'pre-throw': 2, 'pre-stop': 3,
                        'post-throw': 4, 'post-stop': 5, 'array': 1, 'late-d3dx-w': 1, 'late-d3dx-exw': 1}[mode])
                    env['MMS_CACHE_MANAGER_DIR'] = str(directory / 'cache')
                    env['MMS_CACHE_MANAGER_SETTINGS'] = str(directory / 'cache-settings.json')
                    env['MMS_EFFECT_CACHE_DIR'] = str(directory / 'cache/MME')
                    env.pop('MMS_EFFECT_CACHE_DISABLE', None)
                env.pop('MMDFACADE_TEST_WRONG_VERSION', None)
                env.pop('MMDFACADE_TEST_THROW', None)
                env.pop('MMDFACADE_TEST_POST_THROW', None)
                env.pop('MMDFACADE_TEST_TITLE_THROW', None)
                env.pop('MMDFACADE_TEST_PEER', None)
                for flag in ['PEER_THROW', 'ARRAY_NULL', 'ARRAY_COUNT', 'OBSERVER_RESET_THROW', 'OBSERVER_POST_RESET_THROW', 'FACTORY_NULL', 'FACTORY_THROW', 'RENDER_THROW']:
                    env.pop(f'MMDFACADE_TEST_{flag}', None)
                if mode in ['create-null', 'create-throw']:
                    env['MMDFACADE_TEST_FACTORY_' + ('NULL' if mode == 'create-null' else 'THROW')] = '1'
                if mode in ['peer', 'array']:
                    env['MMDFACADE_TEST_PEER'] = '1'
                if mode == 'wrong-version':
                    env['MMDFACADE_TEST_WRONG_VERSION'] = '1'
                env['MIKUMIKUSTUDIO_TRACE_FILE'] = str(directory / 'runtime.log')
                command = [str(exe), mode, '--d3d9ex' if args.d3d9ex else str(args.reset_abi)]
                desktop = observed = launch_error = None
                if args.private_desktop:
                    log = directory / 'private-process.log'
                    code = None
                    try:
                        with private_desktop() as desktop:
                            command += ['--expect-private-desktop', desktop]
                            with gui_test_host(command, directory, desktop, env, log, allow_windowless_exit=True) as process:
                                code = process.wait(45)
                                observed = process.actual_desktop
                    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as exc:
                        launch_error = str(exc)
                    run = subprocess.CompletedProcess(command, code, log.read_bytes() if log.exists() else b'',
                                                      (launch_error or '').encode('utf-8'))
                else:
                    run = subprocess.run(command, cwd=directory, env=env, capture_output=True,
                                         timeout=45, creationflags=subprocess.CREATE_NO_WINDOW)
                (directory / 'result.log').write_bytes(run.stdout + run.stderr)
                trace = (directory / 'runtime.log').read_text(encoding='utf-8', errors='replace') if (directory / 'runtime.log').exists() else ''
                required = {'unsupported': 'unsupported legacy MMDPlugin profile',
                            'wrong-version': 'version does not match', 'create-null': 'factory refused the host',
                            'create-throw': 'reset factory fixture'}.get(mode)
                if mode in DUPLICATE_MODES:
                    required = f'{DUPLICATE_ID}: duplicate plugin identity; select one installed copy'
                worker_assertions = []
                if args.effects and mode in ('effect', 'array'):
                    scope = 'migrated' if mode == 'array' else 'ordinary'
                    worker_assertions = [
                        'Same-frame rows PASS: 1 -> 10, nested lease retained',
                        f'PASS worker getter isolation, recursive reads, fresh scene, rejected write and post-unload forwarding ({scope})',
                        f'PASS immediate camera publication WndProc ({scope})',
                        f'PASS immediate camera publication GetDesc ({scope})',
                        *(f'method hook lifecycle mode={i} passed' for i in (4, 5, 6)),
                    ]
                output = (run.stdout + run.stderr).decode('utf-8', errors='replace')
                missing = [marker for marker in worker_assertions if marker not in output]
                passed = run.returncode == 0 and (not required or required in trace) and not missing
                if mode == 'invalid-manifest':
                    passed = passed and '坏插件_日本語😀\\plugin.json: unsupported legacy MMDPlugin profile' in trace
                if mode == 'device-only':
                    passed = passed and f'PASS device-only ABI {args.reset_abi} without observer hooks' in output.splitlines()
                late_entry = {'late-d3dx-w': 'W', 'late-d3dx-exw': 'ExW'}.get(mode)
                verified_late = None
                if late_entry:
                    marker = f'PASS late D3DX42 {late_entry}-first callbacks and native post-stop compilation'
                    verified_late = marker in output.splitlines()
                    passed = passed and verified_late
                verified = None
                if args.private_desktop:
                    verified = desktop is not None and f'Verified non-input desktop: {desktop}' in output.splitlines()
                    passed = passed and verified and launch_error is None
                cases.append(dict(mode=mode, observerAbi=observer_abi, resetAbi=args.reset_abi, layout=layout, exe=name, exitCode=run.returncode,
                                  passed=bool(passed), directory=str(directory), desktop=desktop,
                                  d3d9ex=args.d3d9ex or (args.private_desktop and not args.effects and mode != 'device-only'),
                                  missingWorkerAssertions=missing, observedWindowDesktop=observed,
                                  verifiedNonInputDesktop=verified, verifiedLateCompiler=verified_late, launchError=launch_error))
                print(mode, layout, name, passed, flush=True)
                if not passed:
                    print((run.stdout + run.stderr).decode('utf-8', errors='replace'), trace[-2000:], flush=True)
                    break
            if not cases[-1]['passed']:
                break
        if not cases[-1]['passed']:
            break
    report = dict(passed=len(cases) == len(modes) * 9 and all(c['passed'] for c in cases),
                  observerAbi=None if modes == ['device-only'] else args.observer_abi, resetAbi=args.reset_abi,
                  effects=args.effects, modes=modes, cases=cases)
    (root / 'summary.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    print(root / 'summary.json')
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
