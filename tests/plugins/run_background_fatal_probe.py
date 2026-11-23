"""Verify unattended startup errors in a Release host on a Windows non-input desktop.

Use an x64 MSVC developer shell to build the incomplete callback fixture, or pass
--fixture with the DLL from a previous run. --baseline expects the old modal UI.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import time

from run_camera_motion_write_probe import Editor, digest, isolated_env
from run_isolated_ui_probe import close_desktop, handle, identity, input_desktop, open_desktop, owned_windows
from run_project_sync_probe import gui_test_host, private_desktop, thread_desktop_name

FACADE_TITLE = 'MMDFacade：MME 加载失败'
FATAL_TITLE = 'MikuMikuStudio - 致命错误 / Fatal error'
D3D_TITLE = 'Direct3D::Init'
FATAL_EXIT = 0xE0000004


def build_incomplete_effect(directory):
    directory.mkdir()
    for lib, module, symbol in [('mmd', 'MikuMikuDance.exe', 'ExpGetPmdNum'),
                                ('hack', 'MMHack.dll', 'GetMMDMainWindow')]:
        (directory / (lib + '.def')).write_text(f'LIBRARY {module}\nEXPORTS\n    {symbol}\n', encoding='ascii')
        subprocess.run(['lib', '/nologo', '/machine:x64', f'/def:{lib}.def', f'/out:{lib}.lib'],
                       cwd=directory, check=True)
    # It imports valid legacy services but implements none of the MME callbacks.
    # The production Facade rejects it before graphics initialization.
    (directory / 'fixture.c').write_text(
        '__declspec(dllimport) int ExpGetPmdNum(void);\n'
        '__declspec(dllimport) void *GetMMDMainWindow(void);\n'
        '__declspec(dllexport) int FixtureImportCount(void) {\n'
        '    return GetMMDMainWindow() ? ExpGetPmdNum() : 0;\n}\n', encoding='ascii')
    subprocess.run(['cl', '/nologo', '/c', '/TC', '/O2', '/Zl', 'fixture.c'], cwd=directory, check=True)
    subprocess.run(['link', '/nologo', '/dll', '/noentry', '/nodefaultlib', '/out:IncompleteEffect.dll',
                    'fixture.obj', 'mmd.lib', 'hack.lib'], cwd=directory, check=True)
    return directory / 'IncompleteEffect.dll'


def prepare(case, args, source, fixture):
    case.mkdir()
    exe = Path(shutil.copy2(args.exe, case / 'MikuMikuStudio.exe'))
    shutil.copy2(args.facade, case / 'MMDFacade.dll')
    (case / 'data').mkdir()
    if source == 'incomplete-effect':
        package = case / 'PLUGINS' / 'effect'
        package.mkdir(parents=True)
        shutil.copy2(fixture, package / 'MMEffect.dll')
        manifest = dict(schemaVersion=1, id='org.example.incomplete-mme', name='Incomplete callback fixture',
                        version='1.0.0', kind='legacy_mme', entry='MMEffect.dll', architecture='x64',
                        minWindows='6.1.0', reloadPolicy='restart')
        (package / 'plugin.json').write_text(json.dumps(manifest), encoding='utf-8')
    return exe


def observe(process, interactive, state, trace):
    editor = Editor(process)
    deadline = time.monotonic() + 65
    acknowledged = {}
    closed_main = False
    while process.poll() is None:
        assert not owned_windows(interactive, {process.pid}), 'test window on the input desktop'
        for hwnd, kind, title in editor.windows():
            if kind == '#32770' and title:
                if title not in state['dialogs']:
                    state['dialogs'].append(title)
                    print(state['mode'], state['source'], title, flush=True)
                if title not in (D3D_TITLE, FACADE_TITLE, FATAL_TITLE):
                    raise RuntimeError(f'Unexpected dialog on private desktop: {title!r}')
                if time.monotonic() > acknowledged.get((hwnd, title), 0):
                    # These three known host reports are single-button message boxes.
                    # WM_CLOSE also works with a hidden or localized default button.
                    editor.post(hwnd, 0x10)
                    if title not in state['acknowledged']:
                        state['acknowledged'].append(title)
                    acknowledged[hwnd, title] = time.monotonic() + 1
            elif (state['source'] == 'device' and kind == 'Polygon Movie Maker' and not closed_main and
                  trace.is_file() and 'MME_BACKEND DX9 selected' in trace.read_text(encoding='utf-8')):
                # Some adapters can create their ordinary D3D9 device on a non-input desktop.
                editor.post(hwnd, 0x10)
                closed_main = True
        if time.monotonic() >= deadline:
            raise TimeoutError(f'Host did not exit; observed {state["dialogs"]!r}')
        try:
            process.wait(.03)  # Service synchronous desktop messages while awaiting window creation.
        except subprocess.TimeoutExpired:
            pass
    state['exitCode'] = process.poll()
    state['closedHealthyMain'] = closed_main


def check(case, state, baseline, trace):
    logs = list(case.rglob('error-*.log'))
    state['errorLogs'] = [str(p.relative_to(case)) for p in logs]
    report = '\n'.join(p.read_text(encoding='utf-8-sig') for p in logs)
    if state['source'] == 'incomplete-effect':
        assert state['exitCode'] == FATAL_EXIT, state
        assert len(logs) == 1 and 'code: 0xE0000004' in report and 'window / Direct3D initialization failed' in report
        state['startupReason'] = 'built-in MME bridge initialization failed'
        assert state['startupReason'] in trace.read_text(encoding='utf-8') and state['startupReason'] in report
        assert state['dialogs'] == ([FACADE_TITLE, FATAL_TITLE] if baseline else []), state
    elif state['closedHealthyMain']:
        assert state['exitCode'] == 0 and not state['dialogs'], state
    else:
        assert state['exitCode'] == 1 and state['dialogs'] == ([D3D_TITLE] if baseline else []), state
        if not baseline:
            assert len(logs) == 1 and 'STARTUP_FAILURE CreateUIControls returned false; exit=1' in report
            device = re.search(r'Direct3D CreateDevice failed: hr=(0x[\da-fA-F]+) adapter=(\d+) attempts=(\d+)', report)
            if device:
                state.update(hresult=device[1], adapter=int(device[2]), attempts=int(device[3]))
            else:
                assert 'Direct3DCreate9 failed' in report, 'missing graphics factory/device failure diagnostic'
    if logs:
        assert f'process: {state["pid"]} ' in report and f'TEST_UI mode={state["mode"]}' in report
        reason = re.search(r'/ reason: ([^\r\n]+)', report)
        phase = re.search(r'/ phase: ([^\r\n]+)', report)
        assert reason and phase, 'diagnostic lacks its reason or phase'
        state.update(logReason=reason[1], logPhase=phase[1])
        if state['source'] == 'incomplete-effect':
            state['logExceptionCode'] = '0xE0000004'
        elif not baseline:
            state['startupReason'] = device[0] if device else 'Direct3DCreate9 failed'
        if not baseline:
            assert 'only after OK' not in report
    state['passed'] = True


def run(args):
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    fixture = args.fixture or build_incomplete_effect(root / 'fixture')
    report = dict(host=digest(args.exe), facade=digest(args.facade), fixture=digest(fixture), baseline=args.baseline,
                  cases=[], passed=False)
    try:
        with handle(input_desktop(0, False, 0x41), close_desktop) as interactive:
            assert identity(interactive)[1]
            for source in ([args.source] if args.source else ('device', 'incomplete-effect')):
                for mode in ('hidden', 'taskbar'):
                    case = root / (source + '-' + mode)
                    exe = prepare(case, args, source, fixture)
                    state = dict(mode=mode, source=source, dialogs=[], acknowledged=[], passed=False)
                    report['cases'].append(state)
                    trace = case / 'trace.log'
                    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
                    with private_desktop() as desktop, handle(open_desktop(desktop, 0, False, 0x41), close_desktop) as desk:
                        assert identity(desk) == (desktop, False) and thread_desktop_name() == desktop
                        command = [str(exe), '--test-ui=' + mode, '--dx9']
                        with gui_test_host(command, case, desktop, env, case / 'process.log',
                                           allow_windowless_exit=True) as process:
                            state.update(pid=process.pid, requestedDesktop=desktop, observedDesktop=process.actual_desktop)
                            observe(process, interactive, state, trace)
                        assert identity(desk) == (desktop, False)
                    check(case, state, args.baseline, trace)
                    print(source, mode, state['exitCode'], state['dialogs'], flush=True)
            report['passed'] = all(case['passed'] for case in report['cases'])
    except Exception as error:
        report['error'] = f'{type(error).__name__}: {error}'
        raise
    finally:
        (root / 'verification.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('exe', 'facade', 'output'):
        parser.add_argument('--' + option, type=Path, required=True)
    parser.add_argument('--fixture', type=Path, help='Previously built incomplete effect test DLL')
    parser.add_argument('--source', choices=('device', 'incomplete-effect'), help='Limit the run to one failure source')
    parser.add_argument('--baseline', action='store_true', help='Expect the old application dialogs')
    run(parser.parse_args())
