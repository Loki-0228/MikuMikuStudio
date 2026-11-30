"""Exercise original MME's material-owned offscreen passes across model deletion history."""
import argparse
import configparser
import json
from pathlib import Path
import re
import shutil
import tempfile
import time
import traceback

from run_model_mme_history import (FX, MappingEditor, digest, fixture, gui_test_host,
                                   isolated_env, private_desktop)


def target_shader(name):
    declarations = f"""
texture {name} : OFFSCREENRENDERTARGET <
    string Format="A8R8G8B8"; int Width=64; int Height=64;
    float4 ClearColor={{0,0,0,1}}; float ClearDepth=1;
    string DefaultEffect="*=none;";
>;
sampler2D PassMap=sampler_state {{ Texture=<{name}>; MinFilter=Point; MagFilter=Point; }};
"""
    return declarations + FX.replace("return float4(0,1,0,1);", "return tex2D(PassMap,float2(.5,.5));")


def emitted_pages(file):
    raw = file.read_bytes()
    ini = configparser.ConfigParser(interpolation=None, strict=True)
    ini.read_string(raw.decode('utf-16' if raw.startswith((b'\xff\xfe', b'\xfe\xff')) else 'mbcs'))

    def relative(value):
        return (file.parent / value.strip('"')).resolve().relative_to(file.parent).as_posix().lower()

    models = {token: relative(path) for token, path in ini['Object'].items() if token.startswith('pmd')}

    def object_ref(raw_ref):
        match = re.fullmatch(r'(pmd\d+)(.*)', raw_ref.lower())
        if not match or match[1] not in models:
            raise ValueError(f'Unknown model reference {raw_ref}')
        return models[match[1]] + match[2]

    pages = {}
    for section in ini.sections():
        if section != 'Effect' and not section.startswith('Effect@'):
            continue
        rows = ini[section]
        page = {'rows': {}}
        if 'owner' in rows:
            page['owner'] = object_ref(rows['owner'])
        for key, value in rows.items():
            if key.startswith('pmd'):
                page['rows'][object_ref(key)] = (value.lower() if value.lower() in ('false', 'true', 'none', 'default')
                                                  else relative(value))
        pages[section.partition('@')[2].lower() or 'main'] = page
    return pages


class NestedEditor(MappingEditor):
    def snapshot_pages(self, main, scene, phase, report):
        # Save As through the ordinary host so original MME serializes its live assignment table.
        self.snapshot(main, scene, phase, {'snapshots': {}})
        pages = emitted_pages(scene / (phase + '.emm'))
        report['pages'][phase] = pages
        print(phase, pages, flush=True)
        return pages

    def select_page(self, dialog, index):
        tabs = []

        @self.callback
        def collect(h, _):
            if self.classname(h) == 'SysTabControl32' and self.api.IsWindowVisible(h):
                tabs.append(h)
            return True

        self.api.EnumChildWindows(dialog, collect, 0)
        if len(tabs) != 1:
            raise RuntimeError(f'Expected one tab control, found {len(tabs)}')
        tab = tabs[0]
        self.wait(lambda: self.send(tab, 0x1304) > index, f'MME tab {index}')  # TCM_GETITEMCOUNT
        current = self.send(tab, 0x130b)
        for _ in range(abs(index - current)):
            key = 0x27 if index > current else 0x25
            self.send(tab, 0x100, key)
            self.send(tab, 0x101, key)
        if self.send(tab, 0x130b) != index:
            raise RuntimeError(f'MME did not switch from tab {current} to {index}')


def check(actual, expected, label):
    if actual != expected:
        raise AssertionError(f'{label}: expected {expected!r}, got {actual!r}')


def verify_before(pages, targets):
    main = pages['main']['rows']
    check(main['first.pmx[0]'], 'root.fx', 'root material FX')
    check(main['other.pmx'], 'survivor.fx', 'surviving model FX')
    check(set(pages), {'main', *(name.lower() for name, _ in targets)}, 'registered MME pages')
    for index, (name, _) in enumerate(targets):
        owner = 'first.pmx[0]' if index == 0 else 'other.pmx@' + targets[index - 1][0].lower()
        assigned = targets[index + 1][1] if index + 1 < len(targets) else 'leaf.fx'
        check(pages[name.lower()]['owner'], owner, name + ' owner')
        check(pages[name.lower()]['rows']['other.pmx'], assigned, name + ' FX')


def run(args):
    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='nested-', dir=args.out.resolve()))
    print(case, flush=True)
    exe = Path(shutil.copy2(args.install / 'MikuMikuStudio.exe', case))
    facade = Path(shutil.copy2(args.install / 'MMDFacade.dll', case))
    legacy = case / 'PLUGINS/LEGACY/MMEffect'
    legacy.mkdir(parents=True)
    mme = Path(shutil.copy2(args.originals / 'MMEffect.dll', legacy))
    (legacy / 'MMEffect.ini').write_text('[System]\nSkipValidation=true\nEMMAutoSave=true\n', encoding='ascii')
    scene = case / 'scene'
    scene.mkdir()
    for name in ('first', 'other'):
        (scene / (name + '.pmx')).write_bytes(fixture(alpha_order=True))
    targets = [('Layer', 'root.fx'), ('Child', 'branch.fx')]
    targets.extend((f'Pass{i}', f'branch{i}.fx') for i in range(3, args.depth + 1))
    for name, filename in targets:
        (scene / filename).write_text(target_shader(name), encoding='ascii')
    for name, shader in {'leaf': FX, 'survivor': FX.replace('0,1,0,1', '0,0,1,1'),
                         'changed': FX.replace('0,1,0,1', '1,0,0,1')}.items():
        (scene / (name + '.fx')).write_text(shader, encoding='ascii')
    report = dict(passed=False, hostSha256=digest(exe), facadeSha256=digest(facade), mmeSha256=digest(mme),
                  entry='plugin' if args.remove_probe else 'window', depth=args.depth, on12=bool(args.on12), pages={})
    if args.remove_probe:
        dest = case / 'PLUGINS/ModelImportProbe'
        dest.mkdir()
        report['probeSha256'] = digest(Path(shutil.copy2(args.remove_probe, dest)))
    if args.on12:
        dest = case / 'PLUGINS/dx12mmepatch'
        dest.mkdir()
        report['patchSha256'] = digest(Path(shutil.copy2(args.on12, dest)))
    env = dict(isolated_env(case), MMS_TEST_DISABLE_IME='1', MMS_TEST_MODEL_A=str(scene / 'first.pmx'))
    try:
        for phase, project in [('history', 'first.pmx'), ('reopen', 'undo-again.pmm')]:
            trace = case / (phase + '.log')
            with private_desktop() as desktop, gui_test_host(
                    [str(exe), '--dx12' if args.on12 else '--dx9', '--test-ui=isolated',
                     '--test-desktop=' + desktop, str(scene / project)], case, desktop,
                    dict(env, MIKUMIKUSTUDIO_TRACE_FILE=str(trace)), case / (phase + '-stdio.log')) as proc:
                editor = NestedEditor(proc)
                report[phase + 'Pid'] = proc.pid
                check(proc.actual_desktop, desktop, phase + ' isolated desktop')
                report[phase + 'Desktop'] = proc.actual_desktop
                editor.confirm_backend(trace, args.on12)
                report[phase + 'Backend'] = [line for line in trace.read_text(errors='replace').splitlines()
                                              if 'MME_BACKEND ' in line]
                main = editor.main_ready(1 if phase == 'history' else 2)

                def snap(name):
                    return editor.snapshot_pages(main, scene, name, report)

                if phase == 'history':
                    editor.load_model(main, scene / 'other.pmx', 2)
                    dialog, view = editor.mapping(main)
                    root_count = editor.send(view, 0x1004)
                    if root_count not in (2, 3):
                        raise RuntimeError(f'Unexpected number of main MME rows: {root_count}')
                    first = root_count - 2
                    editor.assign(dialog, view, first + 1, scene / 'survivor.fx')
                    editor.row(view, first)
                    editor.send(dialog, 0x111, 40006)  # Extract Subset
                    editor.wait(lambda: editor.send(view, 0x1004) == root_count + 2, 'PMX material rows')
                    editor.assign(dialog, view, first + 1, scene / 'root.fx')
                    editor.close_mapping(dialog)
                    check(snap('root')['layer']['owner'], 'first.pmx[0]', 'initial layer owner')
                    for index, (page_name, _) in enumerate(targets, 1):
                        last = index == len(targets)
                        label = 'before' if last else f'assigned-{page_name}'
                        filename = 'leaf.fx' if last else targets[index][1]
                        dialog, view = editor.mapping(main)
                        editor.select_page(dialog, index)
                        editor.assign(dialog, view, editor.send(view, 0x1004) - 1, scene / filename)
                        editor.close_mapping(dialog)
                        before = snap(label)
                        if not last:
                            child_name = targets[index][0].lower()
                            # Old MME can publish a newly assigned FX before its next draw registers its target.
                            for retry in range(1, 5):
                                if child_name in before:
                                    break
                                time.sleep(1)
                                before = snap(f'{label}-retry{retry}')
                            if child_name not in before:
                                raise RuntimeError(f'MME did not register {child_name} after assigning {filename}')
                            check(before[child_name]['owner'], 'other.pmx@' + page_name.lower(), child_name + ' owner')
                    verify_before(before, targets)

                    if args.remove_probe:
                        editor.choose(main, 436, 2)
                        probe = editor.wait(editor.probe, 'model removal ABI plugin')
                        editor.verify(probe, 26)
                        editor.wait(lambda: editor.verify(probe, 2, allow_pending=True), 'ABI model removal')
                    else:
                        editor.confirm_first_removal(main)
                    editor.wait_for_models(main, 1, 'first PMX removed')
                    if args.remove_probe:
                        check(editor.send(editor.combo(main, 436), 0x147), 1, 'surviving selection after removal')
                    deleted = snap('deleted')
                    check(set(deleted), {'main'}, 'pages after removal')
                    check(deleted['main']['rows']['other.pmx'], 'survivor.fx', 'surviving FX after removal')
                    dialog, view = editor.mapping(main)
                    editor.select_page(dialog, 0)
                    editor.assign(dialog, view, editor.send(view, 0x1004) - 1, scene / 'changed.fx')
                    editor.close_mapping(dialog)
                    changed = snap('survivor-edit')
                    check(changed['main']['rows']['other.pmx'], 'changed.fx', 'independent edit')
                    expected = dict(before, main=dict(before['main'], rows={
                        **before['main']['rows'], 'other.pmx': 'changed.fx'}))
                    for label, cmd, count, values in (('undo', 400, 2, expected), ('redo', 401, 1, changed),
                                                      ('undo-again', 400, 2, expected)):
                        editor.undo_redo(main, cmd)
                        editor.wait_for_models(main, count, label)
                        if args.remove_probe:
                            check(editor.send(editor.combo(main, 436), 0x147), count, label + ' selected model')
                        check(snap(label), values, label + ' owners and assignments')
                else:
                    check(snap('reopened'), expected, 'owners and assignments after fresh-process reopen')
                editor.finish(main, report, phase)
                check(report[phase + 'ExitCode'], 0, phase + ' exit code')
                if phase == 'history':
                    errors = [line for line in trace.read_text(errors='replace').splitlines()
                              if 'MME_HISTORY' in line and 'failed' in line]
                    report['historyErrors'] = errors
                    check(errors, [], 'MME history capture and replay errors')
        report['passed'] = True
    except Exception:
        report['error'] = traceback.format_exc()
    (case / 'result.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(report.get('error', 'PASS'), flush=True)
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('install', 'originals', 'out'):
        parser.add_argument('--' + arg, type=Path, required=True)
    parser.add_argument('--remove-probe', type=Path)
    parser.add_argument('--on12', type=Path)
    parser.add_argument('--depth', type=int, default=2, help='number of nested offscreen passes to assign in MME')
    options = parser.parse_args()
    if options.depth < 2:
        parser.error('nested history requires at least two passes')
    raise SystemExit(run(options))
