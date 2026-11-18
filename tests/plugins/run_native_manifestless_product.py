"""Run isolated hidden MMS copies with only the path tracing DLL, without JSON."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
from host_smoke import windows, send, u


def menu_labels(menu):
    labels = []
    for index in range(u.GetMenuItemCount(menu)):
        label = c.create_unicode_buffer(512)
        u.GetMenuStringW(menu, index, label, len(label), 0x400)
        labels.append(label.value)
        child = u.GetSubMenu(menu, index)
        if child:
            labels.extend(menu_labels(child))
    return labels


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--plugin', type=Path, required=True)
    args = parser.parse_args()
    build, plugin = args.build.resolve(), args.plugin.resolve()
    root = Path(tempfile.mkdtemp(prefix='native-manifestless-product-', dir=build.parent))
    u.GetMenuStringW.argtypes = [w.HMENU, w.UINT, w.LPWSTR, c.c_int, w.UINT]
    cases = []
    for exe_name, dll_name in [('MikuMikuStudio.exe', plugin.name), ('中文工作室.exe', '任意插件名.dll')]:
        directory = root / str(len(cases))
        package = directory / 'PLUGINS' / 'path-tracing'
        package.mkdir(parents=True)
        for name in ['MMDFacade.dll', 'MMHack.dll']:
            shutil.copy2(build / 'Release' / name, directory / name)
        exe = directory / exe_name
        shutil.copy2(build / 'Release/MikuMikuStudio.exe', exe)
        shutil.copy2(plugin, package / dll_name)
        env = os.environ.copy()
        for key in ['LOCALAPPDATA', 'APPDATA']:
            env[key] = str(directory / key)
            Path(env[key]).mkdir()
        env['MIKUMIKUSTUDIO_TRACE_FILE'] = str(directory / 'runtime.log')
        startup = subprocess.STARTUPINFO()
        startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = 0
        process = subprocess.Popen([str(exe), '--dx12'], cwd=directory, env=env, startupinfo=startup)
        case = dict(exe=exe_name, dll=dll_name, passed=False, terminated=False)
        try:
            deadline = time.monotonic() + 60
            while time.monotonic() < deadline and process.poll() is None:
                main_window = next((h for h, cls in windows(process.pid) if cls == 'Polygon Movie Maker'), None)
                trace_path = directory / 'runtime.log'
                trace = trace_path.read_text(encoding='utf-8', errors='replace') if trace_path.exists() else ''
                if main_window and 'org.mmd-next.path-tracing: started' in trace:
                    break
                time.sleep(0.1)
            else:
                raise RuntimeError('native plugin startup timeout or early process exit')
            send(main_window, 0)
            labels = menu_labels(u.GetMenu(main_window))
            if not any('路径追踪预览' in label for label in labels):
                raise RuntimeError('plugin command missing: ' + repr(labels))
            case['menuPresent'] = True
            case['externalManifests'] = [str(p.relative_to(directory)) for p in package.rglob('*.json')]
            if case['externalManifests']:
                raise RuntimeError('unexpected external manifest')
            send(main_window, 0x10)
            case['exitCode'] = process.wait(timeout=20)
            case['passed'] = case['exitCode'] == 0
        except Exception as error:
            case['error'] = str(error)
        finally:
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=10)
                case['terminated'] = True
        cases.append(case)
        print(json.dumps(case, ensure_ascii=True), flush=True)
        if not case['passed']:
            break
    report = dict(passed=len(cases) == 2 and all(case['passed'] for case in cases), cases=cases,
                  pluginSha256=hashlib.sha256(plugin.read_bytes()).hexdigest(),
                  hostSha256=hashlib.sha256((build / 'Release/MikuMikuStudio.exe').read_bytes()).hexdigest(),
                  scope='Discovery, native lifecycle, real menu registration and clean exit; no DXR rendering assertion')
    (root / 'summary.json').write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding='utf-8')
    print(root / 'summary.json')
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
