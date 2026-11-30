"""Verify real Effekseer 0.25 cold and warm startup on a private non-input desktop."""
import argparse
import json
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time

from run_camera_motion_write_probe import digest, isolated_env
from run_mmdfacade_candidates import modules
from run_model_import_probe import ModelImportEditor
from run_native_manifestless_product import menu_labels, u

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mme_display_fixtures import fixture
from private_ui_desktop import gui_test_host, private_desktop, thread_desktop_name


PLUGIN_ID = 'org.mikumikustudio.legacy.effekseer'
ENTRY = 'EffekseerForMMD.dll'
MODEL = 'efk.pmd'
CACHE = Path('cache/plugins/legacy_mmdplugin') / PLUGIN_ID


def utf16_length(path):
    return len(str(path).encode('utf-16-le')) // 2


def verify_run(root, output, phase, source_hashes, require_fallback):
    label = phase['cache']
    trace = output / f'{label}-trace.log'
    environment = dict(isolated_env(root), MIKUMIKUSTUDIO_TRACE_FILE=str(trace), MMS_TEST_DISABLE_IME='1')
    with private_desktop() as desk, gui_test_host(
            [str(root / 'MikuMikuStudio.exe'), '--test-ui=isolated', '--test-desktop=' + desk,
             '--dx9', str(root / 'triangle.pmx')], root, desk, environment, output / f'{label}-stderr.log') as child:
        if child.actual_desktop != desk or thread_desktop_name() != desk:
            raise RuntimeError('Test and host must both run on the private desktop')
        phase.update(pid=child.pid, desktop=desk)
        editor = ModelImportEditor(child)
        main = editor.wait(lambda: next((h for h, cls, _ in editor.windows() if cls == 'Polygon Movie Maker'), 0),
                           'ordinary MMS window')
        editor.wait(lambda: editor.api.GetDlgItem(main, 436), 'model selector ready')
        editor.wait_for_models(main, 1, 'startup PMX loaded')

        def started():
            lines = trace.read_text(errors='replace').splitlines() if trace.is_file() else []
            for line in lines:
                if 'LEGACY_MMD startup failed:' in line:
                    raise RuntimeError(line)
            return any(f'{PLUGIN_ID} started (effekseer_v2)' in line for line in lines)

        editor.wait(started, 'Effekseer factory', 45)
        if 'Effekseer' not in menu_labels(u.GetMenu(main)):
            raise AssertionError('Effekseer menu missing')
        mapped, = [Path(p) for p in modules(child.handle) if Path(p).name.casefold() == ENTRY.casefold()]
        candidate, = (root / CACHE).glob('*/' + ENTRY)
        length = utf16_length(candidate)
        cached_hash = digest(candidate)
        model_hash = digest(candidate.parent / MODEL)
        phase.update(actualDll=str(mapped), expectedDll=str(candidate), cacheDllPathUtf16Units=length,
                     cachedDllSha256=cached_hash, foundMenu='Effekseer', cachedModelSha256=model_hash)
        if length < 285 or not mapped.samefile(candidate):
            raise AssertionError(f'Expected long cache DLL {candidate}, found {mapped}')
        if cached_hash == source_hashes[ENTRY] or model_hash != source_hashes[MODEL]:
            raise AssertionError('Expected an adapted DLL and the original companion model in the cache')

        # Exercise the real draw callbacks after plugin startup, then restore the background.
        for _ in range(2):
            editor.send(main, 0x111, 282)
            time.sleep(1)
        editor.post(main, 0x10)
        deadline = time.monotonic() + 30
        while child.poll() is None and time.monotonic() < deadline:
            for hwnd, cls, title in editor.windows():
                if cls == '#32770' and title in ('終了', 'Quit', '退出') and editor.api.IsWindowVisible(hwnd):
                    editor.post(hwnd, 0x111, 1)
            time.sleep(.1)
        phase['exitCode'] = child.poll()
        if phase['exitCode'] != 0:
            raise RuntimeError(f'MMS failed to exit normally: {phase["exitCode"]}')

    log = trace.read_text(errors='replace')
    phase['destroyed'] = f'stopped and destroyed ({PLUGIN_ID})' in log
    if not phase['destroyed'] or 'NORMAL_EXIT' not in log:
        raise AssertionError('Missing Effekseer destruction or normal-exit trace')
    callbacks = re.search(r'Effekseer callbacks begin=(\d+) draw=(\d+)', log)
    if not callbacks or int(callbacks[1]) == 0 or int(callbacks[2]) == 0:
        raise AssertionError('Effekseer did not receive both scene and material draw callbacks')
    phase.update(beginCallbacks=int(callbacks[1]), drawCallbacks=int(callbacks[2]))
    fallback = re.search(r'isolated geometry probe: D3D9=(0x[0-9a-fA-F]+) D3D9Ex=(0x[0-9a-fA-F]+)', log)
    phase['usedExFallback'] = bool(fallback)
    if fallback:
        phase.update(legacyDevice=fallback[1], exDevice=fallback[2])
        if not (int(fallback[1], 16) & 0x80000000) or int(fallback[2], 16) != 0:
            raise AssertionError('Expected failed D3D9 and successful D3D9Ex probe')
    elif require_fallback:
        raise AssertionError('The required D3D9Ex fallback was not observed')


def run(release, original, out, require_fallback):
    out.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix='eff-', dir=out))
    cache_entry = output / 'i' / CACHE / ('0' * 64) / ENTRY
    root = output / ('i' * (1 + max(0, 285 - utf16_length(cache_entry))))
    package = root / 'PLUGINS/LEGACY/EffekseerForMMD'
    package.mkdir(parents=True)
    source_hashes = {name: digest(original / name) for name in (ENTRY, MODEL)}
    for name in source_hashes:
        shutil.copy2(original / name, package / name)
    for name in ('MikuMikuStudio.exe', 'MMDFacade.dll'):
        shutil.copy2(release / name, root / name)
    (root / 'data').mkdir()
    (root / 'triangle.pmx').write_bytes(fixture())

    report = {'passed': False, 'passes': [], 'releaseDirectory': str(release),
              'releaseExeSha256': digest(root / 'MikuMikuStudio.exe'),
              'facadeSha256': digest(root / 'MMDFacade.dll'), 'sources': source_hashes}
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
        if warm['cachedDllSha256'] != cold['cachedDllSha256'] or warm['expectedDll'] != cold['expectedDll']:
            raise AssertionError('Warm startup did not reuse the same cache DLL')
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
    parser.add_argument('--require-ex-fallback', action='store_true',
                        help='Also require the isolated geometry probe to fall back to D3D9Ex')
    args = parser.parse_args()
    run(args.release.resolve(), args.fixture.resolve(), args.out.resolve(), args.require_ex_fallback)
