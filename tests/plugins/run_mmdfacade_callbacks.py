"""Windows x64 Release callback matrix; uses isolated copies, never a user install."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--modes', nargs='+', help='Run only selected matrix modes')
    parser.add_argument('--observer-abi', type=int, choices=[3, 4], default=3)
    parser.add_argument('--reset-abi', type=int, choices=[1, 2], default=2)
    parser.add_argument('--effects', action='store_true', help='ABI4 effect callback suite')
    args = parser.parse_args()
    if args.effects and args.reset_abi != 2:
        parser.error('effect fixture requires reset ABI 2')
    build = args.build.resolve()
    root = Path(tempfile.mkdtemp(prefix='mmdfacade-callbacks-', dir=build.parent))
    cases = []
    modes = ['enabled', 'disabled', 'missing', 'unsupported', 'wrong-version', 'create-null', 'create-throw', 'throw', 'post-throw', 'stop', 'title-stop', 'peer', 'array', 'window-stop', 'window-throw', 'queue-stop', 'queue-throw', 'filter-stop', 'filter-throw', 'mouse-stop', 'mouse-throw', 'key-stop', 'key-throw', 'nested-stop', 'nested-throw', 'cwp-stop', 'cwp-throw']
    if args.effects:
        args.observer_abi = 4
        modes = ['effect', 'pre-throw', 'pre-stop', 'post-throw', 'post-stop', 'array']
    if args.modes:
        if any(mode not in modes for mode in args.modes):
            parser.error('unknown matrix mode')
        modes = list(dict.fromkeys(args.modes))
    for mode in modes:
        for layout in ['PLUGINS/LEGACY', 'PLUGINS/legacy-mmdplugin', 'legacy-mmdplugin']:
            for name in ['MikuMikuDance.exe', 'Renamed Studio.exe', '中文工作室.exe']:
                directory = root / str(len(cases))
                directory.mkdir()
                exe = directory / name
                test_exe = 'legacy_effect_callback_tests.exe' if args.effects else 'legacy_callback_tests.exe'
                shutil.copy2(build / 'tests/Release' / test_exe, exe)
                if mode != 'missing':
                    provider = directory / layout / 'MMDPlugin.dll'
                    provider.parent.mkdir(parents=True)
                    shutil.copy2(build / 'Release/PLUGINS/LEGACY/MMDPlugin.dll', provider)
                ids = []
                fixtures = [(args.reset_abi, 'reset.dll', f'device_reset_v{args.reset_abi}'), (args.observer_abi, 'observer.dll', f'window_observer_v{args.observer_abi}')]
                if mode == 'peer':
                    fixtures.append((args.observer_abi, 'observer-peer.dll', f'window_observer_v{args.observer_abi}'))
                for abi, dll, profile in fixtures:
                    suffix = '-peer' if dll == 'observer-peer.dll' else ''
                    package = directory / 'PLUGINS' / f'fixture{abi}{suffix}'
                    package.mkdir(parents=True)
                    variant = f'array{abi}' if mode == 'array' and abi == args.observer_abi else f'v{abi}'
                    shutil.copy2(build / f'tests/plugins/callbacks/Release/legacy_callback_fixture_{variant}.dll', package / dll)
                    identity = f'test.fixture{abi}{suffix}'
                    ids.append(identity)
                    manifest = dict(schemaVersion=1, id=identity, name=identity, version='1.0.0',
                                    kind='legacy_mmdplugin', profile=profile if mode != 'unsupported' else 'full_abi4',
                                    entry=dll, sha256=hashlib.sha256((package / dll).read_bytes()).hexdigest(),
                                    architecture='x64', minWindows='6.1.0', reloadPolicy='restart')
                    (package / 'plugin.json').write_text(json.dumps(manifest), encoding='utf-8')
                (directory / 'PLUGINS/config.json').write_text(json.dumps(dict(schemaVersion=1, maxDepth=3,
                    disabledPlugins=ids if mode == 'disabled' else [])), encoding='utf-8')
                import os
                env = os.environ.copy()
                env.pop('MMDFACADE_TEST_EFFECT', None)
                if args.effects:
                    env['MMDFACADE_TEST_EFFECT'] = str({'effect': 1, 'pre-throw': 2, 'pre-stop': 3,
                        'post-throw': 4, 'post-stop': 5, 'array': 1}[mode])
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
                run = subprocess.run([str(exe), mode, str(args.reset_abi)], cwd=directory, env=env, capture_output=True,
                                     timeout=45, creationflags=subprocess.CREATE_NO_WINDOW)
                (directory / 'result.log').write_bytes(run.stdout + run.stderr)
                trace = (directory / 'runtime.log').read_text(encoding='utf-8', errors='replace') if (directory / 'runtime.log').exists() else ''
                required = {'missing': 'startup failed', 'unsupported': 'unsupported legacy MMDPlugin profile',
                            'wrong-version': 'version does not match', 'create-null': 'factory refused the host',
                            'create-throw': 'reset factory fixture'}.get(mode)
                passed = run.returncode == 0 and (not required or required in trace)
                cases.append(dict(mode=mode, observerAbi=args.observer_abi, resetAbi=args.reset_abi, layout=layout, exe=name, exitCode=run.returncode,
                                  passed=bool(passed), directory=str(directory)))
                print(mode, layout, name, passed, flush=True)
                if not passed:
                    print((run.stdout + run.stderr).decode('utf-8', errors='replace'), trace[-2000:], flush=True)
                    break
            if not cases[-1]['passed']:
                break
        if not cases[-1]['passed']:
            break
    report = dict(passed=len(cases) == len(modes) * 9 and all(c['passed'] for c in cases), observerAbi=args.observer_abi, resetAbi=args.reset_abi, effects=args.effects, modes=modes, cases=cases)
    (root / 'summary.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    print(root / 'summary.json')
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
