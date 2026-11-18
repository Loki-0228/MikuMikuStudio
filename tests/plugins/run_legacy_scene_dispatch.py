"""Actual host dispatch against an unregistered reference-header DLL, without JSON."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--build', type=Path, required=True)
parser.add_argument('--mode', action='append', help='run only named cases')
args = parser.parse_args()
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
    provider = directory / 'PLUGINS/LEGACY/MMDPlugin.dll'
    provider.parent.mkdir(parents=True)
    shutil.copy2(build / 'Release/PLUGINS/LEGACY/MMDPlugin.dll', provider)
    env = os.environ.copy()
    for key in ('MMS_PLUGIN_TEST_DIR', 'MMS_TEST_SCENE_STOP_THROW', 'MMS_TEST_SCENE_FACTORY_WRITE', 'MMS_TEST_SCENE_FACTORY_THROW', 'MMS_TEST_SCENE_TITLE_WRITE'):
        env.pop(key, None)
    env['MMS_CACHE_MANAGER_DIR'] = str(directory / 'cache')
    env['MMS_CACHE_MANAGER_SETTINGS'] = str(directory / 'cache-settings.json')
    run = subprocess.run([str(exe), mode], cwd=directory, env=env, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True, encoding='utf-8', errors='replace', timeout=60)
    (directory / 'result.log').write_text(run.stdout, encoding='utf-8')
    case = dict(mode=mode, passed=run.returncode == 0 and 'PASS real manifestless' in run.stdout,
                exitCode=run.returncode, manifestFiles=[str(p) for p in package.rglob('*.json')])
    case['passed'] = case['passed'] and not case['manifestFiles']
    cases.append(case)
    print(json.dumps(case), flush=True)
    if not case['passed']:
        print(run.stdout, flush=True)
        break
report = dict(passed=len(cases) == len(modes) and all(c['passed'] for c in cases), cases=cases,
              exeSha256=hashlib.sha256((build / 'Release/legacy_scene_dispatch_tests.exe').read_bytes()).hexdigest(),
              fixtureSha256=hashlib.sha256((build / 'Release/legacy_scene_dispatch_fixture.dll').read_bytes()).hexdigest())
(root / 'summary.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
print(root / 'summary.json')
raise SystemExit(0 if report['passed'] else 1)
