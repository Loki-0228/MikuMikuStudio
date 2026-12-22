"""Real DX9/DX12 captures: light response, occlusion and PMX shadow flags.

Usage: python tests/d3d12_lighting_shadow_runner.py <frame_benchmark.exe> <output>
Requires Pillow and NumPy. Captures run in hidden windows with DX12 validation.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import numpy as np
from PIL import Image
from native_shadow_cycle import fixture


def check_shadow_edge(off, on, label):
    # At light level 154 the untextured receiver has two large grey plateaus.
    # The blue caster, background and HUD are outside this range.
    grey = off[..., 0]
    receiver = (np.ptp(off, axis=2) == 0) & (grey > 60) & (grey < 150)
    counts = np.bincount(grey[receiver], minlength=256)
    lit = int(counts.argmax())
    assert counts[lit] > 10000, f'{label}: missing lit receiver'
    dark = int(counts[:lit - 16].argmax())
    assert counts[dark] > 1000, f'{label}: missing shadow interior'
    for level in (dark, lit):
        plateau = receiver & (grey == level)
        retained = np.all(np.abs(on[plateau] - level) <= 1, axis=1).mean()
        assert retained > .9, f'{label}: only {retained:.1%} of level {level} retained'

    # A hard toon lookup after PCF can change hundreds of pixels while
    # quantizing the edge back to two tones. Count intermediate shades only
    # where the two plateaus meet within a few pixels in the filtered frame.
    value = on[..., 0]
    middle = receiver & (np.ptp(on, axis=2) == 0) & (value > dark + 3) & (value < lit - 3)
    y, x = np.nonzero(middle)
    nearby = np.lib.stride_tricks.sliding_window_view(np.pad(value, 3, mode='edge'), (7, 7))[y, x]
    edge = (np.abs(nearby - dark).min(axis=(1, 2)) <= 1) & (np.abs(nearby - lit).min(axis=(1, 2)) <= 1)
    shades = value[y[edge], x[edge]]
    assert shades.size >= 80 and np.unique(shades).size >= 8, (
        f'{label}: only {shades.size} transition pixels in {np.unique(shades).size} shades')

    # Integrate coverage across the left edge of the square. Its middle
    # rows are straight and clear of the caster, even when the grid changes.
    y, x = np.nonzero(receiver & (grey == dark))
    top, bottom = np.quantile(y, [.2, .8]).astype(int)
    columns = slice(x.min() - 6, (x.min() + x.max()) // 2)

    def ripple(image):
        strip = image[top:bottom, columns, 0]
        coverage = np.clip((lit - strip) / (lit - dark), 0, 1).sum(axis=1)
        return np.std(np.diff(coverage))

    before, after = ripple(off), ripple(on)
    assert after <= max(.15, before), f'{label}: edge ripple increased {before:.3f} -> {after:.3f}'
    print(f'PASS {label}: {shades.size} transition pixels, edge ripple {before:.3f} -> {after:.3f}', flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('executable', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--controls-only', action='store_true')
    args = parser.parse_args()
    executable, root = args.executable.resolve(), args.output.resolve()
    root.mkdir(parents=True, exist_ok=True)
    # The host reads and writes preferences beside the EXE.
    install = Path(tempfile.mkdtemp(prefix='host-', dir=root))
    executable = Path(shutil.copy2(executable, install))
    settings = install / 'data' / 'settings.json'
    settings.parent.mkdir()
    for name, receiver, caster in [('occlusion', 13, 13), ('no-cast', 13, 9), ('no-receive', 5, 13)]:
        fixture(root / (name + '.pmx'), receiver_flags=receiver, caster_flags=caster)
    env = os.environ.copy()
    env['MMS_ANTIALIAS_CONFIG'] = str(root / 'aa.ini')
    (root / 'aa.ini').write_text('[Antialias]\nAlgorithm=4\nEnabled=0\n')

    def capture(name, mode, level, native=True, *, tag='', adaptive=0, fine=0, slider=8875, enhanced=None):
        stem = root / f'{name}-mode{mode}-light{level}-dx{12 if native else 9}{tag}'
        if enhanced is not None:
            document = json.loads(settings.read_text(encoding='utf-8'))
            document['sections']['shadow']['filterEnhanced'] = enhanced
            settings.write_text(json.dumps(document), encoding='utf-8')
        command = [str(executable), str(root / (name + '.pmx')),
                   '--native' if native else '--throughput', '--self-shadow', str(mode),
                   '--light-level', str(level), '--fine-shadow', str(fine), '--adaptive-shadow', str(adaptive),
                   '--shadow-range', str(slider), '--json', str(stem.with_suffix('.json')),
                   '--warmup', '3', '--samples', '2', str(stem.with_suffix('.bmp'))]
        run = subprocess.run(command, cwd=root, env=env, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW, timeout=45)
        stem.with_suffix('.log').write_bytes(run.stdout)
        assert run.returncode == 0, f'{stem.name}: exit {run.returncode}'
        if native:
            assert b'PASS native GPU stable sort and D3D12 debug validation' in run.stdout, stem.name
        image = np.asarray(Image.open(stem.with_suffix('.bmp')).convert('RGB'), dtype=np.int16)
        if not tag:
            return image
        state = json.loads(stem.with_suffix('.json').read_text(encoding='utf-8'))['self_shadow']
        assert state['filter_enhanced'] is (enhanced is not False), stem.name
        assert state['adaptive_resolution'] == bool(adaptive) and state['shadow_slider'] == slider, stem.name
        assert state['mode'] == mode, stem.name
        return image, state

    def controls(tag, mode=1, **options):
        return capture('occlusion', mode, 154, tag='-' + tag, **options)

    def grid(state):
        return state['resolution'], state['light_projection']

    fresh, initial = controls('fresh')
    density = {}
    for adaptive, fine in ((0, 0), (0, 1), (1, 0), (1, 1)):
        label = f'adaptive{adaptive}-fine{fine}'
        off, raw = controls(label + '-off', adaptive=adaptive, fine=fine, enhanced=False)
        on, filtered = controls(label + '-on', adaptive=adaptive, fine=fine, enhanced=True)
        assert grid(raw) == grid(filtered), 'filter changed sampling density or projection'
        assert np.any(np.abs(off - on) > 2), f'{label}: filter switch had no effect'
        check_shadow_edge(off, on, label)
        density[adaptive, fine] = raw['texels_per_world_unit']
        if not adaptive and not fine:
            assert np.array_equal(fresh, on) and grid(initial) == grid(filtered), 'unexpected fresh default'
    assert np.isclose(density[0, 1], 2 * density[0, 0]), density
    assert np.isclose(density[1, 1], 2 * density[1, 0]), f'fine shadow lost its effect in adaptive mode: {density}'
    for fine in (0, 1):
        assert density[1, fine] >= density[0, fine], f'adaptive precision reduced density: {density}'
    for adaptive in (0, 1):
        _, coarse = controls(f'coarse-{adaptive}', adaptive=adaptive, slider=9750, enhanced=False)
        _, precise = controls(f'precise-{adaptive}', adaptive=adaptive, slider=7500, enhanced=False)
        assert coarse['texels_per_world_unit'] < precise['texels_per_world_unit'], 'slider direction reversed'
        if not adaptive:
            baseline = coarse
        else:
            assert coarse['texels_per_world_unit'] > baseline['texels_per_world_unit'], 'missing dynamic boost'
    disabled, no_map = controls('mode-off', mode=0, enhanced=False)
    disabled_on, no_map_on = controls('mode-on', mode=0, enhanced=True)
    assert no_map['resolution'] == no_map_on['resolution'] == 0 and np.array_equal(disabled, disabled_on)
    print('PASS DX12 default, filter isolation, slider, fine shadow, adaptive density and mode off', flush=True)
    if args.controls_only:
        return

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
