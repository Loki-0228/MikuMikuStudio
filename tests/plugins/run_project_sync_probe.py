"""Verify ordinary MMS save and window modes on an inactive Windows desktop."""
import argparse
import base64
import ctypes as c
from ctypes import wintypes as w
from contextlib import nullcontext
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys

from run_accessory_delete_probe import DeleteEditor, isolated_env
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import private_desktop, gui_test_host, thread_desktop_name

IDS = ('org.example.sync-storage-a', 'org.example.sync-storage-b')
OLD = 'org.example.storage-v10'


def install(root, dll):
    for identity in (*IDS, OLD):
        package = root / 'PLUGINS' / identity
        package.mkdir(parents=True)
        shutil.copy2(dll, package / 'fixture.dll')
        manifest = dict(schemaVersion=1, id=identity, name=identity, version='1.0.0',
                        kind='native', architecture='x64', abi=dict(major=1, minMinor=0),
                        entry='fixture.dll', minWindows='6.1.7601',
                        capabilities=['storage.serializer', 'ui.command'],
                        requiresServices=[dict(id='mms.storage', major=1, minMinor=int(identity in IDS))],
                        dependencies=[], nativeDependencies=[], reloadPolicy='restart')
        (package / 'plugin.json').write_text(json.dumps(manifest), encoding='utf-8')


def events(log, event):
    lines = log.read_text(encoding='utf-8').splitlines() if log.exists() else []
    return [line.split('\t')[1:] for line in lines if line.startswith(event + '\t')]


def verify_baseline(log, request, identities, saved_request):
    rows = [r for r in events(log, 'BASELINE') if int(r[1]) == request]
    assert len(rows) == len(identities) and {r[0] for r in rows} == set(identities), rows
    generations = {int(r[2]) for r in rows}
    assert len(generations) == 1 and min(generations) > 0
    for identity, _, _, status, value in rows:
        expected = saved_request * 10 + IDS.index(identity) + 1
        assert int(status) == 0 and int(value) == expected, (request, identity, status, value, expected)
    return generations.pop()


def receipt(ui, log, kind, count=2, result=0, after=0, timeout=25, saved_request=None):
    def received():
        rows = [r for r in events(log, 'FINISH') if len(r) == 6 and int(r[2]) == kind
                and int(r[-1]) == result and int(r[1]) > after]
        return rows if len(rows) >= count else None

    rows = ui.wait(received, 'serializer results', timeout=timeout)
    assert len(rows) == count and {r[0] for r in rows} == set(IDS[:count]), rows
    request, _, path, thread = rows[0][1:5]
    assert all(r[1:5] == rows[0][1:5] for r in rows) and int(thread) == ui.proc.tid
    assert all(r[:-1] in events(log, 'CAPTURE') for r in rows)
    verify_baseline(log, int(request), IDS[:count], int(request) if saved_request is None else saved_request)
    return int(request), Path(path)


def verify_disk(path, request):
    side = path.with_name(path.name + '.mms-plugins.json')
    data = json.loads(side.read_bytes())
    assert data['mainSha256'] == hashlib.sha256(path.read_bytes()).hexdigest()
    assert not path.with_suffix('.emm').exists()
    for index, identity in enumerate((*IDS, OLD)):
        record = data['plugins'][identity]
        assert record['schemaVersion'] == 1
        value, = struct.unpack('<i', base64.b64decode(record['data'], validate=True))
        assert value == (request * 10 + index + 1 if identity in IDS else 0), (identity, value)
    return side


class ThreadInfo(c.Structure):
    _fields_ = [('size', w.DWORD), ('flags', w.DWORD), ('active', w.HWND), ('focus', w.HWND),
                ('capture', w.HWND), ('menu', w.HWND), ('move', w.HWND), ('caret', w.HWND), ('rect', w.RECT)]


def main_window(ui, name=''):
    return ui.wait(lambda: next((h for h, cls, title in ui.windows()
                   if cls == 'Polygon Movie Maker' and name in title), None), 'MMS window on private desktop')


def run(args):
    local = args.background_project is not None
    if args.local_window and not local:
        raise ValueError('--local-window requires --background-project')
    if args.host_checks and (args.exe.name.lower() != 'sidebar_resize_tests.exe'
                             or b'--project-sync-only' not in args.exe.read_bytes()):
        raise ValueError('--host-checks requires the sidebar_resize_tests host with project sync checks')
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    exe = root / 'MikuMikuStudio.exe'
    shutil.copy2(args.exe, exe)
    if args.data:
        shutil.copytree(args.data, root / 'data')
    install(root, args.plugin)
    options, marker = root / 'autosave.ini', root / 'deny-capture'
    if args.host_checks:
        log = root / 'host-plugin.log'
        options.write_text('[autosave]\nenabled=0\nmaxBackups=4\n', encoding='ascii')
        env = dict(isolated_env(root), MIKUMIKUSTUDIO_AUTOSAVE_CONFIG=str(options), MMS_ABI_PROBE_LOG=str(log))
        startup = subprocess.STARTUPINFO()
        startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = 0
        with (root / 'host.log').open('wb') as out:
            subprocess.run([str(exe), '--project-sync-only'], env=env, cwd=root, stdout=out, stderr=out,
                           startupinfo=startup, creationflags=subprocess.CREATE_NO_WINDOW, check=True, timeout=90)
        groups = {}
        captures = events(log, 'CAPTURE')
        for row in events(log, 'FINISH'):
            assert row[:-1] in captures
            groups.setdefault(int(row[1]), []).append(row)
        expected = [(2, 0, IDS), (4, 0, IDS), (4, -11, IDS), (4, -11, IDS[:1]), (6, 0, IDS),
                    (2, 0, IDS), (2, 0, IDS)]
        assert len(groups) == len(expected) and sum(map(len, groups.values())) == len(captures)
        first, copied, _, _, _, held, direct = sorted(groups)
        baselines = [first, first, first, first, first, copied, direct]
        generations = {}
        for (request, rows), (kind, result, identities), baseline in zip(sorted(groups.items()), expected, baselines):
            assert sorted(r[0] for r in rows) == sorted(identities)
            assert all(r[1:] == rows[0][1:] for r in rows)
            assert (int(rows[0][2]), int(rows[0][-1])) == (kind, result)
            generations[request] = verify_baseline(log, request, identities, baseline)
            if result == 0:
                verify_disk(Path(rows[0][3]), request)
        assert generations[held] == generations[first] and generations[direct] != generations[held]
        report = dict(hostSha256=hashlib.sha256(exe.read_bytes()).hexdigest(), hiddenHost=True,
                      passed=['save-as', 'copy', 'existing-destination-refusal', 'second-provider-refusal',
                              'crash-backup-path', 'receipt-after-reopen', 'synchronous-publication', 'readSaved-in-finished'])
        (root / 'verification.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        print(json.dumps(report, indent=2))
        return
    target = root / '同步保存.pmm'
    outcomes = []
    mode = (args.local_window or 'hidden') if local else 'isolated'
    if local:
        if b'TEST_UI mode=%ls' not in exe.read_bytes():
            raise ValueError('Background startup requires an MMS executable with test UI modes')
        shutil.copy2(args.background_project, target)
    desktop_context = nullcontext(thread_desktop_name()) if local else private_desktop()
    with desktop_context as desktop:
        for label in (mode, 'manual', 'numbered'):
            log, trace = root / (label + '-plugin.log'), root / (label + '-host.log')
            options.write_text('[autosave]\nenabled=' + str(int(label == 'manual')) +
                               '\nintervalMinutes=1\nmaxBackups=4\nnumberedManualVersions=' +
                               str(int(label == 'numbered')) + '\ndirectory=' + str(root / 'backup') + '\n', encoding='utf-8')
            env = dict(isolated_env(root), MIKUMIKUSTUDIO_AUTOSAVE_CONFIG=str(options),
                       MIKUMIKUSTUDIO_TRACE_FILE=str(trace), MMS_ABI_PROBE_LOG=str(log),
                       MMS_SYNC_DENY_MARKER=str(marker))
            open_target = label == 'numbered' or (local and label == 'manual')
            cmd = [str(exe), '--test-ui=' + mode, '--dx9']
            if not local:
                cmd.append('--test-desktop=' + desktop)
            if label == 'isolated':
                env['MMS_TEST_ISOLATED_DIALOG'] = '1'
            if open_target:
                cmd.append(str(target))
            with gui_test_host(cmd, root, desktop, env, root / (label + '.log')) as child:
                ui = DeleteEditor(child)
                main = main_window(ui, target.name if open_target else '')
                # A plugin's modal loop can dispatch registry events before the
                # remaining providers start and the host places its main window.
                def ready():
                    if not trace.exists():
                        return False
                    startup = trace.read_text(encoding='utf-8', errors='replace')
                    return (all(identity + ': started' in startup for identity in (*IDS, OLD))
                            and 'EVENT_UI_REGISTRY' in startup
                            and bool(ui.api.IsWindowVisible(main)) == (mode != 'hidden'))
                ui.wait(ready, 'plugins started and host window placed')
                if label == 'isolated':
                    assert child.actual_desktop == desktop and ui.api.IsWindowVisible(main)
                    [(pid, main_thread, worker, location)] = events(log, 'ISOLATED_DIALOG')
                    assert (int(pid), int(main_thread), location) == (child.pid, child.tid, desktop)
                    assert int(worker) != child.tid
                    outcomes += ['isolated-visible-main', 'isolated-plugin-worker-dialog']
                elif label in ('hidden', 'taskbar'):
                    ui.api.IsIconic.argtypes = [w.HWND]
                    assert bool(ui.api.IsWindowVisible(main)) == (label == 'taskbar')
                    assert bool(ui.api.IsIconic(main)) == (label == 'taskbar')
                    info = ThreadInfo(size=c.sizeof(ThreadInfo))
                    assert ui.api.GetGUIThreadInfo(child.tid, c.byref(info)) and not info.active and not info.focus
                    outcomes.append(label + '-without-focus')
                elif label == 'numbered':
                    for index, identity in enumerate(IDS):
                        assert [identity, str(in_place * 10 + index + 1)] in events(log, 'RESTORED')
                    ui.post(main, 0x111, 207)
                    request, actual = receipt(ui, log, 3)
                    assert actual != target and actual.parent == target.parent
                    verify_disk(actual, request)
                    outcomes.append('reopen-and-numbered')
                elif local:
                    ui.post(main, 0x111, 207)
                    in_place, actual = receipt(ui, log, 1)
                    assert actual == target
                    side = verify_disk(actual, in_place)
                    previous = target.read_bytes(), side.read_bytes()
                    backup, actual = receipt(ui, log, 5, after=in_place, timeout=95, saved_request=in_place)
                    assert actual.parent == root / 'backup'
                    verify_disk(actual, backup)
                    assert (target.read_bytes(), side.read_bytes()) == previous
                    outcomes += ['in-place', 'timer-backup']
                else:
                    ui.save_project(main, target)
                    request, actual = receipt(ui, log, 2)
                    assert actual == target
                    side = verify_disk(actual, request)
                    ui.post(main, 0x111, 207)
                    in_place, actual = receipt(ui, log, 1)
                    assert actual == target and in_place > request
                    verify_disk(target, in_place)
                    previous = target.read_bytes(), side.read_bytes()
                    marker.touch()
                    ui.post(main, 0x111, 207)
                    rejected, _ = receipt(ui, log, 1, count=1, result=-11, after=in_place, saved_request=in_place)
                    assert (target.read_bytes(), side.read_bytes()) == previous
                    marker.unlink()
                    ui.api.GetWindow.argtypes = [w.HWND, w.UINT]
                    ui.api.GetWindow.restype = w.HWND
                    dialog = ui.wait(lambda: next((h for h, cls, title in ui.windows()
                                     if cls == '#32770' and title == 'PMM' and ui.api.GetWindow(h, 4) == main),
                                     None), 'owned PMM save failure dialog')
                    # USER32 can change the lone OK button from IDOK to
                    # IDCANCEL when it finishes initializing an MB_OK box.
                    button = ui.wait(lambda: ui.api.IsWindowVisible(dialog) and
                                     (ui.api.GetDlgItem(dialog, 2) or ui.api.GetDlgItem(dialog, 1)),
                                     'save failure acknowledgement')
                    ui.post(button, 0xf5)
                    ui.wait(lambda: not ui.api.IsWindow(dialog), 'failed save dialog closed')
                    backup, actual = receipt(ui, log, 5, after=rejected, timeout=95, saved_request=in_place)
                    assert actual.parent == root / 'backup'
                    verify_disk(actual, backup)
                    assert (target.read_bytes(), side.read_bytes()) == previous
                    outcomes += ['save-as', 'in-place', 'second-provider-refusal', 'timer-backup']
                ui.post(main, 0x10)
                assert child.wait(60 if not local else 15) == 0
        report = dict(desktop=desktop, privateDesktop=not local, windowMode=mode, hostSha256=hashlib.sha256(exe.read_bytes()).hexdigest(),
                      participants=[*IDS, OLD], passed=outcomes)
        (root / 'verification.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        print(json.dumps(report, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('exe', 'plugin', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--data', type=Path)
    parser.add_argument('--local-window', choices=('hidden', 'taskbar'),
                        help='Window mode for the entire --background-project run (default: hidden).')
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--background-project', type=Path, help='Use hidden/minimized MMS on this desktop with an existing PMM; skip modal workflows.')
    modes.add_argument('--host-checks', action='store_true', help='Use the hidden sidebar_resize_tests executable to exercise additional production save entries without dialogs.')
    run(parser.parse_args())
