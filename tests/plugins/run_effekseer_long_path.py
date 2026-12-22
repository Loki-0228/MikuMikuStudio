"""Verify real Effekseer cold and warm startup and optionally render the original sample."""
import argparse
from ctypes import wintypes as w
import hashlib
import json
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time

from legacy_mmd_cache import cache_shape, cached_modules, utf16_length
from run_camera_motion_write_probe import digest
from run_facade_native_attachment_probe import close_fixture
from run_facade_native_flags_probe import desktop_receipt
from run_mmdfacade_candidates import modules
from run_model_import_probe import ModelImportEditor
from run_native_manifestless_product import menu_labels, u
from run_original_legacy_plugins import SAMPLE, environment

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mme_display_fixtures import fixture
from private_ui_desktop import gui_test_host, private_desktop, thread_desktop_name


ENTRY = 'EffekseerForMMD.dll'
MODEL = 'efk.pmd'
u.GetMenuStringW.argtypes = [w.HMENU, w.UINT, w.LPWSTR, w.INT, w.UINT]
u.GetMenuState.argtypes = [w.HMENU, w.UINT, w.UINT]
u.GetMenuState.restype = w.UINT


def verify_lifetime(log, candidate, count):
    receipt = re.compile(r'LEGACY_MMD (auto\.legacy\.[0-9a-f]{16}) loaded ' +
                         re.escape(str(candidate)) + ' sha256=' + digest(candidate), re.I)
    loaded = list(receipt.finditer(log))
    if len(loaded) != count or 'startup failed' in log or 'retiring package' in log:
        raise AssertionError('Missing cached module receipt or failed legacy session')
    identity = loaded[0][1]
    start = f'LEGACY_MMD {identity} started (device_reset_v2)'
    stop = f'LEGACY_MMD stopped and destroyed ({identity})'
    if log.count(start) != count or log.count(stop) != count:
        raise AssertionError(f'Incomplete legacy lifetime for {identity}')
    for index, load in enumerate(loaded):
        end = loaded[index + 1].start() if index + 1 < count else len(log)
        segment = log[load.end():end]
        if load[1] != identity or start not in segment or stop not in segment or segment.index(start) >= segment.index(stop):
            raise AssertionError(f'Unexpected legacy startup/shutdown order for {identity}')
    return identity


def verify_run(root, output, phase, source_hashes, require_fallback):
    label = phase['cache']
    trace = output / f'{label}-trace.log'
    env = dict(environment(root), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    phase['cachePresentAtStart'] = bool(cached_modules(root, ENTRY))
    if phase['cachePresentAtStart'] != (label == 'warm'):
        raise AssertionError('Unexpected initial cache state')
    with private_desktop() as desk, gui_test_host(
            [str(root / 'MikuMikuStudio.exe'), '--test-ui=isolated', '--test-desktop=' + desk,
             '--dx9', str(root / 'triangle.pmx')], root, desk, env, output / f'{label}-stderr.log') as child:
        if child.actual_desktop != desk or thread_desktop_name() != desk:
            raise RuntimeError('Test and host must both run on the private desktop')
        phase.update(pid=child.pid, desktop=desk)
        editor = ModelImportEditor(child)
        main = editor.wait(lambda: next((h for h, cls, _ in editor.windows() if cls == 'Polygon Movie Maker'), 0),
                           'ordinary MMS window')
        phase['window'] = desktop_receipt(main, child.pid, desk)
        editor.wait(lambda: editor.api.GetDlgItem(main, 436), 'model selector ready')
        editor.wait_for_models(main, 1, 'startup PMX loaded')

        def started():
            lines = trace.read_text('utf8', errors='replace').splitlines() if trace.is_file() else []
            for line in lines:
                if 'LEGACY_MMD startup failed:' in line:
                    raise RuntimeError(line)
            return any('LEGACY_MMD auto.legacy.' in line and ' started (device_reset_v2)' in line for line in lines)

        editor.wait(started, 'Effekseer factory', 45)
        if 'Effekseer' not in menu_labels(u.GetMenu(main)):
            raise AssertionError('Effekseer menu missing')
        mapped, = [Path(p) for p in modules(child.handle) if Path(p).name.casefold() == ENTRY.casefold()]
        candidate, = cached_modules(root, ENTRY)
        length = utf16_length(candidate)
        cached_hash = digest(candidate)
        phase.update(actualDll=str(mapped), expectedDll=str(candidate), cacheDllPathUtf16Units=length,
                     cachedDllSha256=cached_hash, foundMenu='Effekseer')
        if length < 285 or not mapped.samefile(candidate):
            raise AssertionError(f'Expected long cache DLL {candidate}, found {mapped}')
        if cached_hash == source_hashes[ENTRY] or (candidate.parent / MODEL).exists():
            raise AssertionError('Expected an adapted DLL without a duplicate companion model')

        # Exercise the production viewport. The optional functional run separately
        # verifies rendered pixels without relying on plugin-specific counters.
        def black_background():
            state = u.GetMenuState(u.GetMenu(main), 282, 0)
            if state == 0xffffffff:
                raise AssertionError('Missing background command')
            return bool(state & 8)

        states = phase['blackBackground'] = [black_background()]
        for _ in range(2):
            editor.send(main, 0x111, 282)
            states.append(black_background())
            time.sleep(1)
        if states[0] == states[1] or states[0] != states[2]:
            raise AssertionError(f'Background did not toggle and restore: {states}')
        close_fixture(child, main, phase)

    log = trace.read_text('utf8', errors='replace')
    phase['pluginId'] = verify_lifetime(log, candidate, 1)
    phase['destroyed'] = True
    if 'NORMAL_EXIT code=0' not in log:
        raise AssertionError('Missing normal-exit trace')
    fallback = re.search(r'isolated geometry probe: D3D9=(0x[0-9a-fA-F]+) D3D9Ex=(0x[0-9a-fA-F]+)', log)
    phase['usedExFallback'] = bool(fallback)
    if fallback:
        phase.update(legacyDevice=fallback[1], exDevice=fallback[2])
        if not (int(fallback[1], 16) & 0x80000000) or int(fallback[2], 16) != 0:
            raise AssertionError('Expected failed D3D9 and successful D3D9Ex probe')
    elif require_fallback:
        raise AssertionError('The required D3D9Ex fallback was not observed')


def verify_render(root, output, executable, sample, warm, record):
    """Use the same installation and cache with the instrumented D3D9 host."""
    for name, expected in SAMPLE.items():
        data = (sample / name).read_bytes()
        if hashlib.sha1(b'blob %d\0' % len(data) + data).hexdigest() != expected:
            raise ValueError(f'Unexpected sample {name}')
        target = root / name
        target.parent.mkdir(exist_ok=True)
        target.write_bytes(data)
    host = root / 'MikuMikuDance.exe'
    shutil.copy2(executable, host)
    trace = output / 'render-trace.log'
    process_log = output / 'render-stderr.log'
    env = dict(environment(root), MMDFACADE_TEST_FILE_DROP='1', MMDFACADE_TEST_NO_MME='1',
               MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    with private_desktop() as desk:
        command = [str(host), str(root / 'block_simple.efk'), '1', '--facade-effekseer',
                   '--dx9', '--test-desktop=' + desk]
        with gui_test_host(command, root, desk, env, process_log) as child:
            record.update(host=digest(host), pid=child.pid, desktop=child.actual_desktop, exitCode=child.wait(65))
    result = process_log.read_text('utf8', errors='replace')
    if (record['exitCode'] != 0 or 'PASS real Effekseer import render reset stop restart and model deletion'
            not in result or 'Facade probe shutdown complete, result=0' not in result):
        raise AssertionError(f'Render validation failed: {process_log}')
    candidate = Path(warm['expectedDll'])
    record['pluginId'] = verify_lifetime(trace.read_text('utf8', errors='replace'), candidate, 2)
    if record['pluginId'] != warm['pluginId'] or digest(candidate) != warm['cachedDllSha256']:
        raise AssertionError('Functional host did not reuse the product cache DLL')
    enabled = re.search(r'Effekseer rendered difference enabled=(\d+) reset=(\d+)', result)
    restarted = re.search(r'Effekseer restarted difference=(\d+)', result)
    if not enabled or not restarted:
        raise AssertionError('Missing pixel comparison with the disabled effect')
    record.update(enabledPixels=int(enabled[1]), resetPixels=int(enabled[2]), restartedPixels=int(restarted[1]))
    if min(record['enabledPixels'], record['resetPixels'], record['restartedPixels']) <= 0:
        raise AssertionError('Missing effect after startup, reset or restart')


def run(release, original, out, require_fallback, functional, sample):
    out.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix='eff-', dir=out))
    cache_entry = cache_shape(output / 'i', ENTRY)
    root = output / ('i' * (1 + max(0, 285 - utf16_length(cache_entry))))
    package = root / 'PLUGINS/LEGACY/EffekseerForMMD'
    package.mkdir(parents=True)
    source_hashes = {name: digest(original / name) for name in (ENTRY, MODEL)}
    for name in source_hashes:
        shutil.copy2(original / name, package / name)
    for name in ('MikuMikuStudio.exe', 'MMDFacade.dll'):
        shutil.copy2(release / name, root / name)
    for directory in ('data', 'Local', 'Roaming', 'Temp', 'resource-cache'):
        (root / directory).mkdir()
    (root / 'triangle.pmx').write_bytes(fixture())

    report = {'passed': False, 'passes': [], 'releaseDirectory': str(release),
              'releaseExeSha256': digest(root / 'MikuMikuStudio.exe'),
              'facadeSha256': digest(root / 'MMDFacade.dll'), 'sources': source_hashes, 'render': None}
    print(output, flush=True)
    try:
        for label in ('cold', 'warm'):
            phase = {'cache': label}
            report['passes'].append(phase)
            verify_run(root, output, phase, source_hashes, require_fallback)
            if (package / 'plugin.json').exists():
                raise AssertionError('Host generated a manifest in the legacy package')
            for name, expected in source_hashes.items():
                if digest(package / name) != expected or digest(original / name) != expected:
                    raise AssertionError(f'Original plugin input changed: {name}')
        cold, warm = report['passes']
        if cold['pid'] == warm['pid'] or cold['desktop'] == warm['desktop']:
            raise AssertionError('Expected two independent host instances')
        if any(warm[key] != cold[key] for key in ('pluginId', 'cachedDllSha256', 'expectedDll')):
            raise AssertionError('Warm startup did not reuse the same cache DLL')
        if functional:
            report['render'] = {}
            verify_render(root, output, functional, sample, warm, report['render'])
            for name, expected in source_hashes.items():
                if digest(package / name) != expected or digest(original / name) != expected:
                    raise AssertionError(f'Render validation changed a source: {name}')
        report['passed'] = True
    except Exception as error:
        report['error'] = str(error)
        raise
    finally:
        result = output / 'verification.json'
        result.write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
        print(result, flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--release', type=Path, required=True, help='Directory containing the Release EXE and facade')
    parser.add_argument('--fixture', type=Path, required=True, help='Original EffekseerForMMD.dll and efk.pmd directory')
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--functional', type=Path, help='Optional scene_lifecycle_mme_tests executable')
    parser.add_argument('--sample', type=Path, help='Directory with the original effect and Model subdirectory')
    parser.add_argument('--require-ex-fallback', action='store_true',
                        help='Also require the isolated geometry probe to fall back to D3D9Ex')
    args = parser.parse_args()
    if bool(args.functional) != bool(args.sample):
        parser.error('--functional and --sample must be supplied together')
    run(args.release.resolve(), args.fixture.resolve(), args.out.resolve(), args.require_ex_fallback,
        args.functional, args.sample)
