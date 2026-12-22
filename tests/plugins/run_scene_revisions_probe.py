"""Measure bind capture and revision-probe cost on a copied multi-model PMM."""
import argparse
import ctypes as c
import json
from pathlib import Path
import re
import shutil
import statistics

from run_camera_motion_write_probe import digest, isolated_env
from run_model_import_probe import ModelImportEditor, gui_test_host, private_desktop


def pin_host(process, mask):
    """Constrain only the private test process, and verify the effective mask."""
    if not 0 < mask < 1 << (8 * c.sizeof(c.c_size_t)):
        raise ValueError('invalid CPU affinity mask')
    kernel = c.WinDLL('kernel32', use_last_error=True)
    kernel.SetProcessAffinityMask.argtypes = c.c_void_p, c.c_size_t
    kernel.GetProcessAffinityMask.argtypes = c.c_void_p, c.POINTER(c.c_size_t), c.POINTER(c.c_size_t)
    effective, system = c.c_size_t(), c.c_size_t()
    if not kernel.SetProcessAffinityMask(process.handle, mask) or not kernel.GetProcessAffinityMask(
            process.handle, c.byref(effective), c.byref(system)):
        raise c.WinError(c.get_last_error())
    if effective.value != mask:
        raise RuntimeError('unexpected CPU affinity mask')
    return hex(effective.value)


def run(args):
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    install = args.install.resolve()
    for name in ('MikuMikuStudio.exe', 'MMDFacade.dll'):
        shutil.copy2(install / name, root / name)
    package = root / 'PLUGINS/ModelImportProbe'
    package.mkdir(parents=True)
    probe = Path(shutil.copy2(args.probe, package / 'ModelImportProbe.dll'))
    (root / 'data').mkdir()
    user = root / 'UserFile'
    user.mkdir()
    for name in ('Model', 'Accessory', 'Wave', 'BackGround'):
        source = args.project.parent / name
        if source.is_dir():
            shutil.copytree(source, user / name, ignore=shutil.ignore_patterns('.local', 'cache'))
    project = Path(shutil.copy2(args.project, user))
    trace = root / 'host.log'
    env = dict(isolated_env(root), MMS_TEST_DISABLE_IME='1', MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    exe = root / 'MikuMikuStudio.exe'
    report = dict(host=digest(exe), probe=digest(probe), project=digest(project), renderer=args.renderer,
                  passed=False, scope='UI-thread bind cache validation for all models at a fixed playhead')
    try:
        with private_desktop() as desktop:
            argv = [str(exe), '--test-ui=isolated', '--test-desktop=' + desktop,
                    '--' + args.renderer, str(project)]
            with gui_test_host(argv, root, desktop, env, root / 'process.log') as process:
                editor = ModelImportEditor(process)
                main = editor.wait(lambda: next((h for h, cls, title in editor.windows()
                                   if cls == 'Polygon Movie Maker' and project.name in title), None),
                                   'multi-model PMM startup', timeout=90)
                handle = editor.wait(editor.probe, 'native revision probe')
                if args.renderer == 'dx12':
                    editor.wait(lambda: 'DX12 viewport presented first frame' in trace.read_text(encoding='utf8'),
                                'native presentation', timeout=60)
                if args.cpu_mask is not None:
                    report['cpuMask'] = pin_host(process, args.cpu_mask)
                # Zero preserves the original full-scene-only measurement.
                status = editor.send(handle, 0x8069, 26, args.slot + 1 if args.slot is not None else 0)
                if status:
                    raise RuntimeError(f'bind probe returned {status}')
                editor.post(main, 0x10)
                report['exitCode'] = process.wait(timeout=60)
        log = trace.read_text(encoding='utf8')
        rows = re.findall(r'BIND_PROBE models=(\d+) repeats=(\d+) capture_us=([\d.]+) probe_us=([\d.]+)', log)
        if len(rows) != 5 or len(set(r[:2] for r in rows)) != 1:
            raise RuntimeError('incomplete timing samples')
        report.update(models=int(rows[0][0]), repetitions=int(rows[0][1]),
                      captureUs=[float(r[2]) for r in rows], probeUs=[float(r[3]) for r in rows])
        if args.slot is not None:
            filtered = re.findall(r'BIND_FILTER slot=(\d+) order_repeats=(\d+) filtered_us=([\d.]+) order_us=([\d.]+)', log)
            if (len(filtered) != len(rows) or len(set(r[:2] for r in filtered)) != 1 or
                    int(filtered[0][0]) != args.slot or int(filtered[0][1]) < 1):
                raise RuntimeError('inconsistent single-model timing samples')
            report.update(slot=args.slot, orderRepetitions=int(filtered[0][1]),
                          filteredUs=[float(r[2]) for r in filtered], drawOrderUs=[float(r[3]) for r in filtered])
            report.update(medianFilteredUs=statistics.median(report['filteredUs']),
                          medianDrawOrderUs=statistics.median(report['drawOrderUs']))
        report.update(medianCaptureUs=statistics.median(report['captureUs']),
                      medianProbeUs=statistics.median(report['probeUs']),
                      passed=report['exitCode'] == 0 and report['models'] >= 2)
    except Exception as error:
        report.update(error=repr(error))
    finally:
        (root / 'verification.json').write_text(json.dumps(report, indent=2), encoding='utf8')
        print(json.dumps(report))
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('install', 'probe', 'output', 'project'):
        parser.add_argument('--' + key, required=True, type=Path)
    parser.add_argument('--renderer', choices=('dx9', 'dx12'), default='dx12')
    parser.add_argument('--slot', type=int, choices=range(255), metavar='0..254',
                        help='Also measure six bind channels and DRAW_ORDER alone for this indexed model slot')
    parser.add_argument('--cpu-mask', type=lambda value: int(value, 0),
                        help='Optional affinity mask for the isolated host during measurement, e.g. 0xff0')
    raise SystemExit(run(parser.parse_args()))
