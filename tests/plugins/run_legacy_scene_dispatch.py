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
if args.private_desktop:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from private_ui_desktop import gui_test_host, private_desktop
build = args.build.resolve()
assert b'GetModuleHandleW\0' not in (build / 'Release/native_auto_dependency.dll').read_bytes(), 'dependency must exercise optional absent getter import'
root = Path(tempfile.mkdtemp(prefix='legacy-scene-dispatch-', dir=build.parent))
cases = []
modes = ('normal', 'nested', 'explicit', 'reload', 'cached', 'throw', 'unsupported', 'stop', 'device', 'stop-throw',
         'title-stop', 'factory-write', 'factory-throw', 'title-refresh',
         'effect-normal', 'effect-window', 'effect-recursive', 'effect-throw', 'effect-unsupported', 'effect-stop',
         'effect-worker', 'effect-busy', 'effect-refresh', 'effect-window-stop', 'morph-ui', 'light-ui', 'timeline-history-gap', 'timeline-ui', 'timeline-signed-ui', 'global-key-move', 'display-key-move', 'bone-key-move', 'morph-key-move', 'model-key-move', 'signed-key-move')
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
    shutil.copy2(build / 'Release/legacy_scene_dispatch_fixture.dll', package / 'candidate.dll')
    shutil.copy2(build / 'Release/native_auto_dependency.dll', package / 'native_auto_dependency.dll')
    shutil.copy2(build / 'Release/MMDFacade.dll', directory)
    env = os.environ.copy()
    for key in ('MMS_PLUGIN_TEST_DIR', 'MMS_TEST_SCENE_STOP_THROW', 'MMS_TEST_SCENE_FACTORY_WRITE', 'MMS_TEST_SCENE_FACTORY_THROW', 'MMS_TEST_SCENE_TITLE_WRITE'):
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
    case = dict(mode=mode, passed=code == 0 and 'PASS real manifestless' in output,
                exitCode=code, log=str(log), manifestFiles=[str(p) for p in package.rglob('*.json')])
    if args.private_desktop:
        case.update(desktop=desktop, observedWindowDesktop=observed, verifiedNonInputDesktop=verified, launchError=error)
        case['passed'] = case['passed'] and verified and error is None
    case['passed'] = case['passed'] and not case['manifestFiles']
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
