"""Exercise the public mixed edit transaction in two ordinary production backends."""
import argparse
import ctypes
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import traceback

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop
from run_camera_motion_write_probe import digest, isolated_env
from run_facade_native_attachment_probe import discard_prompt, visible_dialogs
from run_facade_native_flags_probe import desktop_receipt
from run_signed_dependency_probe import DependencyEditor
from run_signed_scene_probe import write_rig

MESSAGE = 0x817C
CLASS = 'MMSOrdinaryMotionTransactionProbe'


def write(path, data):
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding='utf-8')


def main_window(editor):
    return next((h for h, cls, _ in editor.windows() if cls == 'Polygon Movie Maker'), None)


def probe_window(editor):
    child = None
    while child := editor.api.FindWindowExW(ctypes.c_void_p(-3), child, CLASS, None):
        if editor.owns(child):
            return child
    return None


def step(editor, probe, row, op, name):
    before = editor.send(probe, MESSAGE, 0)
    result = editor.send(probe, MESSAGE, op)
    item = dict(action=name, op=op, queueResult=result)
    row['steps'].append(item)
    if result != 0:
        raise RuntimeError(f'{name}: queue result {result}')
    editor.wait(lambda: editor.send(probe, MESSAGE, 0) == before + 1, name)
    item['taskResult'] = editor.send(probe, MESSAGE, 9)
    if item['taskResult'] != 0:
        raise RuntimeError(f"{name}: public ABI assertion failed; see host-trace.log")


def buttons(editor, main, row, expected):
    controls = [editor.api.GetDlgItem(main, i) for i in (400, 401)]
    if not all(controls):
        raise RuntimeError('Undo or Redo button missing')
    observed = tuple(bool(editor.api.IsWindowEnabled(h)) for h in controls)
    row['steps'].append(dict(action='undo/redo buttons', observed=observed, expected=expected))
    if observed != expected:
        raise RuntimeError(f'Undo/Redo buttons {observed}, expected {expected}')


def close_host(proc, editor, main, row):
    editor.post(main, 0x10)
    deadline = time.monotonic() + 45
    seen = set()
    while time.monotonic() < deadline and proc.poll() is None:
        try:
            dialogs = visible_dialogs(proc.pid)
        except OSError as error:
            if error.winerror not in (1400, 1421) or editor.api.IsWindow(main):
                raise
            dialogs = []
        for dialog, title in dialogs:
            if dialog not in seen:
                if not discard_prompt(dialog, main, proc, row, 'close'):
                    raise RuntimeError(f'unexpected dialog while closing: {title}')
                seen.add(dialog)
        try:
            proc.wait(.05)
        except subprocess.TimeoutExpired:
            pass
    row['systemExitCode'] = proc.wait(1)
    row['exitSource'] = 'WaitForSingleObject/GetExitCodeProcess on CreateProcessW handle'
    if row['systemExitCode'] != 0:
        raise RuntimeError(f"host exit {row['systemExitCode']:#x}")
    row['naturalExit'] = True


def run_host(install, backend, phase, project, output, record):
    record.mkdir()
    trace = record / 'host-trace.log'
    report = dict(phase=phase, backend=backend, steps=[], passed=False, naturalExit=False)
    service_dir = str(record / 'text-service')
    os.environ['MMS_TEST_TEXT_SERVICE_DIR'] = service_dir
    env = dict(isolated_env(install), MMS_TEST_DISABLE_IME='1',
               MMS_CACHE_MANAGER_DIR=str(install / 'cache'), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    env.pop('MMS_PLUGIN_TEST_DIR', None)
    env.pop('MMS_TEST_BONE_BATCH_HISTORY_BYTES', None)
    if phase == 'budget':
        env['MMS_TEST_BONE_BATCH_HISTORY_BYTES'] = '256'
    try:
        with private_desktop() as desktop:
            command = [str(install / 'MikuMikuStudio.exe'), '--' + backend, '--test-ui=isolated',
                       '--test-desktop=' + desktop, str(project)]
            report['command'] = command
            with gui_test_host(command, install, desktop, env, record / 'process.log') as proc:
                report['pid'] = proc.pid
                editor = DependencyEditor(proc)
                main = editor.wait(lambda: main_window(editor), 'host window')
                report['desktop'] = desktop_receipt(main, proc.pid, desktop)
                if report['desktop']['receivesInput']:
                    raise RuntimeError('acceptance requires non-input desktop')
                try:
                    editor.wait(lambda: not editor.dismiss_model_information() and editor.api.GetDlgItem(main, 436),
                                'ordinary model selector created')
                    if phase == 'seed':
                        editor.wait_for_models(main, 1, 'first PMX load and information dialog')
                    probe = editor.wait(lambda: probe_window(editor), 'manifestless transaction probe', timeout=20)
                    report['probeWindow'] = desktop_receipt(probe, proc.pid, desktop, main=main)
                    if phase == 'seed':
                        editor.load_model(main, install / 'slot-B.pmx', 2)
                        step(editor, probe, report, 1, 'both slots initially empty')
                        editor.save_as(main, output)
                    else:
                        editor.wait_for_models(main, 2, 'two project models')
                        editor.wait(lambda: project.name.casefold() in ''.join(
                            title for h, _, title in editor.windows() if h == main).casefold(),
                            'startup PMM opening completed')
                        if phase == 'write':
                            # Select the second of two models bearing the same internal display name.
                            editor.choose(main, 436, 2)
                            step(editor, probe, report, 1, 'capture both frame-zero anchors and initial plugin state')
                            buttons(editor, main, report, (False, False))
                            result = editor.send(probe, MESSAGE, 10)
                            report['directUnauthorizedResult'] = result
                            if result != -7:
                                raise RuntimeError(f'direct window callback admission: {result}')
                            for op, name in [(8, 'worker thread rejected'), (11, 'revision mismatch rejected'),
                                             (2, 'invalid last morph row rejected'),
                                             (12, '16 MiB ordinary history limit rejects staged native batch plus serialized undo/redo images'),
                                             (3, 'participant preparation fails')]:
                                step(editor, probe, report, op, name)
                                step(editor, probe, report, 1, 'no native or participant changes')
                                buttons(editor, main, report, (False, False))
                            step(editor, probe, report, 4, 'one mixed transaction committed')
                            step(editor, probe, report, 5, 'both slots and participant published')
                            step(editor, probe, report, 6, 'pre-edit bone source in valid mixed batch rejected')
                            step(editor, probe, report, 5, 'no partial writes after stale source')
                            buttons(editor, main, report, (True, False))
                            editor.choose(main, 436, 1)
                            buttons(editor, main, report, (True, False))
                            editor.send(main, 0x111, 400)
                            step(editor, probe, report, 1, 'ordinary Undo restored all four tracks and participant')
                            buttons(editor, main, report, (False, True))
                            editor.choose(main, 436, 2)
                            buttons(editor, main, report, (False, True))
                            step(editor, probe, report, 2, 'invalid batch on live Redo branch')
                            buttons(editor, main, report, (False, True))
                            editor.send(main, 0x111, 401)
                            step(editor, probe, report, 5, 'ordinary Redo replayed all four tracks and participant')
                            buttons(editor, main, report, (True, False))
                            editor.save_as(main, output)
                        elif phase == 'reopen':
                            step(editor, probe, report, 5, 'persisted PMM tracks and serialized participant')
                            buttons(editor, main, report, (False, False))
                        elif phase == 'budget':
                            step(editor, probe, report, 7, '256-byte history budget rejected mixed native staging')
                            step(editor, probe, report, 1, 'budget rejection preserved both slots and participant')
                            buttons(editor, main, report, (False, False))
                    if output:
                        editor.wait(lambda: editor.api.IsWindowEnabled(main), 'Save As completed')
                        report['savedPMM'] = dict(path=str(output), sha256=digest(output))
                    log = trace.read_text(encoding='utf-8', errors='replace')
                    if 'native DLL discovered without a manifest' not in log:
                        raise RuntimeError('missing manifestless discovery trace')
                    markers = (['DX12 viewport generation=', 'DX12 viewport presented first frame']
                               if backend == 'dx12' else ['MME_BACKEND DX9 selected explicitly'])
                    report['backendTrace'] = [line for line in log.splitlines() if any(m in line for m in markers)]
                    if any(marker not in log for marker in markers) or (backend == 'dx9' and 'DX12 viewport presented' in log):
                        raise RuntimeError(f'missing backend evidence for {backend}')
                    report['publicReadbacks'] = [line for line in log.splitlines() if 'transaction-test' in line]
                finally:
                    if proc.poll() is None:
                        close_host(proc, editor, main, report)
                    else:
                        report['systemExitCode'] = proc.wait(1)
                        raise RuntimeError(f"host exited independently before requested close: {report['systemExitCode']}")
                report['passed'] = True
        return report
    except Exception:
        report['error'] = traceback.format_exc()
        raise
    finally:
        write(record / 'receipt.json', report)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--host', type=Path, required=True)
    parser.add_argument('--probe', type=Path, required=True)
    parser.add_argument('--support', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    install = out / 'install'
    install.mkdir()
    for path in args.support.iterdir():
        if path.is_file() and path.suffix.lower() in ('.dll', '.zip'):
            shutil.copy2(path, install / path.name)
    for name in ('redist',):
        if (args.support / name).is_dir():
            shutil.copytree(args.support / name, install / name)
    for name in ('Local', 'Roaming', 'data'):
        (install / name).mkdir()
    write(install / 'data/settings.json', dict(schemaVersion=1, sections=dict(
        autosave=dict(enabled=False), history=dict(recordAdjustments=False, steps=64, memoryMiB=16))))
    exe = Path(shutil.copy2(args.host, install / 'MikuMikuStudio.exe'))
    package = install / 'PLUGINS/Transaction'
    package.mkdir(parents=True)
    probe = Path(shutil.copy2(args.probe, package / 'ordinary_motion_transaction_probe.dll'))
    for slot in 'AB':
        write_rig(install / f'slot-{slot}.pmx')
    report = dict(hostSha256=digest(exe), pluginSha256=digest(probe), passed=False, processes=[])
    try:
        seed = install / 'seed.pmm'
        report['processes'].append(run_host(install, 'dx9', 'seed', install / 'slot-A.pmx', seed, out / 'seed'))
        for backend in ('dx9', 'dx12'):
            saved = install / (backend + '-published.pmm')
            for phase, source, output in [('write', seed, saved), ('reopen', saved, None), ('budget', seed, None)]:
                result = run_host(install, backend, phase, source, output, out / (backend + '-' + phase))
                report['processes'].append(result)
        if len({p['pid'] for p in report['processes']}) != len(report['processes']):
            raise RuntimeError('independent startup was not observed')
        report['passed'] = True
    except Exception:
        report['error'] = traceback.format_exc()
        raise
    finally:
        write(out / 'receipt.json', report)


if __name__ == '__main__':
    main()
