"""Exercise real UTF-16 startup arguments through an unregistered SDK DLL."""
import argparse
from pathlib import Path
import shutil
import tempfile
import time

from run_facade_native_flags_probe import desktop_receipt, owned_windows, send, u
from run_original_legacy_plugins import environment, files
from private_ui_desktop import gui_test_host, private_desktop


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--build', type=Path, required=True)
    args = parser.parse_args()
    release = args.build.resolve() / 'Release'
    args.facade = release / 'MMDFacade.dll'
    root = Path(tempfile.mkdtemp(prefix='startup-files-'))
    launch = root / '路径 with spaces'
    launch.mkdir()
    host = release / 'MikuMikuStudio.exe'
    files(args, root, [], host)
    package = root / 'PLUGINS/LEGACY/observer'
    package.mkdir(parents=True)
    shutil.copy2(release / 'legacy_scene_dispatch_fixture.dll', package / 'observer.dll')
    shutil.copy2(release / 'native_auto_dependency.dll', package)
    first, second, last = '动画 α.raw', root / '🧊 two.dat', '--file.flag'
    paths = [launch / first, second, launch / first, launch / last]
    env = dict(environment(root), MMS_TEST_ORDINARY_GETTER='1',
               MMS_TEST_STARTUP_FILES='|'.join(map(str, paths)))
    with private_desktop() as desktop:
        command = [str(root / host.name), '--test-ui=isolated', '--test-desktop=' + desktop,
                   first, '--dx9', str(second), '', '--bullet275', first, '--', last]
        with gui_test_host(command, launch, desktop, env, root / 'process.log') as process:
            deadline = time.monotonic() + 25
            while time.monotonic() < deadline and process.poll() is None:
                main_window = next((h for h, cls, _ in owned_windows(process.pid)
                                    if cls == 'Polygon Movie Maker' and u.IsWindowVisible(h)), None)
                if main_window and send(main_window, 0x851e) == 0x750:
                    desktop_receipt(main_window, process.pid, desktop)
                    if not u.PostMessageW(main_window, 0x10, 0, 0) or process.wait(15) != 0:
                        raise RuntimeError('Startup observer did not shut down cleanly')
                    print('PASS one ordered Unicode file list, launch directory, repeated paths and option terminator')
                    return
                time.sleep(.08)
    raise RuntimeError(f'Startup file list mismatch, see {root}')


if __name__ == '__main__':
    main()
