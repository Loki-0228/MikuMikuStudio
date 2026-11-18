"""Exercise the external memory contract in a disposable MMS installation."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import importlib.util
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import psutil
import time
from types import SimpleNamespace

sys.stdout.reconfigure(encoding="utf-8")
sys.stderr.reconfigure(encoding="utf-8")

parser = argparse.ArgumentParser()
parser.add_argument("--fixture", type=Path, required=True)
parser.add_argument("--exe", type=Path, required=True)
parser.add_argument("--project", type=Path, required=True)
parser.add_argument("--ainakawari-app", type=Path)
parser.add_argument("--write-roundtrip", action="store_true")
parser.add_argument("--check-geometry", action="store_true")
parser.add_argument("--check-accessories", action="store_true")
parser.add_argument("--check-ordinary-getter", action="store_true")
args = parser.parse_args()
root = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("mms_memory", root / "tools/ainakawari_patch/mms_memory.py")
memory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(memory)
u = c.WinDLL("user32")
u.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
u.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
u.SetWindowPos.argtypes = [w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT]
u.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
u.GetDlgItem.argtypes = [w.HWND, c.c_int]
u.GetDlgItem.restype = w.HWND
u.SendMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
u.SendMessageW.restype = c.c_ssize_t
u.SendMessageTimeoutW.argtypes = [w.HWND,w.UINT,w.WPARAM,w.LPARAM,w.UINT,w.UINT,c.POINTER(c.c_size_t)]
u.SendMessageTimeoutW.restype = c.c_ssize_t
callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
fixture = args.fixture.resolve()
shutil.copy2(args.exe, fixture / "MikuMikuStudio.exe")
env = os.environ.copy()
env.update(LOCALAPPDATA=str(fixture / "Local"), APPDATA=str(fixture / "Roaming"),
           MIKUMIKUSTUDIO_TRACE_FILE=str(fixture / "memory-snapshot-trace.log"),
           AINAKAWARI_INSTANCE=f"mms_memory_test_{os.getpid()}")
process = subprocess.Popen([str(fixture / "MikuMikuStudio.exe"), str(args.project)], cwd=fixture, env=env)
snapshot = None
children = {}
def check_ordinary_getter(hwnd, command, count):
    reply = c.c_size_t()
    ok = u.SendMessageTimeoutW(hwnd, 0x8511, command, 0, 2, 15000, c.byref(reply))
    print({"ordinary_getter": command, "delivered": bool(ok), "reply": hex(reply.value), "expected_models": count}, flush=True)
    assert ok and reply.value == 0x720 + count, 'reference getter did not expose the expected ordinary scene'

try:
    def find_main():
        found = []
        @callback
        def visit(hwnd, _):
            pid = w.DWORD()
            u.GetWindowThreadProcessId(hwnd, c.byref(pid))
            name = c.create_unicode_buffer(128)
            u.GetClassNameW(hwnd, name, len(name))
            if pid.value == process.pid and name.value == "Polygon Movie Maker":
                found.append(hwnd)
            return True
        u.EnumWindows(visit, 0)
        return found[0] if found else None
    deadline = time.monotonic() + 60
    hwnd = None
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"MMS exited: {process.returncode}")
        hwnd = find_main()
        if hwnd:
            u.SetWindowPos(hwnd, None, -10000, -10000, 1200, 900, 0x14)
            try:
                snapshot = memory.open_snapshot(SimpleNamespace(hwnd=hwnd, pid=process.pid), geometry=args.check_geometry)
                if snapshot:
                    main, = struct.unpack("<Q", snapshot.read(snapshot.base + memory.ROOT_RVA, 8))
                    slots = struct.unpack("<255Q", snapshot.read(main + 0xBE8, 255 * 8))
                    if any(slots):
                        break
                    snapshot.close()
                    snapshot = None
            except RuntimeError:
                pass
        time.sleep(.2)
    if snapshot is None:
        raise RuntimeError("No loaded scene snapshot")
    if args.check_ordinary_getter:
        getter_count = sum(bool(entry) for entry in slots)
        check_ordinary_getter(hwnd, 0, getter_count)
        check_ordinary_getter(hwnd, 2, getter_count)
    if args.check_accessories:
        import math
        objects = struct.unpack("<255Q", snapshot.read(main + 0x9E840, 255 * 8))
        accessories = []
        for slot, pointer in enumerate(objects):
            if not pointer:
                continue
            record = snapshot.read(pointer, 0x4C0)
            mesh, materials, paths, types = struct.unpack_from("<4Q", record)
            assert mesh == 0, "snapshot exposed a live accessory COM object"
            assert record[0x220] in (0, 1) and record[0x4AC] in (0, 1)
            transform = struct.unpack_from("<7f", record, 0x224)
            assert all(math.isfinite(v) for v in transform)
            opacity, count, current = struct.unpack_from("<fii", record, 0x4B0)
            assert math.isfinite(opacity) and 0 <= count <= 2 * 1024 * 1024
            if count:
                assert materials
                raw_materials = snapshot.read(materials, count * 68)
                assert all(math.isfinite(v) for (v,) in struct.iter_unpack("<f", raw_materials))
            if types:
                snapshot.read(types, count)
            if paths:
                # Verify the published host layout, not the disputed shorter
                # stride in the reference's void-pointer comment.
                raw_paths = snapshot.read(paths, count * 2048)
                for offset in range(0, len(raw_paths), 1024):
                    lane = raw_paths[offset:offset + 1024].decode("utf-16-le")
                    assert "\0" in lane, "accessory texture lane is not terminated"
            name = record[0x248:0x2AC].split(b"\0")[0].decode("cp932", "replace")
            path = record[0x2AC:0x4AC].decode("utf-16-le").split("\0")[0]
            accessories.append(dict(slot=slot, name=name, path=path, materials=count))
        assert accessories, "fixture must contain accessories for this check"
        print({"accessory_memory": accessories, "verified": len(accessories)}, flush=True)
    models = []
    for slot, model in enumerate(slots):
        if not model:
            continue
        bones, = struct.unpack("<I", snapshot.read(model + 12560, 4))
        pool, = struct.unpack("<Q", snapshot.read(model + 10128, 8))
        names, = struct.unpack("<Q", snapshot.read(model + 10056, 8))
        name = snapshot.read(model + 8896, 50).split(b"\0")[0].decode("cp932", "replace")
        keys = 0
        for index in range(bones):
            snapshot.read(names + index * 624, 624)
            seen = set()
            while True:
                assert index not in seen
                seen.add(index)
                entry = snapshot.read(pool + index * 60, 60)
                keys += 1
                index, = struct.unpack_from("<I", entry, 8)
                if not index:
                    break
        model_info = {"slot": slot, "name": name, "bones": bones, "keys": keys}
        if args.check_geometry:
            vertices, = struct.unpack("<I", snapshot.read(model + 8, 4))
            index_count, = struct.unpack("<I", snapshot.read(model + 0x28, 4))
            indices, = struct.unpack("<Q", snapshot.read(model + 0x30, 8))
            material_count, = struct.unpack("<I", snapshot.read(model + 0x38, 4))
            materials, = struct.unpack("<Q", snapshot.read(model + 0x40, 8))
            if index_count:
                assert all(index < vertices for (index,) in struct.iter_unpack("<I", snapshot.read(indices, index_count * 4)))
            if material_count:
                snapshot.read(materials, material_count * 2292)
            raw_pmd, raw_pmx = struct.unpack("<QQ", snapshot.read(model + 0x2760, 16))
            if raw_pmd:
                snapshot.read(raw_pmd, vertices * 40)
            if raw_pmx:
                snapshot.read(raw_pmx, vertices * 188)
                path = snapshot.read(model + 9544, 512).decode("utf-16-le").split("\0")[0]
                with open(path, "rb") as stream:
                    file_header = stream.read(17)
                assert file_header[:4] == b"PMX " and file_header[8] >= 8
                file_widths = file_header[9:17]
                view_widths = snapshot.read(model + 0x21F0, 8)
                assert view_widths == bytes(file_widths[i] for i in (0, 1, 2, 3, 5, 4, 6, 7)), (path, file_widths, view_widths)
            model_info.update(vertices=vertices, indices=index_count, materials=material_count)
            morph_count, = struct.unpack("<I", snapshot.read(model + 0x310c, 4))
            morph_data, = struct.unpack("<Q", snapshot.read(model + 0x2758, 8))
            if morph_count:
                records = snapshot.read(morph_data, morph_count * 192)
                for morph in range(morph_count):
                    record = records[morph * 192:(morph + 1) * 192]
                    for pointer in struct.unpack_from("<QQ", record, 40):
                        if pointer:
                            lengths = [size for address, size in snapshot.ranges if address == pointer]
                            assert len(lengths) == 1 and lengths[0] % 2 == 0
                            text = snapshot.read(pointer, lengths[0]).decode("utf-16-le")
                            assert "\0" in text
                    generic, *counts = struct.unpack_from("<9i", record, 60)
                    pointers = struct.unpack_from("<11Q", record, 104)
                    uv_counts, bone_count, group_count, material_offsets = counts[:5], *counts[5:]
                    tables = [(pointers[0], generic if record[97] != 10 else 0, 16),
                              (pointers[1], bone_count, 32), (pointers[2], group_count, 8),
                              (pointers[8], material_offsets, 128),
                              (pointers[10], generic if record[97] == 10 else 0, 32)]
                    tables += [(pointers[3 + family], uv_counts[family], 20) for family in range(5)]
                    for pointer, count, stride in tables:
                        assert count >= 0
                        if count:
                            snapshot.read(pointer, count * stride)
                    assert not pointers[9]
            model_info['morphs'] = morph_count
        models.append(model_info)
    assert models and sum(model["keys"] for model in models)
    print({"generation": snapshot.generation, "revision": snapshot.revision, "models": models,
           "ranges": len(snapshot.ranges)}, flush=True)
    rejected = False
    try:
        snapshot.read(0x10000, 8)
    except RuntimeError:
        rejected = True
    assert rejected
    snapshot.close()
    snapshot = None
    if args.ainakawari_app:
        sys.path.insert(0, str(args.ainakawari_app.resolve()))
        from mmd_ainakawari.mmd_link import MMDLink
        from mmd_mcp import scene_controls
        from mmd_mcp.ui_state import UIReader
        choices = UIReader(hwnd).combo(436)["items"]
        # The fixture's animated character has the largest bone table. Select
        # its actual slot through item data, independent of UI translation.
        target_slot = max(models, key=lambda model: model['bones'])['slot']
        combo = u.GetDlgItem(hwnd, 436)
        chosen = next(i for i in range(len(choices)) if u.SendMessageW(combo, 0x150, i, 0) == target_slot)
        scene_controls.select_model(selector_index=chosen, hwnd=hwnd)
        link = MMDLink(hwnd)
        target = link.selected_model()
        motion = link.read_motion(fixture / "ainakawari-memory.vmd")
        frames, tracks = link.key_scan(with_names=True)
        print({"ainakawari_model": target, "bone_keys": len(motion.bones),
               "selected_frames": frames, "tracks": len(tracks)}, flush=True)
        assert motion.bones and tracks
        if args.write_roundtrip:
            import copy
            from mmd_ainakawari import vmd
            generated = copy.deepcopy(motion)
            key = copy.deepcopy(generated.bones[0])
            key.frame = 30
            key.pos[0] += 1.25
            key.interp = key.interp[:2] + bytes((0x63, 0x0f)) + key.interp[4:]
            generated.bones.append(key)
            generated_path = fixture / "ainakawari-generated.vmd"
            vmd.write(generated_path, generated)
            link.load_motion(str(generated_path), frame=0, model=target["path"],
                             restore=str(fixture / "ainakawari-memory.vmd"))
            actual = link.read_motion(fixture / "ainakawari-after-write.vmd")
            print({"write_keys": len(actual.bones), "generated_keys": len(generated.bones)}, flush=True)
            assert len(actual.bones) == len(generated.bones)
            from mmd_mcp import edit_actions, file_operations
            for action, expected in (("undo", len(motion.bones)), ("redo", len(generated.bones))):
                outcome = edit_actions.perform([action], hwnd)
                assert outcome["status"] == "completed", outcome
                after = link.read_motion(fixture / f"ainakawari-after-{action}.vmd")
                print({"action": action, "keys": len(after.bones)}, flush=True)
                assert len(after.bones) == expected
            saved = fixture / f"ainakawari-roundtrip-{process.pid}.pmm"
            outcome = file_operations.save_project(str(saved), hwnd=hwnd)
            print({"save": outcome["status"], "path": str(saved)}, flush=True)
            assert outcome["status"] == "completed", outcome
            outcome = file_operations.load_file("project", str(saved), hwnd=hwnd)
            print({"reopen": outcome["status"]}, flush=True)
            if outcome['status'] != 'completed':
                try:
                    print({'reopen_ui': file_operations.get_ui_state(hwnd)}, flush=True)
                except Exception as error:
                    print({'reopen_ui_error': repr(error)}, flush=True)
            assert outcome["status"] == "completed", outcome
            scene_controls.select_model(name=target["name"], hwnd=hwnd)
            if args.check_ordinary_getter:
                check_ordinary_getter(hwnd, 1, getter_count)
            after = link.read_motion(fixture / "ainakawari-after-reopen.vmd")
            assert len(after.bones) == len(generated.bones)
            found = [item for item in after.bones if item.name == key.name and item.frame == 30]
            assert len(found) == 1 and abs(found[0].pos[0] - key.pos[0]) < 1e-5
            assert found[0].interp[2:4] == bytes((0x63, 0x0f)), "physics-disabled key lost during round trip"
            print({"reopened_keys": len(after.bones), "position": found[0].pos.tolist()}, flush=True)
    for child in psutil.Process(process.pid).children(recursive=True):
        children[child.pid] = child
    u.PostMessageW(hwnd, 0x10, 0, 0)
    process.wait(timeout=20)
    assert process.returncode == 0
finally:
    if snapshot:
        snapshot.close()
    if process.poll() is None:
        for child in psutil.Process(process.pid).children(recursive=True):
            children[child.pid] = child
        process.terminate()
        process.wait(timeout=15)
    for child in children.values():
        try:
            child.terminate()
            child.wait(timeout=10)
        except psutil.NoSuchProcess:
            pass
