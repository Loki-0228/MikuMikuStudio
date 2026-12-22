"""Open PMMs from run_original_legacy_plugins using the actual product command line.

Pass --fixtures the saved case directories (eff-v1 or ef25-v1, optionally
with the -mme suffix). The launch directory differs from the install and
the project. The runner does not drop files or create logical model aliases.
"""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import re
import shutil
import tempfile
import time

from legacy_mmd_cache import MME_CACHE, cached_modules, utf16_length
from run_legacy_mme_probe import FX
from run_original_legacy_plugins import SAMPLE, environment, files, sha
from private_ui_desktop import gui_test_host, private_desktop
from run_facade_native_attachment_probe import close_fixture, control_text, current_frame
from run_facade_native_flags_probe import desktop_receipt
from run_model_import_probe import ModelImportEditor
from run_mmdfacade_candidates import modules


def stage_background_fx(staged, report):
    # Keep the original PMM and source EMM untouched. Compile distinct shader
    # variants in the same effect to exercise preview without timing sleeps.
    header, section, effects = staged.read_bytes().partition(b'[Effect]\r\n')
    binding = b'Pmd1 = none\r\n'
    if not section or effects.count(binding) != 1:
        raise ValueError('Expected one unassigned object in the saved EMM')
    fx = staged.with_name('preview.fx')
    shader = FX + """
float4 Variant(uniform float seed) : COLOR0 {
    float4 v = WVP[0] + seed;
    [unroll] for (int i = 0; i < 60; ++i) v = frac(v.wxyz * .9 + v.zwyx * v);
    return v;
}
"""
    for index in range(64):
        shader += (f'technique V{index} {{ pass P {{ VertexShader = compile vs_3_0 VS(); '
                   f'PixelShader = compile ps_3_0 Variant({index}.0); }} }}\n')
    fx.write_text(shader, 'ascii')
    staged.write_bytes(header + section + effects.replace(binding, b'Pmd1 = preview.fx\r\n'))
    report['backgroundFx'] = sha(fx)
    return fx


def verify_background_fx(log, report):
    events = ['STARTUP project preview scene completed', 'MME_BACKGROUND complete effects=1',
              'MME_BACKGROUND used', 'STARTUP project scene completed']
    recorded = [line for line in log.splitlines() if line.partition(' ')[2] in events]
    report['backgroundEvents'] = recorded
    if [line.partition(' ')[2] for line in recorded] != events:
        raise RuntimeError(f'Expected preview, background compilation, reuse and full scene in order: {report["backgroundEvents"]}')


def stage(args, source, root, launch, mode, report):
    case = json.loads((source.parent / 'report.json').read_bytes())['cases'][source.name]
    key = {'eff-v1': 'eff', 'ef25-v1': 'ef25'}[source.name.removesuffix('-mme')]
    coexist = source.name.endswith('-mme')
    if not case['passed'] or not case['unchanged']:
        raise ValueError('Expected a previously verified original-plugin fixture')
    sources = files(args, root, [key, 'mme'] if coexist else [key], args.release / 'MikuMikuStudio.exe')
    plugin = sources[0]
    if [sha(dll) for dll in sources] != [s['sha256'] for s in case['sources']]:
        raise ValueError('Plugin does not match the one used to create the project')
    assets = source / 'assets'
    saved = assets / 'relative.pmm'
    field = b'\xef\xbb\xbfblock_simple.efk.pmd.efk'.ljust(256, b'\0')
    if sha(saved) != case['v1']['sha256'] or saved.read_bytes().count(field) != 1:
        raise ValueError('Expected the original V1 fixture with one relative logical model')
    project = launch / 'project files' / saved.name
    project.parent.mkdir(parents=True)
    shutil.copy2(saved, project)
    protected = [saved, project, *sources, plugin.with_name('efk.pmd')]
    if coexist:
        emm = saved.with_suffix('.emm')
        staged = project.with_suffix('.emm')
        shutil.copy2(emm, staged)
        if args.background_fx:
            protected.append(stage_background_fx(staged, report))
        protected.extend((emm, staged))
        report.update(mme=sha(sources[1]), emm=sha(staged))
    for name, digest in SAMPLE.items():
        src, dst = assets / name, project.parent / name
        data = src.read_bytes()
        if hashlib.sha1(b'blob %d\0' % len(data) + data).hexdigest() != digest:
            raise ValueError(f'Unexpected original sample {src}')
        dst.parent.mkdir(exist_ok=True)
        dst.write_bytes(data)
        protected.extend((src, dst))
    candidate = project.with_name('missing.pmm') if mode == 'rejected' else project
    arguments = [str(candidate.relative_to(launch))]
    if mode != 'only':
        peer = project.with_name('block_peer.efk')
        shutil.copy2(project.with_name('block_simple.efk'), peer)
        protected.append(peer)
        arguments.append(str(peer.relative_to(launch)))
    report.update(project=sha(project), plugin=sha(plugin), entry=plugin.name, launch=str(launch))
    return launch, arguments, {p: sha(p) for p in protected}


def observe(editor, main, mode, report, trace):
    def project_completed():
        return trace.exists() and 'STARTUP project scene completed' in trace.read_text('utf8', errors='replace')

    expected = {'only': ['block_simple.efk'], 'append': ['block_simple.efk', 'block_peer.efk'],
                'rejected': []}[mode]
    dismissed = set()
    deadline = time.monotonic() + 30
    while editor.proc.poll() is None and time.monotonic() < deadline:
        windows = editor.windows()
        for hwnd, kind, title in windows:
            if kind != '#32770' or not editor.api.IsWindowVisible(hwnd) or hwnd in dismissed:
                continue
            locator = editor.api.GetDlgItem(hwnd, 687)
            label = editor.api.GetDlgItem(hwnd, 686)
            report['dialogs'].append(dict(title=title, locator=bool(locator),
                                          resource=control_text(label) if label else None))
            # A missing project may show an error. Never accept a model
            # prompt while checking that a failed open suppresses imports.
            button = editor.api.GetDlgItem(hwnd, 1)
            model_prompt = title.casefold() in ('model infomation', 'model information', 'モデル情報', '模型信息')
            if (mode == 'rejected' and not model_prompt and not locator and editor.owns(hwnd)
                    and trace.exists() and 'project load refused: cannot lock PMM for loading'
                    in trace.read_text('utf8', errors='replace')):
                editor.post(hwnd, 0x10)  # Close the missing-project warning.
                dismissed.add(hwnd)
                continue
            if (mode != 'append' or not model_prompt or locator or not button or not editor.owns(button)
                    or editor.classname(button) != 'Button'):
                message = editor.api.GetDlgItem(hwnd, 65535)
                if message:
                    report['dialogs'][-1]['message'] = control_text(message)
                raise RuntimeError(f'Unexpected startup dialog: {report["dialogs"][-1]}')
            if not project_completed():
                raise RuntimeError('Model import started before the project scene was completed')
            editor.post(button, 0xf5)  # BM_CLICK
            dismissed.add(hwnd)
        if editor.api.IsWindowVisible(main) and editor.api.IsWindowEnabled(main):
            title = next((caption for hwnd, _, caption in windows if hwnd == main), '')
            models = list(editor.combo_items(editor.combo(main, 436)))[1:]
            report.update(title=title, models=models)
            if mode == 'rejected':
                if models:
                    raise RuntimeError('An additional file was imported after a failed project open')
                if trace.exists() and 'STARTUP skipped imports after failed project open' in trace.read_text(
                        'utf8', errors='replace'):
                    return
            elif 'relative.pmm' in title.casefold() and models == expected:
                report['frame'] = current_frame(main)
                if report['frame'] == 20 and project_completed():
                    report['projectSceneCompleted'] = True
                    return
        time.sleep(.08)
    raise RuntimeError(f'Expected startup mode {mode} with {expected}, exit={editor.proc.poll()}')


def verify_key(cached, fields):
    # These packages have no adapted dependencies. Recompute the complete key
    # independently, including both identity fields and the domain terminator.
    digest = hashlib.sha256(b'MMS legacy import adapter v1\0')
    for data in fields:
        digest.update(len(data).to_bytes(8, 'little'))
        digest.update(data)
    if cached.parent.name != base64.b32encode(digest.digest()).decode().rstrip('=').lower():
        raise RuntimeError('Legacy cache directory does not match the full module and package digest')


def run(args, source, root, mode, report):
    root.mkdir()
    launch = root / 'launch'
    if args.install_length is not None:
        # Change only the installation path, leaving relative PMM inputs at the same depth.
        padding = args.install_length - utf16_length(root) - 1
        if not 1 <= padding <= 255:
            raise ValueError(f'Adjust --out or --install-length (case directory length {utf16_length(root)})')
        root /= 'i' * padding
        root.mkdir()
    report['installPathUnits'] = utf16_length(root)
    launch, arguments, protected = stage(args, source, root, launch, mode, report)
    trace = root / 'trace.log'
    try:
        with private_desktop() as desk:
            command = [str(root / 'MikuMikuStudio.exe'), '--test-ui=isolated', '--test-desktop=' + desk,
                       '--dx9', *arguments]
            report.update(argv=command, dialogs=[])
            with gui_test_host(command, launch, desk, environment(root), root / 'process.log') as child:
                report['pid'] = child.pid
                editor = ModelImportEditor(child)
                main = editor.wait(lambda: next((h for h, cls, _ in editor.windows()
                                                 if cls == 'Polygon Movie Maker'), None), 'main window')
                report['window'] = desktop_receipt(main, child.pid, desk)
                observe(editor, main, mode, report, trace)
                loaded = [Path(path) for path in modules(child.handle)]
                close_fixture(child, main, report)
    finally:
        log = trace.read_text('utf8', errors='replace') if trace.exists() else ''
        ids = re.findall(r'LEGACY_MMD (auto\.legacy\.[0-9a-f]{16}) started \(device_reset_v2\)', log)
        report['started'] = ids
        report['mmeLoaded'] = 'LEGACY_MME org.mikumikustudio.legacy.mme loaded from ' in log
        report['destroyed'] = len(ids) == 1 and f'LEGACY_MMD stopped and destroyed ({ids[0]})' in log
        report['unchanged'] = all(p.is_file() and sha(p) == digest for p, digest in protected.items())
        report['aliases'] = [p.name for p in (launch / 'project files').glob('*.pmd.efk')]
    cached, = cached_modules(root, report['entry'])
    if len(ids) != 1 or str(cached) not in log:
        raise RuntimeError('Expected the adapted module in one full SHA-256 directory')
    verify_key(cached, (cached.read_bytes(), args.facade.read_bytes(), ids[0].encode(), cached.name.encode()))
    if 'mme' in report:
        effect, = cached_modules(root, 'MMEffect.dll', MME_CACHE)
        bridge = effect.with_name('MMDFacade.dll')
        if sha(bridge) != sha(args.facade):
            raise RuntimeError('Unexpected MME facade image')
        verify_key(effect, (b'', effect.read_bytes(), bridge.read_bytes()))
        report.update(mmeCacheKey=effect.parent.name, mmeCachePathUnits=utf16_length(effect),
                      bridgePathUnits=utf16_length(bridge))
    report.update(cacheKey=cached.parent.name, cachePathUnits=utf16_length(cached))
    if report['mmeLoaded'] != ('mme' in report):
        raise RuntimeError('Unexpected MME loading state')
    # Module enumeration can report the short directory spelling. Preserve
    # the DLL basename and verify the actual file against each full cache key.
    report['loadedModules'] = {}
    for expected in ([cached, effect, bridge] if report['mmeLoaded'] else [cached]):
        actual, = [p for p in loaded if p.name.casefold() == expected.name.casefold()]
        if not actual.samefile(expected):
            raise RuntimeError(f'Loaded {actual} instead of {expected}')
        report['loadedModules'][expected.name] = dict(path=str(actual), units=utf16_length(actual),
                                                      cacheUnits=utf16_length(expected))
    if args.background_fx:
        verify_background_fx(log, report)
    if not report['destroyed'] or not report['unchanged'] or report['aliases'] or 'startup failed' in log:
        raise RuntimeError('Expected one complete plugin session and unchanged project inputs')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('release', 'packages', 'effekseer25', 'out'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--fixtures', nargs='+', type=Path, required=True)
    parser.add_argument('--mode', choices=('only', 'append', 'rejected'), action='append')
    parser.add_argument('--install-length', type=int, help='Pad only the installation root to this many UTF-16 units')
    parser.add_argument('--background-fx', action='store_true',
                        help='Require a real MME preview frame and background effect reuse before appending')
    args = parser.parse_args()
    if args.background_fx:
        if any(not source.name.endswith('-mme') for source in args.fixtures) or 'rejected' in (args.mode or []):
            parser.error('--background-fx requires an MME fixture and a successful project open')
        args.mode = args.mode or ['append']
    args.facade = args.release / 'MMDFacade.dll'
    args.out.mkdir(parents=True, exist_ok=True)
    base = Path(tempfile.mkdtemp(prefix='startup-pmm-', dir=args.out.resolve()))
    print(base, flush=True)
    report = dict(host=sha(args.release / 'MikuMikuStudio.exe'), facade=sha(args.facade), cases={})
    for source in args.fixtures:
        for mode in args.mode or ('only', 'append', 'rejected'):
            name = f'{source.name}-{mode}'
            if name in report['cases']:
                parser.error(f'Duplicate case {name}')
            case = report['cases'][name] = dict(passed=False, source=str(source.resolve()))
            try:
                run(args, source.resolve(), base / name, mode, case)
                case['passed'] = True
            except Exception as error:
                case['error'] = repr(error)
            print(name, case['passed'], case.get('models'), case.get('error'), flush=True)
            (base / 'report.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), 'utf8')
    return int(not all(case['passed'] for case in report['cases'].values()))


if __name__ == '__main__':
    raise SystemExit(main())
