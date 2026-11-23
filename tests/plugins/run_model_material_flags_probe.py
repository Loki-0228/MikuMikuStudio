"""Read PMD and PMX material flags in a native plugin before and after PMM reload."""
import argparse
import json
from pathlib import Path
import shutil

from run_camera_motion_write_probe import digest, isolated_env
from run_geometry_probe import pmd, pmx
from run_model_import_probe import ModelImportEditor
from run_project_sync_probe import gui_test_host, private_desktop
from pmd_selection_fixtures import make_fixture


def observed_flags(trace):
    result = {}
    marker = 'MODEL_MATERIAL_FLAGS\t'
    for line in trace.read_text(encoding='utf-8').splitlines():
        if marker in line:
            source, *flags = line.split(marker, 1)[1].split('\t')
            model = Path(source).name
            if model in result:
                raise ValueError(f'duplicate model flags for {source}')
            result[model] = list(map(int, flags))
    return result


def run(args):
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    exe = Path(shutil.copy2(args.exe, root / 'MikuMikuStudio.exe'))
    facade = Path(shutil.copy2(args.facade, root / 'MMDFacade.dll'))
    package = root / 'PLUGINS/ModelImportProbe'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package / 'ModelImportProbe.dll'))

    assets = root / '模型'
    make_fixture(assets, 255, [''] * 10)
    pmd_model = assets / 'fixture.pmd'
    pmd_model.write_bytes(pmd(material_index_counts=(3, 3, 0), material_edges=(1, 0, 1)))
    pmx_model = assets / 'flags.pmx'
    pmx_flags = [0, 1, 16, 17, 14]
    # The fixture has two triangles. Empty subsets still have material records.
    pmx_model.write_bytes(pmx(materials=tuple(zip(pmx_flags, (0, 3, 3, 0, 0), strict=True))))
    project = root / 'flags.pmm'
    expected = {pmd_model.name: [16, 0, 16], pmx_model.name: pmx_flags}
    report = dict(host=digest(exe), facade=digest(facade), plugin=digest(plugin), expected=expected,
                  sources={model.name: digest(model) for model in (pmd_model, pmx_model)}, cases=[])
    with private_desktop() as desktop:
        for stage in ('import', 'reopen'):
            trace = root / f'{stage}-host.log'
            env = dict(isolated_env(root), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
            command = [str(exe), '--test-ui=isolated', '--test-desktop=' + desktop, '--dx9']
            if stage == 'reopen':
                command.append(str(project))
            with gui_test_host(command, root, desktop, env, root / f'{stage}.log') as process:
                editor = ModelImportEditor(process)
                main = editor.wait(lambda: next((h for h, cls, _ in editor.windows()
                                   if cls == 'Polygon Movie Maker' and editor.api.IsWindowVisible(h)), None),
                                   'visible MMS window on private desktop')
                probe = editor.wait(editor.probe, 'native material probe loaded')
                if stage == 'import':
                    editor.load_model(main, pmd_model, 1)
                    editor.load_model(main, pmx_model, 2)
                else:
                    editor.wait_for_models(main, 2, 'PMM reopened with both models')
                editor.wait(lambda: editor.verify(probe, 16, allow_pending=True), 'read both material flag arrays')
                if stage == 'import':
                    editor.save_as(main, project)
                    editor.wait(lambda: any(h == main and project.name in title for h, _, title in editor.windows()),
                                'saved PMM title')
                editor.post(main, 0x10)
                if process.wait(90) != 0:
                    raise RuntimeError('MMS failed to exit normally')
            actual = observed_flags(trace)
            report['cases'].append(dict(stage=stage, pid=process.pid, desktop=desktop, actual=actual, passed=actual == expected))
            print(stage, actual, flush=True)
    report['passed'] = all(case['passed'] for case in report['cases'])
    (root / 'verification.json').write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding='utf-8')
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('exe', 'facade', 'probe', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    raise SystemExit(run(parser.parse_args()))
