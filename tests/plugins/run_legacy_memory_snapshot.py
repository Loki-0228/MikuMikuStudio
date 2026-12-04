"""Verify the public read-only scene snapshot of MMS on a private Windows desktop."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import sys
import time
from types import SimpleNamespace

import legacy_memory_client as memory

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop, thread_desktop_name

u = c.WinDLL("user32", use_last_error=True)
callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
u.EnumWindows.argtypes = [callback, w.LPARAM]
u.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
u.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
u.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
u.SendMessageTimeoutW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM, w.UINT, w.UINT, c.POINTER(c.c_size_t)]
u.SendMessageTimeoutW.restype = c.c_ssize_t


def find_main(pid):
    found = []

    @callback
    def visit(hwnd, _):
        owner = w.DWORD()
        u.GetWindowThreadProcessId(hwnd, c.byref(owner))
        if owner.value == pid:
            name = c.create_unicode_buffer(128)
            if u.GetClassNameW(hwnd, name, len(name)) and name.value == "Polygon Movie Maker":
                found.append(hwnd)
        return True

    if not u.EnumWindows(visit, 0):
        raise c.WinError(c.get_last_error())
    return found[0] if found else None


def wait_for_loaded_scene(process, geometry):
    deadline = time.monotonic() + 60
    last_error = None
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"MMS exited before loading the scene: {process.returncode}")
        hwnd = find_main(process.pid)
        if hwnd:
            snapshot = None
            try:
                snapshot = memory.open_snapshot(SimpleNamespace(hwnd=hwnd, pid=process.pid), geometry=geometry)
                if snapshot:
                    main, = struct.unpack("<Q", snapshot.read(snapshot.base + memory.ROOT_RVA, 8))
                    slots = struct.unpack("<255Q", snapshot.read(main + 0xBE8, 255 * 8))
                    if any(slots):
                        return hwnd, snapshot, main, slots
            except RuntimeError as error:
                last_error = error
            if snapshot and not snapshot.close():
                raise RuntimeError("MMS did not release the incomplete scene snapshot")
        time.sleep(.2)
    raise RuntimeError("No loaded scene snapshot on the test desktop") from last_error


def check_ordinary_getter(hwnd, command, count):
    reply = c.c_size_t()
    ok = u.SendMessageTimeoutW(hwnd, 0x8511, command, 0, 2, 15000, c.byref(reply))
    print({"ordinary_getter": command, "delivered": bool(ok), "reply": hex(reply.value), "expected_models": count}, flush=True)
    assert ok and reply.value == 0x720 + count, 'reference getter did not expose the expected ordinary scene'


def verify_snapshot(hwnd, snapshot, main, slots, args, report):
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
    report.update(generation=snapshot.generation, revision=snapshot.revision, modelCount=len(models),
                  keyCount=sum(model["keys"] for model in models), rangeCount=len(snapshot.ranges))


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fixture", type=Path, required=True, help="Disposable host installation")
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--project", type=Path, required=True)
    parser.add_argument("--check-geometry", action="store_true")
    parser.add_argument("--check-accessories", action="store_true")
    parser.add_argument("--check-ordinary-getter", action="store_true")
    args = parser.parse_args()
    if importlib.util.find_spec("win32job") is None:
        parser.error("Private desktop text services require Python with pywin32 installed")
    fixture = args.fixture.resolve(strict=True)
    source = args.exe.resolve(strict=True)
    project = args.project.resolve(strict=True)
    host = fixture / "MikuMikuStudio.exe"
    if not host.is_file() or not source.samefile(host):
        shutil.copy2(source, host)
    os.environ["MMS_TEST_TEXT_SERVICE_DIR"] = str(fixture / "memory-snapshot-text-service")
    env = dict(os.environ, LOCALAPPDATA=str(fixture / "Local"), APPDATA=str(fixture / "Roaming"),
               TEMP=str(fixture / "Temp"), TMP=str(fixture / "Temp"), MMS_TEST_DISABLE_IME="1",
               MIKUMIKUSTUDIO_TRACE_FILE=str(fixture / "memory-snapshot-trace.log"))
    for name in ("Local", "Roaming", "Temp"):
        (fixture / name).mkdir(exist_ok=True)
    report = dict(passed=False, normalHostExit=False, snapshotReleased=False)
    try:
        with private_desktop() as desk:
            command = [str(host), "--test-ui=isolated", "--test-desktop=" + desk, str(project)]
            with gui_test_host(command, fixture, desk, env, fixture / "memory-snapshot-process.log") as process:
                report.update(hostPid=process.pid, desktop=desk, runnerDesktop=thread_desktop_name(),
                              observedDesktop=process.actual_desktop)
                if not desk == report["runnerDesktop"] == process.actual_desktop:
                    raise RuntimeError("Runner and MMS window must share the verified non-input desktop")
                # gui_test_host checks UOI_IO and the observed window's thread before yielding.
                report["receivesInput"] = False
                hwnd, snapshot, root, slots = wait_for_loaded_scene(process, args.check_geometry)
                try:
                    verify_snapshot(hwnd, snapshot, root, slots, args, report)
                finally:
                    report["snapshotReleased"] = snapshot.close()
                    if not u.PostMessageW(hwnd, 0x10, 0, 0):
                        raise c.WinError(c.get_last_error())
                    report["exitCode"] = process.wait(120)
                    report["normalHostExit"] = report["exitCode"] == 0
                if not report["snapshotReleased"] or not report["normalHostExit"]:
                    raise RuntimeError("MMS must acknowledge snapshot release and exit normally")
        report["passed"] = True
    except Exception as error:
        report["error"] = str(error)
        raise
    finally:
        (fixture / "memory-snapshot-result.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(json.dumps(report), flush=True)


if __name__ == "__main__":
    main()
