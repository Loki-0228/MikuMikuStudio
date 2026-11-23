"""Verify the public signed scene ABI in an isolated production MMS installation."""

import argparse
import ctypes as c
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

from run_camera_motion_write_probe import Editor, digest, isolated_env


class SignedSceneEditor(Editor):
    def probe(self):
        current = None
        while current := self.api.FindWindowExW(c.c_void_p(-3), current, 'MMSSignedSceneProbe', None):
            if self.owns(current):
                return current

    def verify(self, probe, stage, allow_pending=False):
        status = self.send(probe, 0x8066, stage)
        if allow_pending and status == -8:
            return False
        if status:
            raise RuntimeError(f'signed scene stage {stage}: status {status}')
        return True

    def select_mode(self, main, row):
        combo = self.api.GetDlgItem(main, 436)
        if not combo or self.send(combo, 0x146) != 2 or self.send(combo, 0x14e, row) != row:
            raise RuntimeError('model selector did not expose the camera and the signed rig')
        self.send(main, 0x111, (1 << 16) | 436, combo)

    def register_visibility(self, main, frame, visible):
        timeline = self.api.GetDlgItem(main, 0x1a1)
        checkbox = self.api.GetDlgItem(main, 439)
        register = self.api.GetDlgItem(main, 438)
        if not timeline or not checkbox or not register:
            raise RuntimeError('timeline or display registration control missing')
        value = c.create_unicode_buffer(str(frame))
        self.send(timeline, 0xc, 0, c.addressof(value))
        self.send(timeline, 0x100, 13)
        self.send(checkbox, 0xf1, visible)  # BM_SETCHECK
        self.send(main, 0x111, 439, checkbox)
        self.send(main, 0x111, 438, register)

    def save_as(self, main, project):
        self.post(main, 0x111, 208)
        edit, button = self.wait(self.file_dialog, 'File Save As dialog')
        name = c.create_unicode_buffer(str(project))
        if not self.send(edit, 0xc, 0, c.addressof(name)):
            raise RuntimeError('Save As did not accept a project path')
        self.post(button, 0xf5)
        self.wait(lambda: project.is_file() and project.stat().st_size, 'ordinary PMM save')


def write_rig(path):
    """Write a two-root, one-triangle PMX 2.0 with three independent morphs."""
    data = bytearray(b'PMX ')

    def put(layout, *values):
        data.extend(struct.pack('<' + layout, *values))

    def put_names(native, english=None):
        for name in (native, native if english is None else english):
            encoded = name.encode('utf-16le')
            put('I', len(encoded))
            data.extend(encoded)

    put('f9B', 2.0, 8, 0, 0, 1, 1, 1, 1, 1, 1)
    put_names('SignedSceneRig')
    put_names('')
    put('i', 3)
    for position, uv in (((0, 0, 0), (0, 0)), ((1, 0, 0), (1, 0)), ((0, 1, 0), (0, 1))):
        put('8fBBf', *position, 0, 0, 1, *uv, 0, 0, 1.0)  # BDEF1, bone 0.
    put('i3B', 3, 0, 1, 2)
    put('ii', 0, 1)  # No textures, one material.
    put_names('Surface')
    put('11fB5fbbBBB', .2, .3, .4, 1, 0, 0, 0, 1, .1, .1, .1,
        1, 0, 0, 0, 1, 1, -1, -1, 0, 1, 0)
    encoded_memo = b''
    put('I', len(encoded_memo))
    data.extend(encoded_memo)
    put('ii', 3, 2)  # Three material indices, two bones.
    for i, name in enumerate(('Root', 'CameraParent')):
        put_names(name)
        put('3fbiH3f', i, 0, 0, -1, 0, 0x1e, 0, 1, 0)  # Rotatable movable visible enabled.
    put('i', 3)
    put_names('VertexOffset')
    put('BBiB3f', 1, 1, 1, 0, 4, 0, 0)
    put_names('SurfaceOffset')
    put('BBibB28f', 4, 8, 1, 0, 1, .4, .2, 0, -.4, *([0] * 24))
    put_names('BoneOffset')
    put('BBib7f', 4, 2, 1, 0, 0, 4, 0, 0, 0, 0, 1)
    put('i', 1)
    put_names('Bones')
    put('Bi4Bii', 0, 2, 0, 0, 0, 1, 0, 0)  # Non-special frame, both bone IDs, no rigid bodies or joints.
    path.write_bytes(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing the production host and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', required=True, type=Path, help='Built signed_scene_host_probe.dll')
    parser.add_argument('--out', required=True, type=Path, help='Writable directory for isolated runs and evidence')
    args = parser.parse_args()

    host = (args.host or args.install / 'MikuMikuStudio.exe').resolve()
    support = (args.support_dir or args.install or host.parent).resolve()
    for path in [host, support / 'MMDFacade.dll', support / 'MMHack.dll', args.probe]:
        if not path.is_file():
            parser.error(f'required file does not exist: {path}')

    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='signed-scene-', dir=args.out.resolve()))
    print(case, flush=True)
    exe = Path(shutil.copy2(host, case / 'MikuMikuStudio.exe'))
    for name in ('MMDFacade.dll', 'MMHack.dll'):
        shutil.copy2(support / name, case / name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/SignedSceneProbe'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package / 'signed_scene_host_probe.dll'))
    rig = case / 'signed-rig.pmx'
    write_rig(rig)
    project = case / 'signed-scene.pmm'
    trace = case / 'host.log'
    argv = [str(exe), '--dx9', str(rig)]
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    report = {'passed': False, 'argv': argv, 'hostSha256': digest(exe), 'probeSha256': digest(plugin),
              'rigSha256': digest(rig)}
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = SignedSceneEditor(proc)

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    try:
        main_window = editor.wait(lambda: next((hwnd for hwnd, kind, _ in editor.windows()
                                  if kind == 'Polygon Movie Maker'), None), 'ordinary startup')
        editor.api.SetWindowPos(main_window, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless signed scene probe')
        editor.wait(lambda: (combo := editor.api.GetDlgItem(main_window, 436)) and editor.send(combo, 0x146) == 2,
                    'ordinary startup PMX load')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        editor.select_mode(main_window, 1)
        editor.verify(probe, 1)
        editor.verify(probe, 2)
        editor.register_visibility(main_window, -8, 0)
        editor.register_visibility(main_window, -4, 1)
        editor.select_mode(main_window, 0)
        editor.verify(probe, 3)
        editor.verify(probe, 4)
        editor.save_as(main_window, project)
        reopened = case / 'reopened.pmm'
        shutil.copy2(project, reopened)
        report['savedSha256'] = digest(reopened)
        editor.open(main_window, reopened)
        editor.wait(lambda: editor.verify(probe, 5, allow_pending=True), 'ordinary reopen signed scene')
        editor.post(main_window, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        markers = [
            'signed scene seeded translating rotating scaled negative bone keys via 1.10',
            'signed scene seeded negative bone vertex and material morph keys via 1.12',
            'signed scene seeded a negative camera parent using real BIND identities via 1.14',
            'signed scene 1.20 evaluated all four source kinds and matched fractional bone, vertex and material morphs',
            'signed scene 1.20 resolved UI-registered visibility and its exact negative step boundary',
            'signed scene 1.20 preserved inherited negative rejection and enforced signed handles thread and budgets',
            'signed scene 1.20 resolved a bound negative camera on UI and worker using same-time frozen deformation',
            'signed scene 1.20 verified ordinary PMM reopen and replayed the original source after scene replacement',
            'signed scene retained camera frame and source released on normal stop',
        ]
        trace_text = log()
        if report['exitCode'] or not all(marker in trace_text for marker in markers):
            raise RuntimeError('missing successful ordinary shutdown or required signed scene checks')
        if digest(rig) != report['rigSha256']:
            raise RuntimeError('source PMX rig changed')
        report['checks'] = markers
        report['passed'] = True
    except Exception as error:
        report['error'] = repr(error)
        report['windows'] = editor.windows()
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=10)
        (case / 'verification.json').write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
        print(json.dumps(report, ensure_ascii=False), flush=True)
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
