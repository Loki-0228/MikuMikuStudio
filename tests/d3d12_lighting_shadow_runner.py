"""Real DX9/DX12 captures: light response, occlusion and PMX shadow flags.

Usage: python tests/d3d12_lighting_shadow_runner.py <frame_benchmark.exe> <output>
Requires Pillow and NumPy. Captures run in hidden windows with DX12 validation.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image
from native_shadow_cycle import fixture


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('executable', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    executable, root = args.executable.resolve(), args.output.resolve()
    root.mkdir(parents=True, exist_ok=True)
    for name, receiver, caster in [('occlusion', 13, 13), ('no-cast', 13, 9), ('no-receive', 5, 13)]:
        fixture(root / (name + '.pmx'), receiver_flags=receiver, caster_flags=caster)
    env = os.environ.copy()
    env['MMS_ANTIALIAS_CONFIG'] = str(root / 'aa.ini')
    (root / 'aa.ini').write_text('[Antialias]\nAlgorithm=4\nEnabled=0\n')

    def capture(name, mode, level, native=True):
        stem = root / f'{name}-mode{mode}-light{level}-dx{12 if native else 9}'
        command = [str(executable), str(root / (name + '.pmx')),
                   '--native' if native else '--throughput', '--self-shadow', str(mode),
                   '--light-level', str(level), '--fine-shadow', '0', '--adaptive-shadow', '0',
                   '--warmup', '3', '--samples', '2', str(stem.with_suffix('.bmp'))]
        run = subprocess.run(command, cwd=root, env=env, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW, timeout=45)
        stem.with_suffix('.log').write_bytes(run.stdout)
        assert run.returncode == 0, f'{stem.name}: exit {run.returncode}'
        if native:
            assert b'PASS native GPU stable sort and D3D12 debug validation' in run.stdout, stem.name
        return np.asarray(Image.open(stem.with_suffix('.bmp')).convert('RGB'), dtype=np.int16)

    def receiver_level(image):
        # The large flat grey receiver has no specular term or texture. Locate
        # its modal colour without depending on the two renderers' HUD offsets.
        grey = image[..., 0]
        mask = (np.ptp(image, axis=2) == 0) & (grey > 60) & (grey < 190)
        counts = np.bincount(grey[mask], minlength=256)
        value = int(counts.argmax())
        assert counts[value] > 10000, 'receiver not found in capture'
        return value

    results = {}
    for mode in (1, 2):
        cast = capture('occlusion', mode, 154)
        no_cast = capture('no-cast', mode, 154)
        no_receive = capture('no-receive', mode, 154)
        darkened = np.all(no_cast - cast > 8, axis=2)
        assert np.count_nonzero(darkened) > 1000, 'missing self-shadow'
        assert np.max(np.abs(no_cast - no_receive)) <= 1, 'PMX cast/receive flags disagree'
        assert np.count_nonzero(np.any(cast - no_cast > 2, axis=2)) == 0, 'shadow unexpectedly brightens material'
        results[f'mode{mode}_shadow_pixels'] = int(np.count_nonzero(darkened))
        print(f'PASS mode {mode}: occlusion and PMX cast/receive flags', flush=True)
    for mode in (0, 1):
        levels = []
        for level in (154, 200, 255):
            native = receiver_level(capture('no-cast', mode, level))
            legacy = receiver_level(capture('no-cast', mode, level, native=False))
            assert abs(native - legacy) <= 1, f'light {level}, mode {mode}: DX12 {native}, DX9 {legacy}'
            levels.append(native)
            results[f'mode{mode}_light{level}'] = dict(dx12=native, dx9=legacy)
        assert levels[0] < levels[1] < levels[2], 'light response stopped above 154'
        print(f'PASS mode {mode}: DX9/DX12 light response {levels}', flush=True)
    (root / 'results.json').write_text(json.dumps(results, indent=2))


if __name__ == '__main__':
    main()
