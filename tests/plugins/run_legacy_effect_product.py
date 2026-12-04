"""Check reference ABI 4 Effect callbacks and shutdown in MMS with original MME 0.37."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile

from pe_audit import inspect

ROOT = Path(__file__).resolve().parents[2]
BUILD_ROOT = ROOT / 'build'
MME_037_SHA256 = '74b3f5882a3bad28131cbc57994e2f960938e6ca850fc7139018ce4822bd87dc'
DEVICE_METHODS = {'1000': 'SetViewport', '1001': 'SetViewport',
                  '1002': 'SetRenderState', '1003': 'SetRenderState'}
CHILD_LOGS = ('memory-snapshot-trace.log', 'memory-snapshot-process.log', 'memory-snapshot-result.json')


def digest(path):
    with path.open('rb') as source:
        return hashlib.file_digest(source, 'sha256').hexdigest()


def check_callbacks(trace, device_bridge):
    stacks = {}
    failures = []
    pre = post = methods = 0
    device_phases = {}
    sources = set()
    for i, line in enumerate(trace.read_text(encoding='utf-8').splitlines(), 1):
        fields = line.split('\t', 3)
        if (len(fields) != 4 or not re.fullmatch('[0-9A-Fa-f]{8}', fields[1]) or
                not re.fullmatch('[1-9][0-9]*', fields[2]) or not fields[3]):
            failures.append(f'malformed callback record at line {i}')
            continue
        phase, result, thread, source = fields
        stack = stacks.setdefault(thread, [])
        if int(result, 16) & 0x80000000:
            failures.append(f'callback {phase} failed at line {i}: {source} ({result})')
        if phase == '90':
            sources.add(source)
            pre += 1
            stack.append(source)
        elif phase == '91':
            post += 1
            if not stack or stack.pop() != source:
                failures.append(f'unpaired compiler callback at line {i}: {source}')
        elif phase == '97' and source == 'ID3DXEffect::GetDesc':
            methods += 1
        elif device_bridge and DEVICE_METHODS.get(phase) == source:
            device_phases[phase] = device_phases.get(phase, 0) + 1
        else:
            failures.append(f'unexpected callback at line {i}: {phase} {source}')
    if not pre or pre != post or any(stacks.values()):
        failures.append('expected paired compiler callbacks on each issuing thread')
    if not methods:
        failures.append('no ID3DXEffect::GetDesc callback')
    if device_bridge and device_phases != dict.fromkeys(DEVICE_METHODS, 1):
        failures.append(f'missing or duplicate device callback: {device_phases}')
    return dict(preCallbacks=pre, postCallbacks=post, effectMethodCallbacks=methods,
                deviceCallbacks=device_phases, threads=sorted(stacks), sources=sorted(sources), failures=failures)


def check_lifecycle(host_trace, manifestless, failures):
    # The loader reports the effective package ID and resolved DLL path even
    # when the unregistered observer was discovered without a manifest.
    loaded = re.search(r'LEGACY_MMD ([^\s]+) loaded [^\r\n]*[\\/]observer\.dll sha256=[0-9a-f]{64}\b',
                       host_trace, re.IGNORECASE)
    if not loaded:
        failures.append('host did not load the observer DLL')
        return
    identity = loaded[1]
    expected_id = r'auto\.legacy\.[0-9a-f]{16}' if manifestless else re.escape('test.effect-observer-v4')
    if not re.fullmatch(expected_id, identity):
        failures.append(f'unexpected observer package ID: {identity}')
    start = host_trace.find(f'LEGACY_MMD {identity} started (window_observer_v4)', loaded.end())
    if start < 0 or f'LEGACY_MMD stopped and destroyed ({identity})' not in host_trace[start:]:
        failures.append(f'missing start or orderly destruction of {identity}')
    mme_load = re.search(r'LEGACY_MME \S+ loaded from ([^\r\n]+)', host_trace)
    if not mme_load:
        failures.append('host did not confirm loading real MME')
    else:
        return mme_load[1]


def run_pass(args, install, exe, record):
    record.mkdir()
    report = dict(passed=False, failures=[])
    trace = record / 'effect-callbacks.tsv'
    env = os.environ.copy()
    env.update(MMDFACADE_TEST_EFFECT='8', MMS_EFFECT_FIXTURE_TRACE=str(trace))
    for name in ('MMS_TEST_DEVICE_BRIDGE', 'MMS_TEST_ORDINARY_GETTER', 'MMDFACADE_TEST_WRONG_VERSION',
                 'MMDFACADE_TEST_PEER', 'MMDFACADE_TEST_PEER_THROW', 'MMDFACADE_TEST_TITLE_THROW',
                 'MMDFACADE_TEST_ARRAY_NULL', 'MMDFACADE_TEST_ARRAY_COUNT'):
        env.pop(name, None)
    command = [sys.executable, '-B', str(Path(__file__).with_name('run_legacy_memory_snapshot.py')),
               '--fixture', str(install), '--exe', str(exe), '--project', str(args.project.resolve()), '--check-geometry']
    if args.accessory_memory:
        command.append('--check-accessories')
    if args.ordinary_getter:
        command.append('--check-ordinary-getter')
        env['MMS_TEST_ORDINARY_GETTER'] = '1'
    if args.device_bridge:
        env['MMS_TEST_DEVICE_BRIDGE'] = '1'
    try:
        with (record / 'result.log').open('xb') as log:
            run = subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=240,
                                 creationflags=subprocess.CREATE_NO_WINDOW)
        report['exitCode'] = run.returncode
        if run.returncode:
            report['failures'].append(f'snapshot runner exited with {run.returncode}')
        if trace.exists():
            callbacks = check_callbacks(trace, args.device_bridge)
            report['failures'].extend(callbacks.pop('failures'))
            report.update(callbacks)
        else:
            report['failures'].append('missing Effect callback trace')
        host = json.loads((install / 'memory-snapshot-result.json').read_text(encoding='utf-8'))
        report['snapshot'] = host
        if not (host.get('passed') is True and host.get('exitCode') == 0 and
                host.get('normalHostExit') is True and host.get('snapshotReleased') is True and
                host.get('receivesInput') is False and host.get('desktop') and
                host['desktop'] == host.get('observedDesktop') == host.get('runnerDesktop')):
            report['failures'].append('snapshot or private-desktop host shutdown was not verified')
        host_trace = (install / 'memory-snapshot-trace.log').read_text(encoding='utf-8', errors='replace')
        report['mmeCacheDirectory'] = check_lifecycle(host_trace, args.manifestless, report['failures'])
    except (OSError, ValueError, subprocess.TimeoutExpired) as error:
        report['failures'].append(str(error))
    finally:
        # Each invocation gets only its own product evidence. Retain the raw
        # files outside the installation so the next pass cannot append to them.
        for name in CHILD_LOGS:
            path = install / name
            if path.exists():
                path.rename(record / name)
    report['passed'] = not report['failures']
    (record / 'summary.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--fixture', type=Path, required=True, help='Read-only disposable MMS fixture under this checkout/build')
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--device-bridge', action='store_true', help='Require paired viewport/render-state callbacks through the combined facade')
    parser.add_argument('--manifestless', action='store_true', help='Use generic discovery for the observer')
    parser.add_argument('--accessory-memory', action='store_true', help='Require real accessory snapshot records and CPU arrays')
    parser.add_argument('--ordinary-getter', action='store_true', help='Check the reference ABI scene getter')
    parser.add_argument('--cold-warm', action='store_true', help='Start with an empty host cache and repeat against the same installation')
    parser.add_argument('--exe', type=Path, help='Use this host executable for a baseline comparison')
    args = parser.parse_args()
    build, fixture = args.build.resolve(strict=True), args.fixture.resolve(strict=True)
    relative = fixture.relative_to(BUILD_ROOT) if fixture.is_relative_to(BUILD_ROOT) else None
    if (not relative or not relative.parts or any(p.lower() in {'release', 'packages'} for p in relative.parts)
            or (fixture / 'CMakeCache.txt').exists()):
        parser.error('--fixture must be a disposable fixture under this checkout/build, outside build outputs and packages')
    exe = args.exe.resolve(strict=True) if args.exe else build / 'Release/MikuMikuStudio.exe'
    if not exe.is_file() or not args.project.is_file():
        parser.error('both the host executable and project must exist')
    record = Path(tempfile.mkdtemp(prefix='legacy-effect-product-', dir=BUILD_ROOT))
    print(record, flush=True)
    install = record / 'install'

    def copy_inputs(directory, names):
        excluded = set()
        if Path(directory) == fixture:
            excluded.update(CHILD_LOGS)
            excluded.add('memory-snapshot-text-service')
            if args.cold_warm:
                excluded.add('cache')
        for name in set(names) - excluded:
            path = Path(directory) / name
            if path.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
                raise ValueError(f'fixture contains a reparse point: {path}')
        return excluded

    report = dict(passed=False, manifestless=args.manifestless, ordinaryGetter=args.ordinary_getter,
                  accessoryMemory=args.accessory_memory, deviceBridge=args.device_bridge, passes={})
    try:
        shutil.copytree(fixture, install, ignore=copy_inputs)
        provider = install / 'MMDFacade.dll'
        report['exeSha256'] = digest(exe)
        facade = inspect(provider)
        report['providerSha256'] = facade['sha256']
        if report['providerSha256'] != digest(build / 'Release/MMDFacade.dll'):
            raise ValueError('fixture needs the matching combined MMDFacade.dll')
        exports = {entry['name'] for entry in facade['exports'] if 'forwarded_to' not in entry}
        if not {'MMSInitializeBuiltinMme', 'MMSRegisterLegacyEffectOwner', 'getHWND'} <= exports:
            raise ValueError('fixture facade lacks the built-in MME and legacy observer exports')
        plugins = install / 'PLUGINS'
        mme_dlls = list(plugins.rglob('MMEffect.dll'))
        if len(mme_dlls) != 1 or digest(mme_dlls[0]) != MME_037_SHA256:
            raise ValueError('fixture must contain one original MMEffect 0.37 x64 DLL under PLUGINS')
        mme = mme_dlls[0]
        report.update(mmePath=str(mme.relative_to(install)), mmeSha256=MME_037_SHA256)
        package = plugins / 'test-effect-observer-v4'
        package.mkdir()
        dll = package / 'observer.dll'
        shutil.copy2(build / 'tests/plugins/callbacks/Release/legacy_callback_fixture_v4.dll', dll)
        manifest = package / 'plugin.json'
        if not args.manifestless:
            manifest.write_text(json.dumps(dict(schemaVersion=1, id='test.effect-observer-v4', name='Effect callback probe',
                version='1.0.0', kind='legacy_mmdplugin', profile='window_observer_v4', entry=dll.name, sha256=digest(dll),
                architecture='x64', minWindows='6.1.0', reloadPolicy='restart')), encoding='utf-8')
        if args.ordinary_getter:
            getter = plugins / 'test-ordinary-scene-getter'
            getter.mkdir()
            for name in ('legacy_scene_dispatch_fixture.dll', 'native_auto_dependency.dll'):
                shutil.copy2(build / 'Release' / name, getter / name)
        for label in (('cold', 'warm') if args.cold_warm else ('run',)):
            result = run_pass(args, install, exe, record / label)
            report['passes'][label] = result
            if not result['passed']:
                break
            if label == 'warm' and result['mmeCacheDirectory'] != report['passes']['cold']['mmeCacheDirectory']:
                raise ValueError('warm run loaded MME from a different cache directory')
        if (args.manifestless and manifest.exists()) or digest(mme) != MME_037_SHA256:
            raise ValueError('product modified the original MME DLL or produced an unexpected manifest')
        report['passed'] = all(result['passed'] for result in report['passes'].values())
    except (OSError, ValueError) as error:
        report['error'] = str(error)
    (record / 'summary.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    print(record / 'summary.json', flush=True)
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
