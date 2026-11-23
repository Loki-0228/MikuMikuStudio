"""Check native display composition, HUD margins and independence from scene scale."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess

import numpy as np
from PIL import Image
from native_shadow_cycle import fixture


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('executable', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=True)
    executable = root / 'frame_benchmark.exe'
    shutil.copy2(args.executable, executable)
    (root / 'data').mkdir(exist_ok=True)
    (root / 'data/settings.json').write_text(json.dumps({'sections': {'viewport': {'corner': 'br'}}}))
    # Run the ground projection and HUD draws in the same frame.
    fixture(root / 'occlusion.pmx', caster_flags=15, edge_size=1.)
    env = os.environ.copy()
    env['MMS_ANTIALIAS_CONFIG'] = str(root / 'aa.ini')
    reference = None
    for aa, scale in [(2, 100), (4, 100), (5, 50), (6, 200)]:
        (root / 'aa.ini').write_text(f'[Antialias]\nAlgorithm={aa}\nEnabled=1\n')
        image = root / f'aa-{aa}-scale-{scale}.bmp'
        run = subprocess.run([str(executable), str(root / 'occlusion.pmx'), '--native',
                              '--self-shadow', '1', '--preview-scale', str(scale),
                              '--warmup', '8', '--samples', '2', str(image)], cwd=root, env=env,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             creationflags=subprocess.CREATE_NO_WINDOW, timeout=45)
        image.with_suffix('.log').write_bytes(run.stdout)
        assert run.returncode == 0, f'{image.name}: exit {run.returncode}'
        assert b'PASS native GPU stable sort and D3D12 debug validation' in run.stdout
        scene = np.asarray(Image.open(image).convert('RGB'), dtype=np.int16)
        display = np.asarray(Image.open(str(image) + '.hud.bmp').convert('RGB'), dtype=np.int16)
        if scale == 100:
            h, w = scene.shape[:2]
            top, left = (display.shape[0] - h) // 2, (display.shape[1] - w) // 2
            assert top >= 0 and left >= 0
            delta = np.max(abs(display[top:top+h, left:left+w] - scene), axis=2)
            # The blue caster is inside the scene and clear of the corner HUD.
            center = np.s_[h//4:3*h//4, w//4:3*w//4]
            model = scene[center]
            caster = model[:, :, 2] - model[:, :, 0] > 30
            assert caster.sum() > 100, 'blue caster is missing from the rendered scene'
            assert np.all(delta[center][caster] <= 2), 'display composition lost the blue caster'
            assert (delta > 2).mean() < .10, 'HUD batch overwrote unrelated scene pixels'
        # The isolated default layout puts the operation block in the lower
        # right corner, including pixels outside the model's scene rectangle.
        block = display[-180:, -180:]
        colored = (np.ptp(block, axis=2) > 80) & (block.max(axis=2) > 160)
        assert colored.sum() > 150, 'operation buttons are hidden'
        assert colored[:, -40:].sum() > 50, 'HUD clipped to the scene instead of the presentation frame'
        if reference is None:
            reference = block[:, -40:].copy()
        else:
            # The margin has a constant black background. Interior transparent
            # pixels legitimately change as the scaled grid underneath changes.
            assert np.array_equal(reference, block[:, -40:]), 'HUD moved or was filtered with the scene'
        print(f'PASS AA={aa} scale={scale}: visible HUD, margin coverage, fixed display coordinates', flush=True)


if __name__ == '__main__':
    main()
