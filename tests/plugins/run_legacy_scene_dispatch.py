"""Actual host dispatch against an unregistered reference-header DLL, without JSON."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--build', type=Path, required=True)
parser.add_argument('--mode', action='append', help='run only named cases')
parser.add_argument('--private-desktop', action='store_true', help='Run each host on a verified non-input Windows desktop')
args = parser.parse_args()
if args.mode and 'ordinary-pose' in args.mode and not args.private_desktop:
    parser.error('ordinary-pose requires --private-desktop')
if args.private_desktop:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from private_ui_desktop import gui_test_host, private_desktop
build = args.build.resolve()
assert b'GetModuleHandleW\0' not in (build / 'Release/native_auto_dependency.dll').read_bytes(), 'dependency must exercise optional absent getter import'
root = Path(tempfile.mkdtemp(prefix='legacy-scene-dispatch-', dir=build.parent))
cases = []
modes = ('normal', 'listener', 'listener-stop', 'drop', 'file-sdk', 'file-throw', 'file-stop', 'file-native-stop',
         'save-forward', 'save-chain', 'save-owners', 'save-observe', 'save-redirect', 'save-divert', 'save-fallback', 'save-short', 'save-stop', 'save-throw', 'save-close',
         'nested', 'explicit', 'reload', 'cached', 'throw', 'unsupported', 'stop', 'device', 'stop-throw',
         'title-stop', 'factory-write', 'factory-throw', 'title-refresh',
         'factory-null', 'start-null', 'factory-busy', 'factory-valid',
         'effect-normal', 'effect-window', 'effect-recursive', 'effect-throw', 'effect-unsupported', 'effect-stop',
         'effect-worker', 'effect-selection', 'effect-rows', 'effect-members', 'effect-marquee', 'effect-busy', 'effect-refresh', 'effect-window-stop',
         'morph-ui', 'light-ui', 'timeline-history-gap', 'timeline-ui', 'timeline-signed-ui', 'global-key-move',
         'display-key-move', 'bone-key-move', 'morph-key-move', 'model-key-move', 'signed-key-move')
if args.private_desktop:
    modes += ('ordinary-pose',)
if args.mode:
    unknown = set(args.mode) - set(modes)
    if unknown:
        parser.error('unknown modes: ' + ', '.join(sorted(unknown)))
    modes = tuple(args.mode)
for mode in modes:
    directory = root / mode
    package = directory / 'PLUGINS' / 'third-party'
    package.mkdir(parents=True)
    exe = directory / '中文场景宿主.exe'
    shutil.copy2(build / 'Release/legacy_scene_dispatch_tests.exe', exe)
    fixture = 'legacy_scene_listener_fixture.dll' if mode.startswith('listener') else 'legacy_scene_dispatch_fixture.dll'
    shutil.copy2(build / 'Release' / fixture, package / 'candidate.dll')
    if mode in ('save-chain', 'save-owners'):
        shutil.copy2(build / 'Release/legacy_scene_dispatch_fixture.dll', package / 'second.dll')
    shutil.copy2(build / 'Release/native_auto_dependency.dll', package / 'native_auto_dependency.dll')
    shutil.copy2(build / 'Release/MMDFacade.dll', directory)
    env = os.environ.copy()
    for key in tuple(env):
        if key.startswith('MMS_TEST_ORDINARY_'):
            del env[key]
    for key in ('MMS_PLUGIN_TEST_DIR', 'MMS_TEST_SCENE_STOP_THROW', 'MMS_TEST_SCENE_FACTORY_WRITE', 'MMS_TEST_SCENE_FACTORY_THROW', 'MMS_TEST_SCENE_TITLE_WRITE', 'MMS_TEST_SCENE_FILE_SDK'):
        env.pop(key, None)
    env['MMS_CACHE_MANAGER_DIR'] = str(directory / 'cache')
    env['MMS_CACHE_MANAGER_SETTINGS'] = str(directory / 'cache-settings.json')
    command = [str(exe), mode]
    log = directory / 'result.log'
    desktop = observed = None
    error = None
    if args.private_desktop:
        code = None
        try:
            with private_desktop() as desktop, gui_test_host(
                    command + ['--expect-private-desktop', desktop], directory, desktop, env, log,
                    allow_windowless_exit=True) as child:
                code = child.wait(60)
                observed = child.actual_desktop
        except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as exc:
            error = str(exc)
        output = log.read_text(encoding='utf-8', errors='replace') if log.exists() else ''
        if error:
            with log.open('a', encoding='utf-8') as stream:
                stream.write(f'\n{error}\n')
        verified = desktop is not None and f'Verified non-input desktop: {desktop}' in output.splitlines()
    else:
        run = subprocess.run(command, cwd=directory, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             text=True, encoding='utf-8', errors='replace', timeout=60)
        code, output = run.returncode, run.stdout
        log.write_text(output, encoding='utf-8')
        verified = False
    case = dict(mode=mode, fixtureSha256=hashlib.sha256((build / 'Release' / fixture).read_bytes()).hexdigest(),
                passed=code == 0 and 'PASS real manifestless' in output,
                exitCode=code, log=str(log), manifestFiles=[str(p) for p in package.rglob('*.json')])
    if args.private_desktop:
        case.update(desktop=desktop, observedWindowDesktop=observed, verifiedNonInputDesktop=verified, launchError=error)
        case['passed'] = case['passed'] and verified and error is None
    case['passed'] = case['passed'] and not case['manifestFiles']
    if mode == 'ordinary-pose':
        case['passed'] = case['passed'] and all(marker in output for marker in (
            'PASS atomic mixed pose and morph', 'PASS explicit bone edit bytes, atomic pose and morph, rejection and unloaded replay',
            'PASS ordinary bone pool payload, selection, links, reuse, occupancy rejection and unloaded history'))
    cases.append(case)
    print(json.dumps(case), flush=True)
    if not case['passed']:
        print(error or output, flush=True)
        break
report = dict(passed=len(cases) == len(modes) and all(c['passed'] for c in cases), privateDesktop=args.private_desktop, cases=cases,
              exeSha256=hashlib.sha256((build / 'Release/legacy_scene_dispatch_tests.exe').read_bytes()).hexdigest(),
              fixtureSha256=hashlib.sha256((build / 'Release/legacy_scene_dispatch_fixture.dll').read_bytes()).hexdigest())
(root / 'summary.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
print(root / 'summary.json')
raise SystemExit(0 if report['passed'] else 1)
