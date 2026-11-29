"""Compare the stock DX9 and DX12 viewports with a two-dimensional PMX toon texture."""
import argparse
import ctypes
import json
from pathlib import Path
import shutil
import sys
import tempfile

import numpy as np
from PIL import Image

from run_camera_motion_write_probe import isolated_env
from run_signed_dependency_probe import DependencyEditor

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_shadow_cycle import fixture
from private_ui_desktop import gui_test_host, private_desktop


def capture(install, case, model, plugin, dx9):
    case.mkdir()
    executable = Path(shutil.copy2(install / 'MikuMikuStudio.exe', case))
    shutil.copy2(install / 'MMDFacade.dll', case)
    if dx9:
        legacy = case / 'PLUGINS/LEGACY/mme'
        legacy.mkdir(parents=True)
        shutil.copy2(plugin, legacy / 'MMEffect.dll')
        (legacy / 'manifest.json').write_text(json.dumps(dict(
            schemaVersion=1, id='org.mikumikustudio.legacy.mme', name='MMEffect',
            version='0.37.0', kind='legacy_mme', architecture='x64', minWindows='6.1.0',
            reloadPolicy='restart', entry='MMEffect.dll')))
    else:
        # Native still readback requires a registered DX12 export or postprocess pass.
        (case / 'PLUGINS').mkdir()
        shutil.copy2(plugin, case / 'PLUGINS' / plugin.name)
    data = case / 'data'
    data.mkdir()
    (data / 'settings.json').write_text(json.dumps({'schemaVersion': 1, 'sections': {
        'viewportBackend': {'preferDx9': dx9}, 'antialias': {'enabled': False, 'algorithm': 0}}}))
    trace = case / 'host.log'
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace), MMS_TEST_DISABLE_IME='1',
               MMS_CACHE_MANAGER_DIR=str(case / 'cache'), MMS_TEST_CLASSIC_DX9_EXPORT='1' if dx9 else '0')
    with private_desktop() as desktop:
        args = [str(executable), '--test-ui=isolated', '--test-desktop=' + desktop]
        if dx9:
            args.append('--dx9')
        with gui_test_host(args, case, desktop, env, case / 'process.log') as process:
            editor = DependencyEditor(process)
            main = editor.wait(lambda: next((h for h, cls, _ in editor.windows() if cls == 'Polygon Movie Maker'
                                             and editor.api.GetDlgItem(h, 436)), None), 'editor controls')
            marker = 'native classic DX9 export device hr=00000000' if dx9 else 'DX12 viewport presented first frame'
            editor.wait(lambda: trace.exists() and marker in trace.read_text('utf8', errors='replace'), 'viewport device')
            editor.load_model(main, model, 1)
            editor.choose(main, 436, 0)
            for command in (215, 221):
                if editor.api.GetMenuState(editor.api.GetMenu(main), command, 0) & 8:
                    editor.send(main, 0x111, command)
            off = editor.api.GetDlgItem(main, 562)
            editor.send(main, 0x111, 562, off)
            assert editor.send(off, 0xf0) == 1, 'self-shadow was not disabled'
            path = case / 'frame.bmp'
            editor.post(main, 0x111, 276)
            edit, button = editor.wait(editor.file_dialog, 'still export')
            value = ctypes.create_unicode_buffer(str(path))
            assert editor.send(edit, 0xc, 0, ctypes.addressof(value))
            editor.post(button, 0xf5)
            editor.wait(lambda: path.is_file() and path.stat().st_size > 54 and
                        all(cls != 'RecWindow' for _, cls, _ in editor.windows()), 'completed still')
            if not dx9:
                editor.wait(lambda: 'DX12 still image saved' in trace.read_text('utf8', errors='replace'),
                            'native DX12 export')
            with Image.open(path) as frame:
                return np.asarray(frame.convert('RGB'), dtype=np.int16)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('install', type=Path, help='Directory containing MikuMikuStudio.exe and MMDFacade.dll')
    parser.add_argument('output', type=Path)
    parser.add_argument('--classic-mme', type=Path, required=True, help='Original x64 MMEffect.dll')
    parser.add_argument('--dx12-plugin', type=Path, required=True, help='Native still export provider, e.g. DXFX12.dll')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix='stock-toon-', dir=args.output.resolve()))
    print(root, flush=True)
    y, x = np.indices((64, 64))
    ramp = np.stack((4 * x, 4 * y, np.full_like(x, 96)), axis=2).astype('uint8')
    Image.fromarray(ramp).save(root / 'gradient.bmp')
    normals = np.array([(-1, -.2, -.1), (.3, 1, .2), (.8, -.3, .4), (-.3, 1, -.5)])
    normals /= np.linalg.norm(normals, axis=1, keepdims=True)
    model = root / 'toon.pmx'
    fixture(model, receiver_normals=normals, toon_texture='gradient.bmp')
    reference = capture(args.install, root / 'dx9', model, args.classic_mme, dx9=True)
    candidate = capture(args.install, root / 'dx12', model, args.dx12_plugin, dx9=False)
    # Independent horizontal red and vertical green gradients must both cover the receiver.
    colors = reference.reshape(-1, 3)
    ramp_colors = colors[colors[:, 2] == 44]
    assert len(ramp_colors) > 10000 and np.all(np.ptp(ramp_colors[:, :2], axis=0) > 40), 'missing gradient'
    maximum = int(np.abs(reference - candidate).max())
    (root / 'result.json').write_text(json.dumps({'gradientPixels': len(ramp_colors), 'maxRgbError': maximum}))
    assert maximum <= 1, f'fixed-function toon coordinates differ by up to {maximum}'


if __name__ == '__main__':
    main()
