"""Isolated real host startup for unregistered legacy DLLs, with no package JSON."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--build', type=Path, required=True)
args = parser.parse_args()
build = args.build.resolve()
root = Path(tempfile.mkdtemp(prefix='legacy-manifestless-', dir=build.parent))
cases = []
variants = [(f'v{i}', i, False, 'normal') for i in range(1, 5)]
variants += [(f'array{i}', i, True, 'normal') for i in (3, 4)]
variants += [('v3', 3, False, mode) for mode in ('process-owned', 'process-throw')]
variants += [('array3', 3, True, 'bad-pair')]
variants += [('multi', 4, False, mode) for mode in ('normal', 'bad-version', 'bad-factory', 'bad-pair')]
for variant, abi, array, mode in variants:
    for layout in ('LEGACY/group', 'third-party'):
        for exe_name in ('MikuMikuStudio.exe', '中文宿主.exe'):
            directory = root / str(len(cases))
            package = directory / 'PLUGINS' / layout
            package.mkdir(parents=True)
            shutil.copy2(build / 'tests/Release/legacy_manifestless_tests.exe', directory / exe_name)
            shutil.copy2(build / 'Release/MMDFacade.dll', directory)
            source = (build / 'Release/legacy_auto_multi_fixture.dll' if variant == 'multi' else
                      build / 'tests/plugins/callbacks/Release' / f'legacy_callback_fixture_{variant}.dll')
            candidate = package / 'candidate.dll'
            shutil.copy2(source, candidate)
            if variant == 'multi':
                shutil.copy2(build / 'Release/native_auto_dependency.dll', package / 'native_auto_dependency.dll')
            if mode in ('bad-pair', 'process-owned', 'process-throw'):
                binary = candidate.read_bytes()
                # Keep the fixture's PE name table sorted for binary search.
                names = (b'destroy2', b'destroy4') if variant == 'multi' else (
                    b'destroyArray3' if array else b'destroy3',)
                for name in names:
                    assert name + b'\0' in binary
                    binary = binary.replace(name + b'\0', name[:-1] + bytes([name[-1] - 1, 0]))
                candidate.write_bytes(binary)
            env = os.environ.copy()
            for key in list(env):
                if key.startswith('MMDFACADE_TEST_') or key in ('MMS_TEST_AUTOMATIC_VERSION', 'MMS_TEST_DEVICE_BRIDGE'):
                    env.pop(key)
            if mode == 'process-throw':
                env['MMDFACADE_TEST_OBSERVER_RESET_THROW'] = '1'
            if array:
                env['MMDFACADE_TEST_PEER'] = '1'
            if mode in ('bad-version', 'bad-factory'):
                env['MMS_TEST_AUTOMATIC_VERSION'] = '99' if mode == 'bad-version' else '3'
            env['MIKUMIKUSTUDIO_TRACE_FILE'] = str(directory / 'runtime.log')
            run = subprocess.run([str(directory / exe_name), str(abi), str(int(array)), mode], cwd=directory,
                                 env=env, capture_output=True, timeout=45, creationflags=subprocess.CREATE_NO_WINDOW)
            (directory / 'result.log').write_bytes(run.stdout + run.stderr)
            no_manifests = not list((directory / 'PLUGINS').rglob('plugin.json'))
            passed = run.returncode == 0 and no_manifests
            cases.append(dict(variant=variant, abi=abi, array=array, mode=mode, layout=layout, exe=exe_name,
                              passed=passed, exitCode=run.returncode, noManifests=no_manifests, directory=str(directory)))
            print(variant, mode, layout, exe_name, passed, flush=True)
            if not passed:
                print((run.stdout + run.stderr).decode(errors='replace'), flush=True)
                break
        if not cases[-1]['passed']:
            break
    if not cases[-1]['passed']:
        break
report = dict(passed=len(cases) == len(variants)*4 and all(c['passed'] for c in cases), cases=cases)
(root / 'summary.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
print(root / 'summary.json')
raise SystemExit(0 if report['passed'] else 1)
