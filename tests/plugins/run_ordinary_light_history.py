"""Exercise ordinary legacy scene commits through a real Release window and PMM."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time

from run_legacy_mme_instances import sha256, stage_install, window_api


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("exe", "release", "template", "getter", "project", "out"):
        parser.add_argument("--" + name, type=Path, required=True)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--bones", action="store_true")
    mode.add_argument("--keys", action="store_true", help="Edit an existing frame-30 key directly")
    mode.add_argument("--insert-keys", action="store_true", help="Insert a frame-15 key before the existing frame-30 key")
    mode.add_argument("--restructure-keys", action="store_true", help="Remove frame 15 and move frame 30 to 20 in one transaction")
    mode.add_argument("--key-flags", action="store_true", help="Edit selection and physics on the existing frame-30 key")
    mode.add_argument("--camera", action="store_true", help="Update the camera pose and current key")
    mode.add_argument("--camera-insert", action="store_true", help="Author a camera pose where the track has no key")
    parser.add_argument("--peer", action="store_true", help="Check writes against a second editor in the same install")
    parser.add_argument("--dx9", action="store_true", help="Use MME on the native DX9 device")
    parser.add_argument("--models", type=int, default=6, help="Model count in the PMM fixture")
    parser.add_argument("--live-physics", choices=("on-off", "trace"),
                        help="Check a dynamic bone at frame 30 in mode 2 or frame 15 in mode 3")
    args = parser.parse_args()
    if args.live_physics and (not args.key_flags or args.peer):
        parser.error("--live-physics uses --key-flags on one editor")
    bone_mode = args.bones or args.keys or args.insert_keys or args.restructure_keys or args.key_flags
    camera_mode = args.camera or args.camera_insert
    if camera_mode:
        case = "camera-insert" if args.camera_insert else "camera"
        flag = "CAMERA"
    elif args.restructure_keys:
        case, flag = "restructure", "BONE_RESTRUCTURE"
    elif args.key_flags:
        case, flag = "key-flags", "BONE_KEY_FLAGS"
    elif args.insert_keys:
        case, flag = "insert", "BONE_INSERT"
    elif args.keys:
        case, flag = "keys", "BONE_KEYS"
    elif args.bones:
        case, flag = "bones", "BONES"
    else:
        case, flag = "light", "LIGHTING"
    record = Path(tempfile.mkdtemp(prefix=f"ordinary-{case}-", dir=args.out.resolve()))
    install = record / "install"
    fixture = stage_install(install, args.template.resolve(), args.release.resolve(), args.getter.resolve())
    exe = install / "MikuMikuStudio.exe"
    shutil.copy2(args.exe, exe)
    api, proc = window_api()
    api.EnumChildWindows.argtypes = [w.HWND, proc, w.LPARAM]
    api.GetDlgCtrlID.argtypes = [w.HWND]
    api.GetDlgItem.argtypes = [w.HWND, c.c_int]
    api.GetDlgItem.restype = w.HWND
    api.IsWindowEnabled.argtypes = [w.HWND]
    api.ShowWindow.argtypes = [w.HWND, c.c_int]
    project = args.project.resolve()
    report = {"passed": False, "exeSha256": sha256(exe), "fixtureSha256": sha256(fixture),
              "projectSha256": sha256(project), "requestedBackend": "dx9" if args.dx9 else "default", "values": {}}
    trace = record / "host.log"
    env = dict(os.environ, MIKUMIKUSTUDIO_TRACE_FILE=str(trace), MMS_TEST_ORDINARY_GETTER="1",
               LOCALAPPDATA=str(record / "Local"),
               APPDATA=str(record / "Roaming"), TEMP=str(record), TMP=str(record))
    env[f"MMS_TEST_ORDINARY_{flag}"] = "1"
    launch_args = [str(exe), *(["--dx9"] if args.dx9 else []), str(project)]
    process = subprocess.Popen(launch_args, cwd=install, env=env)
    peer = None
    probe = 0x8519 if bone_mode else 0x851b if camera_mode else 0x8518
    command = 0x8623 if bone_mode else 0x8626 if camera_mode else 0x8620
    channels = (0, 1, 2, 3, 5, 6) if args.insert_keys else (0, 1, 2, 3, 5) if args.keys else range(4 if args.bones else 2)
    if args.restructure_keys:
        channels = (0, 1, 2, 3, 5, 6, 7)
    if args.key_flags:
        channels = (0, 1, 2, 3, 5)
    if args.live_physics:
        channels += (6, 7)
    if camera_mode:
        channels = range(8)

    def wait(action, description, timeout=70):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline and process.poll() is None:
            result = action()
            if result:
                return result
            time.sleep(.15)
        raise RuntimeError(f"{description}: exit {process.poll()}, windows {windows()}")

    def class_name(hwnd):
        buf = c.create_unicode_buffer(128)
        api.GetClassNameW(hwnd, buf, len(buf))
        return buf.value

    def windows(child=process):
        found = []

        @proc
        def visit(hwnd, _):
            pid = w.DWORD()
            api.GetWindowThreadProcessId(hwnd, c.byref(pid))
            if pid.value == child.pid:
                title = c.create_unicode_buffer(512)
                api.GetWindowTextW(hwnd, title, len(title))
                found.append((hwnd, class_name(hwnd), title.value))
            return True

        api.EnumWindows(visit, 0)
        return found

    def send(hwnd, message, wp=0, lp=0, timeout=4000):
        result = c.c_size_t()
        ok = api.SendMessageTimeoutW(hwnd, message, wp, lp, 2, timeout, c.byref(result))
        return result.value if ok else None

    def read(hwnd):
        def read_pair():
            values = [send(hwnd, probe, index) for index in channels]
            return values if all(v is not None and v != 0x710 for v in values) else None

        values = wait(read_pair, "scene getter ready", timeout=25)
        if camera_mode:
            return tuple(value for pair in values for value in struct.unpack("<ff", struct.pack("<Q", pair)))
        return tuple(struct.unpack("<f", struct.pack("<I", v))[0] for v in values)

    def require(hwnd, name, expected):
        actual = read(hwnd)
        report["values"][name] = actual
        if not all(math.isclose(a, b, abs_tol=1e-5) for a, b in zip(actual, expected)):
            raise RuntimeError(f"{name}: expected {expected}, got {actual}")

    def require_peer(hwnd, name, expected):
        if not camera_mode:
            require(hwnd, name, expected)
            return
        # Live viewport navigation is independent of the peer's authored key.
        actual = read(hwnd)
        report["values"][name] = actual
        for i in (0, 5, 6, *range(7, 16)):
            if not math.isclose(actual[i], expected[i], abs_tol=1e-5):
                raise RuntimeError(f"{name}: peer camera key or projection changed: {actual}")

    def seek(hwnd, frame):
        field = api.GetDlgItem(hwnd, 0x1a1)
        if not field:
            raise RuntimeError("timeline field missing")
        value = c.create_unicode_buffer(str(frame))
        send(field, 0xc, 0, c.addressof(value))
        send(field, 0x100, 13)
        index = 3 if args.live_physics else 0
        wait(lambda: read(hwnd)[index] == frame, f"timeline reaches {frame}", timeout=15)

    def enter_camera(hwnd):
        wait(lambda: send(hwnd, 0x8511, 0) == 0x726, "scene ready before checking camera mode", timeout=60)
        if send(hwnd, probe, 20) != 0x731:
            combo = api.GetDlgItem(hwnd, 436)
            if not combo or send(combo, 0x14e, 0) != 0:
                raise RuntimeError("could not select the camera row")
            send(hwnd, 0x111, (1 << 16) | 436, combo, timeout=20000)
            wait(lambda: send(hwnd, probe, 20) == 0x731, "camera mode", timeout=20)

    def rendered_after(offset):
        with trace.open("rb") as stream:
            stream.seek(offset)
            return b"acs tail: after SetAccessoryLight" in stream.read()

    def open_scene(child):
        hwnd = wait(lambda: next((h for h, kind, _ in windows(child) if kind == "Polygon Movie Maker"), None),
                    "main window", timeout=100)
        api.SetWindowPos(hwnd, None, -12000, -12000, 0, 0, 0x15)
        api.ShowWindow(hwnd, 4)
        if camera_mode:
            # Keep the test viewport offscreen so real pointer input cannot move it.
            if not api.SetWindowPos(hwnd, None, -16000, -16000, 0, 0, 0x15):
                raise RuntimeError("could not move test window away from the interactive desktop")
        wait(lambda: send(hwnd, 0x8511, 0) == 0x720 + args.models, "input models loaded", timeout=100)
        return hwnd

    def file_dialog():
        for dialog, kind, _ in windows():
            if kind != "#32770":
                continue
            children = []

            @proc
            def visit(hwnd, _):
                if class_name(hwnd) == "Edit" and api.GetDlgCtrlID(hwnd) in (1148, 1001):
                    children.append(hwnd)
                return True

            api.EnumChildWindows(dialog, visit, 0)
            button = api.GetDlgItem(dialog, 1)
            if len(children) == 1 and button:
                return dialog, children[0], button
        return None

    def choose(hwnd, command, path):
        api.PostMessageW(hwnd, 0x111, command, 0)
        dialog, edit, button = wait(file_dialog, "file dialog")
        name = c.create_unicode_buffer(str(path))
        if not send(edit, 0xc, 0, c.addressof(name)):
            raise RuntimeError("file dialog rejected path")
        api.PostMessageW(button, 0xf5, 0, 0)
        wait(lambda: all(window[0] != dialog for window in windows()) and api.IsWindowEnabled(hwnd),
             "file command completes")

    try:
        hwnd = open_scene(process)
        if bone_mode and send(hwnd, probe, 4) != 0x731:
            send(hwnd, 0x111, 536, timeout=20000)
            wait(lambda: send(hwnd, probe, 4) == 0x731, "model mode")
        if camera_mode:
            enter_camera(hwnd)
        if args.camera_insert:
            seek(hwnd, 17)
        if args.live_physics:
            mode_id, frame = (269, 30) if args.live_physics == "on-off" else (270, 15)
            send(hwnd, 0x111, mode_id, timeout=20000)
            wait(lambda: (state := api.GetMenuState(api.GetMenu(hwnd), mode_id, 0)) != 0xffffffff and state & 8,
                 "physics menu mode")
            seek(hwnd, frame)
        before = read(hwnd)
        report["values"]["before"] = before
        if args.live_physics:
            report["livePhysics"] = dict(mode=args.live_physics, playhead=frame)
            assert before[1] == 0 and before[3] == frame and before[5:7] == (0, 0), before
        if args.peer:
            peer = subprocess.Popen(launch_args, cwd=install,
                                    env=dict(env, MIKUMIKUSTUDIO_TRACE_FILE=str(record / "peer.log")))
            peer_hwnd = open_scene(peer)
            if camera_mode:
                enter_camera(peer_hwnd)
            if args.camera_insert:
                seek(peer_hwnd, 17)
            peer_before = read(peer_hwnd)
            report["values"]["peerBefore"] = peer_before
        if args.insert_keys or args.restructure_keys:
            assert send(hwnd, 0x111, command + 1, timeout=20000) == 0x731
            require(hwnd, "invalidBatch", before)
        draw_offset = trace.stat().st_size
        assert send(hwnd, 0x111, command, timeout=20000) == 0x731
        target = (1.25, 1.25, .6, .6) if args.bones else (.31, -.25)
        if args.keys:
            target = (before[0], 2.75, before[2], .6, 96)
        if args.insert_keys:
            target = (before[0], 1, 2.25, .6, 94, 1)
        if args.restructure_keys:
            if before[1:4] != (1, 1, 0):
                raise RuntimeError(f"unexpected starting topology: {before}")
            target = (before[0], 0, 0, 1, 4.75, *before[5:])
        if args.key_flags:
            assert before[0] in (0, 1) and before[1] in (0, 1), before
            target = (1 - before[0], 1 - before[1], *before[2:])
        if args.live_physics:
            target = (*target[:5], 1, target[6])
        if camera_mode:
            assert before[7] == (0 if args.camera_insert else 1), before
            target = (before[0], 7.25, before[2], .27, -67, 53, 1 - before[6], 1,
                      7.25, before[2] if args.camera_insert else before[9], .27, -67, 53, 1 - before[6],
                      0 if args.camera_insert else before[14], 20 if args.camera_insert else before[15])
        require(hwnd, "commit", target)
        if peer:
            require_peer(peer_hwnd, "peerAfterCommit", peer_before)
        if not (args.insert_keys or args.restructure_keys):
            assert send(hwnd, 0x111, command + 1, timeout=20000) == 0x731
            require(hwnd, "invalidBatch", target)
        send(hwnd, 0x111, command + 2, timeout=20000)
        require(hwnd, "unhandledCommand", target)
        if camera_mode:
            assert send(hwnd, 0x111, command + 3, timeout=20000) == 0x731
            require(hwnd, "nonIntegralFov", target)
            assert send(hwnd, 0x111, command + 4, timeout=20000) == 0x731
            require(hwnd, "zeroOrthographicDistance", target)
        if not bone_mode and not camera_mode:
            wait(lambda: rendered_after(draw_offset), "viewport redraws before undo")
        send(hwnd, 0x111, 400, timeout=20000)
        require(hwnd, "undo", before)
        send(hwnd, 0x111, 401, timeout=20000)
        require(hwnd, "redo", target)
        if peer:
            require_peer(peer_hwnd, "peerAfterRedo", peer_before)
            api.PostMessageW(peer_hwnd, 0x10, 0, 0)
            report["peerExit"] = peer.wait(timeout=60 if camera_mode else 25)
            if report["peerExit"] != 0:
                raise RuntimeError("second editor did not exit normally")
        saved = install / f"{case}-roundtrip.pmm"
        choose(hwnd, 208, saved)
        wait(lambda: saved.is_file() and saved.with_suffix(".pmm.mms-plugins.json").is_file(), "PMM and sidecar")
        choose(hwnd, 205, saved)
        wait(lambda: any(window[0] == hwnd and saved.name in window[2] for window in windows()), "saved PMM reopens")
        if camera_mode:
            enter_camera(hwnd)
        if args.camera_insert:
            seek(hwnd, 17)
        if args.live_physics:
            seek(hwnd, frame)
        require(hwnd, "reopen", target)
        send(hwnd, 0x111, 400)
        require(hwnd, "noUndoAcrossReload", target)
        report["pmmSha256"] = sha256(saved)
        api.PostMessageW(hwnd, 0x10, 0, 0)
        report["exit"] = process.wait(timeout=60 if camera_mode else 25)
        if sha256(project) != report["projectSha256"]:
            raise RuntimeError("original project changed")
        report["passed"] = report["exit"] == 0
    except Exception as error:
        report["error"] = str(error) or type(error).__name__
        report["windowsAtFailure"] = windows()
    finally:
        for child in (process, peer):
            if child and child.poll() is None:
                child.terminate()
                child.wait(timeout=10)
        (record / "summary.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
        print(record / "summary.json", flush=True)
        print(json.dumps(report, ensure_ascii=False), flush=True)
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
