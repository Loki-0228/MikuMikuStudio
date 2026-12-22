"""Opt-in checks of original x64 MMD releases on a private desktop.

The ZIPs are read-only inputs. Only the selected DLL and data files are staged.
No original d3d9 proxy, MMHack or MMDPlugin provider is installed.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time
import zipfile

from pe_audit import inspect
from run_legacy_mme_probe import FX, X_MESH

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
from private_ui_desktop import gui_test_host, private_desktop

# Pin whole upstream releases, including the effect template and supporting data.
EFFECTS = "EffekseerForMMD_v0.21_with_MME_v0.37_x64.zip"
ARCHIVES = {
    EFFECTS: "b2356cfda614fb95b4facdbc039c75a15826798cb7a1e2b03afd6cefc7063117",
    "MMDFirstPersonCamera.zip": "5cd1db761faa18d99fd0e57219e215731f8b8c1bcc6fe0965f87fa48e0dcaf5c",
    "MMDPluginDLL_1.0.0.0.zip": "5ea077179aa58700f3159dbf035a584f81854604cdf05fdfadc9de54272b2571",
    "mm_jd_r5.zip": "bfe7663a909e6df04abe4d51e4910170b1dd98ab947722875702358d3ac7ac72",
}
PACKAGES = {
    "mme": (EFFECTS, "plugin/mme/MMEffect.dll"),
    "eff": (EFFECTS, "plugin/effekseerForMMD/EffekseerForMMD.dll", "plugin/effekseerForMMD/efk.pmd"),
    "camera": ("MMDFirstPersonCamera.zip", "MMDFirstPersonCamera/MMDFirstPersonCamera.dll"),
    "undo": ("MMDPluginDLL_1.0.0.0.zip", "MMDPluginDLL_1.0.0.0/qCameraModeUndo.dll"),
    "jd": ("mm_jd_r5.zip", "mm_jd/mm_jd.dll"),
}
LOCAL25 = {
    "EffekseerForMMD.dll": "2a7cf3d9afce099228168a1529589f48b5a232befa24cbaa4ab363756c11f532",
    "efk.pmd": "f88a33d43cc639a69d7b4f9efefdfe2c28572e6a0bb60caa3e979e3ac6600a89",
}
SAMPLE = {
    "block_simple.efk": "6819b866d73a4f06e17015f6058a843c6379a51e",
    "Model/block.efkmodel": "93be80369f3d3db7566d0aaacfd892d4acf06cb2",
}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def stage(args, target, key):
    folder = target / "PLUGINS/LEGACY" / key
    folder.mkdir(parents=True)
    if key == "ef25":
        for name, digest in LOCAL25.items():
            data = (args.effekseer25 / name).read_bytes()
            if hashlib.sha256(data).hexdigest() != digest:
                raise ValueError("Unexpected v0.25 file " + name)
            (folder / name).write_bytes(data)
    else:
        filename, *members = PACKAGES[key]
        path = args.packages / filename
        if sha(path) != ARCHIVES[filename]:
            raise ValueError("Unexpected upstream archive " + filename)
        with zipfile.ZipFile(path) as archive:
            for member in members:
                (folder / Path(member).name).write_bytes(archive.read(member))
            if key == "jd":
                for name in ("custom_color.conf", "loupe_and_cross_arrow.ico", "mm_jd.json", "README.md", "style.conf"):
                    (folder / "assets").mkdir(exist_ok=True)
                    (folder / "assets" / name).write_bytes(archive.read("mm_jd/assets/" + name))
    return next(folder.glob("*.dll"))


def files(args, d, keys, exe):
    for name in ("data", "Local", "Roaming", "Temp", "resource-cache"):
        (d / name).mkdir()
    (d / "data/settings.json").write_text(json.dumps(dict(schemaVersion=1, sections=dict(
        processor=dict(vertices=dict(mode="cpu")), autosave=dict(enabled=False)))), "utf8")
    shutil.copy2(args.facade, d / "MMDFacade.dll")
    shutil.copy2(exe, d / exe.name)
    return [stage(args, d, k) for k in keys]


def environment(d):
    return dict({k: v for k, v in os.environ.items()
                 if not k.startswith(("MMS_", "MMDFACADE_", "MIKUMIKUSTUDIO_"))},
                LOCALAPPDATA=str(d / "Local"), APPDATA=str(d / "Roaming"),
                TEMP=str(d / "Temp"), TMP=str(d / "Temp"), MMS_TEST_DISABLE_IME="1",
                MMS_CACHE_MANAGER_DIR=str(d / "resource-cache"), MIKUMIKUSTUDIO_TRACE_FILE=str(d / "trace.log"))


def product_pass(d, host_name, record, sources):
    import psutil
    from run_facade_native_flags_probe import (
        ENUM, desktop_receipt, expected_mme_image, owned_windows, send, text, u,
    )
    trace = d / (record["phase"] + "-trace.log")
    env = environment(d)
    env["MIKUMIKUSTUDIO_TRACE_FILE"] = str(trace)
    # The original 9.31-only factory runs but refuses this host. It must unload.
    refused = "qCameraModeUndo.dll"
    exports = {Path(s["path"]).name: {item["name"] for item in s["exports"]} for s in sources}
    resident = {name for name, api in exports.items() if "create3" in api and "destroy3" not in api}
    approved = {"MMDFirstPersonCamera.dll": "window_observer_v4", "EffekseerForMMD.dll": "device_reset_v2"}
    approved.update({name: "window_observer_v3" for name, api in exports.items()
                     if name != refused and "create3" in api})
    record["dialogs"] = []
    with private_desktop() as desktop:
        cmd = [str(d / host_name), "--test-ui=isolated", "--test-desktop=" + desktop, "--dx9"]
        with gui_test_host(cmd, d, desktop, env, d / (record["phase"] + "-process.log")) as p:
            deadline = time.monotonic() + 45
            dismissed = set()
            while p.poll() is None and time.monotonic() < deadline:
                main = None
                for h, cls, _ in owned_windows(p.pid):
                    if cls == "#32770" and u.IsWindowVisible(h) and h not in dismissed:
                        fields = []

                        @ENUM
                        def visit(child, _):
                            fields.append(text(child))
                            return True

                        u.EnumChildWindows(h, visit, 0)
                        body = "\n".join(fields)
                        record["dialogs"].append(dict(title=text(h), body=body))
                        version_warning = ("MMDのバージョンが 9.31 ではありません。" in body
                                           and "Ver.9.31 以外では正常に作動しません。" in body)
                        refused_dialog = refused in body and any(reason in body for reason in (
                            "旧版 MMDPlugin 拒绝创建插件实例。", "旧 MMDPlugin がインスタンスの生成を拒否しました。",
                            "legacy MMDPlugin factory refused the host"))
                        expected = {1: version_warning, 2: refused_dialog}.get(len(record["dialogs"]))
                        if not expected or not u.PostMessageW(h, 0x10, 0, 0):
                            raise RuntimeError("Unexpected plugin dialog: " + body)
                        dismissed.add(h)
                    elif cls == "Polygon Movie Maker" and u.IsWindowVisible(h) and u.IsWindowEnabled(h):
                        main = h
                if main and trace.exists() and "coord state=" in trace.read_text("utf8", errors="replace"):
                    time.sleep(.3)
                    if u.IsWindowEnabled(main):
                        break
                time.sleep(.05)
            else:
                raise RuntimeError("Product startup failed, exit=" + str(p.poll()))
            record["window"] = desktop_receipt(main, p.pid, desktop)
            send(main, 0)
            modules = {}
            names = [*approved, refused, "MMDPlugin.dll", "MMHack.dll", "MMDFacade.dll", "MMEffect.dll"]
            mapped = {Path(m.path).resolve() for m in psutil.Process(p.pid).memory_maps()}
            for name in names:
                paths = [path for path in mapped if path.name.casefold() == name.casefold()]
                if name in (refused, "MMHack.dll", "MMDPlugin.dll"):
                    if paths:
                        raise RuntimeError("Unexpected mapped image " + name)
                    continue
                if len(paths) != 1 or not paths[0].is_relative_to(d):
                    raise RuntimeError("Missing or ambiguous module " + name)
                modules[name] = dict(path=str(paths[0]), sha256=sha(paths[0]))
            record["modules"] = modules
            record["closeRequested"] = bool(u.PostMessageW(main, 0x10, 0, 0))
            record["exit"] = p.wait(25)
            if not record["closeRequested"] or record["exit"] or u.IsWindow(main):
                raise RuntimeError("Abnormal shutdown")
    log = trace.read_text("utf8", errors="replace")
    if ("NORMAL_EXIT code=0" not in log or "initialization failed" in log
            or log.count("startup failed") != 1 or "LEGACY_MME org.mikumikustudio.legacy.mme loaded from " not in log):
        raise RuntimeError("Product trace rejected startup or shutdown")
    attempt = re.search(r"LEGACY_MMD (auto\.legacy\.[0-9a-f]{16}) loaded .*?[\\/]" +
                        re.escape(refused) + r" sha256=", log, re.I)
    if (len(record["dialogs"]) != 2 or not attempt or
            f"startup failed: legacy MMDPlugin factory refused the host ({attempt[1]})" not in log or
            f"LEGACY_MMD {attempt[1]} started" in log):
        raise RuntimeError("Expected a version-specific factory refusal after discovery")
    if modules["MMDFacade.dll"]["sha256"] != sha(d / "MMDFacade.dll"):
        raise RuntimeError("Facade image mismatch")
    expected, _ = expected_mme_image(d / "PLUGINS/LEGACY/mme/MMEffect.dll")
    if Path(modules["MMEffect.dll"]["path"]).read_bytes() != expected:
        raise RuntimeError("Unexpected MME cache image")
    lifetime = {}
    for name, profile in approved.items():
        mapped = modules[name]
        receipt = re.search(r"LEGACY_MMD (auto\.legacy\.[0-9a-f]{16}) loaded " +
                            re.escape(mapped["path"]) + " sha256=" + mapped["sha256"], log, re.I)
        if not receipt:
            raise RuntimeError("Missing image receipt for " + name)
        start = f"LEGACY_MMD {receipt[1]} started ({profile})"
        destroyed = f"LEGACY_MMD stopped and destroyed ({receipt[1]})"
        retired = f"LEGACY_MMD retired process-owned object ({receipt[1]})"
        stop, unexpected = (retired, destroyed) if name in resident else (destroyed, retired)
        if unexpected in log or log.count(start) != 1 or log.count(stop) != 1 or log.index(start) >= log.index(stop):
            raise RuntimeError("Lifecycle mismatch for " + name)
        lifetime[name] = (log.index(start), log.index(stop))
    for source in sources:
        child = Path(source["path"]).name
        if child not in lifetime:
            continue
        begin, end = lifetime[child]
        imports = {i["dll"].casefold() for i in source["imports"]}
        for parent, (ready, retired) in lifetime.items():
            if parent.casefold() in imports and not ready < begin < end < retired:
                raise RuntimeError(f"Dependency lifetime mismatch for {child} and {parent}")
    record["passed"] = True


def product(args, d, report):
    dlls = files(args, d, ["mme", "eff", "camera", "undo", "jd"], args.host)
    if args.utility:
        if sha(args.utility) != "5caa929df84e7b0aceb5e0ae9f4e66beb22c23a47b1f1dc2f7e8c9fc065a90a7":
            raise ValueError("Unexpected MMDUtility v0.12.1 archive")
        directory = d / "PLUGINS/LEGACY/utility"
        directory.mkdir()
        with zipfile.ZipFile(args.utility) as archive:
            for name in ("MMDUtility.dll", "qHideModel.dll", "qInterpolationCurvePalette.dll"):
                path = directory / name
                path.write_bytes(archive.read("plugin/MMDUtility/" + name))
                dlls.append(path)
    report["sources"] = [inspect(p) for p in dlls]
    report["launches"] = []
    for phase in ("cold", "warm"):
        record = dict(phase=phase, passed=False)
        report["launches"].append(record)
        if phase == "warm" and not (d / "cache/plugins/legacy-discovery.json").is_file():
            raise RuntimeError("Missing discovery cache for second launch")
        product_pass(d, args.host.name, record, report["sources"])
    report["unchanged"] = all(sha(p) == item["sha256"] for p, item in zip(dlls, report["sources"]))
    report["passed"] = report["unchanged"] and all(r["passed"] for r in report["launches"])


def functional(args, d, key, report):
    exe = args.functional
    coexist = key.endswith("-mme")
    key = key.removesuffix("-mme")
    scope = key.rsplit("-", 1)[-1]
    assigned = scope in ("whole", "first", "fx") and key.endswith("-move-" + scope)
    if assigned:
        key = key.removesuffix("-" + scope)
        report["assignment"] = {"whole": "object", "first": "material0", "fx": "material1"}[scope]
    v1 = key.endswith("-v1")
    relative = v1 or key.endswith("-relative")
    moved = key.endswith("-move")
    project_check = moved or relative or key.endswith("-project")
    prepare = key.endswith("-prepare")
    stream = key.endswith("-stream")
    picker = key.endswith("-picker")
    userfile = key.endswith("-userfile")
    drop = project_check or prepare or stream or userfile or key.endswith("-drop")
    if drop or picker:
        key = key.split("-")[0]
    keyboard = key in ("keyboard", "keyboard-default")
    camera = keyboard or key == "camera" or key.startswith("camera-")
    dlls = files(args, d, ["camera" if camera else key] + (["mme"] if coexist else []), exe)
    report["sources"] = [inspect(p) for p in dlls]
    env = environment(d)
    if moved:
        env["MMDFACADE_TEST_MOVE"] = "1"
    if stream:
        env["MMDFACADE_TEST_WIN32_STREAM"] = "1"
    if picker:
        env["MMDFACADE_TEST_MODEL_PICKER"] = "1"
    if prepare:
        env["MMDFACADE_TEST_PREPARE"] = "1"
    if drop:
        env["MMDFACADE_TEST_FILE_DROP"] = "1"
    scene = d / "probe.x"
    if key == "mme":
        switch = "--legacy-package"
        scene.write_text(X_MESH, "ascii")
        scene.with_suffix(".fx").write_text(FX, "ascii")
        project = d / "relative-project"
        (project / "effects").mkdir(parents=True)
        (project / "scene.emm").write_text("[Effect]\nPmd1=effects/relative.fx\n", "ascii")
        (project / "effects/relative.fx").write_text("project-relative-effect", "ascii")
    elif camera:
        switch = "--facade-keyboard" if keyboard else "--facade-camera"
        if key in ("camera-926", "camera-926-default"):
            report["layout"] = "9.26"
            config = dict(schemaVersion=1, maxDepth=3, disabledPlugins=[], legacyMmdVersion=report["layout"])
            (d / "PLUGINS/config.json").write_text(json.dumps(config), "utf8")
        if not key.endswith("-default"):
            path = d / "data/settings.json"
            settings = json.loads(path.read_text("utf8"))
            settings["sections"]["history"] = dict(recordAdjustments=True, steps=64, memoryMiB=64)
            path.write_text(json.dumps(settings), "utf8")
        else:
            env["MMDFACADE_TEST_DEFAULT_HISTORY"] = "1"
    else:
        switch = "--facade-effekseer"
        if not coexist:
            env["MMDFACADE_TEST_NO_MME"] = "1"
        assets = d / "assets" if project_check else d
        if userfile:
            assets = d / "assets/UserFile/Model"
        assets.mkdir(parents=True, exist_ok=True)
        for name, blob in SAMPLE.items():
            data = (args.sample / name).read_bytes()
            if hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest() != blob:
                raise ValueError("Unexpected sample " + name)
            (assets / name).parent.mkdir(exist_ok=True)
            (assets / name).write_bytes(data)
        scene = assets / "block_simple.efk"
        if moved:
            shutil.copyfile(scene, assets / "block_peer.efk")
            shutil.copyfile(dlls[0].with_name("efk.pmd"), assets / "anchor.pmd")

    def launch(record, phase="", sample=scene):
        output_phase = "reopen" if phase == "relative" else phase
        prefix = output_phase + "-" if output_phase and output_phase != "save" else ""
        output_path = d / (prefix + "process.log")
        trace_path = d / (prefix + "trace.log")
        process_env = dict(env, MIKUMIKUSTUDIO_TRACE_FILE=str(trace_path))
        if phase:
            process_env["MMDFACADE_TEST_PROJECT_PHASE"] = phase
        if assigned and phase != "save":
            process_env["MMDFACADE_TEST_PROJECT_FX"] = "1"
        with private_desktop() as desktop:
            command = [str(d / exe.name), str(sample), "1", switch, "--dx9", "--test-desktop=" + desktop]
            record["argv"] = command
            with gui_test_host(command, d, desktop, process_env, output_path) as proc:
                record["pid"] = proc.pid
                record["desktop"] = proc.actual_desktop
                record["exit"] = proc.wait(65)
        output = output_path.read_text("utf8", errors="replace")
        trace = trace_path.read_text("utf8", errors="replace")
        record["sdkRequests"] = [line.split("SDK request ", 1)[1] for line in trace.splitlines() if "LEGACY_MMD SDK request " in line]
        record["checks"] = [line for line in output.splitlines() if re.search(
            "PASS|FAIL|green pixels|ordinal base|Camera |Effekseer|probe shutdown", line)]
        record["unchanged"] = all(sha(p) == item["sha256"] for p, item in zip(dlls, report["sources"]))
        receipt = {"mme": "PASS renamed packaged MME loads draws toggles deletes and exits",
                   "keyboard": "PASS original keyboard move, undo, redo and unchanged camera keys",
                   "keyboard-default": "PASS original keyboard move with adjustments unrecorded",
                   "camera": "PASS original keyboard and mouse hooks"}.get(
            "camera" if camera and not keyboard else key,
            "PASS real Effekseer import render reset stop restart and model deletion")
        if "MMDFACADE_TEST_WIN32_STREAM" in env:
            receipt = "PASS Win32 model stream signature, version and name"
        if key == "mme":
            record["loaded"] = "LEGACY_MME org.mikumikustudio.legacy.mme loaded from " in trace
            record["bridgeVerified"] = "MMHack state queries=22 ordinal base=100" in output
            record["historyVerified"] = "PASS packaged MMHack accessory import undo/redo" in output
            verified = record["bridgeVerified"] and record["historyVerified"] and "initialization failed" not in trace
        else:
            profile = "window_observer_v4" if camera else "device_reset_v2"
            loaded = re.search(r"LEGACY_MMD (auto\.legacy\.[0-9a-f]{16}) loaded [^\r\n]*[\\/]" +
                               re.escape(dlls[0].name) + r" sha256=[0-9a-f]{64}", trace, re.I)
            record["loaded"] = bool(loaded and f"LEGACY_MMD {loaded[1]} started ({profile})" in trace)
            record["destroyed"] = bool(loaded and f"LEGACY_MMD stopped and destroyed ({loaded[1]})" in trace)
            verified = record["destroyed"] and "Facade probe shutdown complete, result=0" in output
            if coexist:
                record["mmeLoaded"] = "LEGACY_MME org.mikumikustudio.legacy.mme loaded from " in trace
                verified = verified and record["mmeLoaded"] and "initialization failed" not in trace
            if moved:
                verified = (verified and "PASS two separate logical model slots" in output
                            and "PASS selected model deletion with a live sibling" in output)
                if assigned and phase != "save":
                    verified = verified and "PASS distinct effect bindings through reset, restart and deletion" in output
                if phase in ("reference", "verify"):
                    verified = verified and "PASS project opened without a locator" in output
                if phase == "reopen":
                    verified = (verified and "PASS relocation anchor selected through the project picker" in output
                                and "PASS manual save after relocation" in output)
            if "MMDFACADE_TEST_MODEL_PICKER" in env:
                verified = verified and "Effekseer: submitted raw sample via editor model picker" in output
            if "MMDFACADE_TEST_PREPARE" in env:
                verified = verified and "PASS detached preparation of callback-backed model" in output
            if phase in ("reopen", "relative", "reference", "verify"):
                verified = verified and "PASS reopened PMM in a fresh process with original model reference" in output
            elif drop:
                verified = verified and "Effekseer: import unmodified sample through WM_DROPFILES" in output
                if phase:
                    verified = verified and "PASS saved PMM with original model reference" in output
            if camera:
                selected = re.findall(r"LEGACY_MMD MMD x64 layout (\S+)", trace)
                record["observedLayouts"] = selected
                verified = verified and selected == [record.get("layout", "9.32")]
        record["passed"] = (record["exit"] == 0 and receipt in output and verified
                            and record["loaded"] and record["unchanged"])

    if moved:
        _move_project(scene, dlls[0], coexist, launch, report, assigned)
    elif project_check:
        _project_roundtrip(scene, dlls[0], relative, coexist, launch, report, v1=v1)
    else:
        launch(report)


def _effect_key(index, assignment):
    subset = {"object": b"", "material0": b"[0]", "material1": b"[1]"}[assignment]
    return b"Pmd%d" % index + subset + b" = "


def _assigned_project(directory, assignment):
    """Preserve the real manual save. Assign two different effects with identical leaf names on a copy."""
    source = directory / "roundtrip.pmm"
    shutil.copyfile(source, directory / "assigned.pmm")
    header, sep, effects = source.with_suffix(".emm").read_bytes().partition(b"[Effect]\r\n")
    if not sep:
        raise RuntimeError("Missing effect section")
    # Use marker colors absent from the UI for both object and material assignments.
    paths = {}
    for index, folder, offset, color in ((2, "A", "-0.4", "32,247,83"), (3, "B", "0.4", "251,37,51")):
        path = directory / "effects" / folder / "bound.fx"
        path.parent.mkdir(parents=True)
        shader = f"""
float4 VS(float2 uv:TEXCOORD0):POSITION0 {{ return float4((uv-.5)*.24+float2({offset},.45),.1,1); }}
float4 PS():COLOR0 {{ return float4({color},255)/255.0; }}
"""
        for name in ("object", "object_ss"):
            shader += f"""
technique T_{name} < string MMDPass = "{name}"; > {{
    pass P {{ CullMode=NONE; ZEnable=FALSE; ZWriteEnable=FALSE; AlphaBlendEnable=FALSE;
             VertexShader=compile vs_3_0 VS(); PixelShader=compile ps_3_0 PS(); }}
}}
"""
        path.write_text(shader, "ascii")
        key = b"Pmd%d = " % index
        if effects.count(key + b"none\r\n") != 1:
            raise RuntimeError("Expected an unassigned effect")
        line = key + b"none\r\n"
        binding = _effect_key(index, assignment) + str(path).encode("mbcs") + b"\r\n"
        effects = effects.replace(line, binding if assignment == "object" else line + binding)
        paths[index] = path.relative_to(directory)
    (directory / "assigned.emm").write_bytes(header + sep + effects)
    return paths


def _check_assignments(directory, paths, assignment):
    effects = (directory / "relocated.emm").read_bytes().partition(b"[Effect]\r\n")[2].split(b"\r\n[", 1)[0]
    result = {}
    for index, relative in paths.items():
        key = _effect_key(index, assignment)
        values = [line[len(key):] for line in effects.splitlines() if line.startswith(key)]
        if len(values) != 1 or (directory / values[0].decode("mbcs")).resolve(strict=True) != directory / relative:
            raise RuntimeError(f"Wrong effect path for slot {index} after Save As")
        result[index] = values[0].decode("mbcs")
    return result


def _move_project(scene, plugin, coexist, launch, report, assigned):
    """Move only this invocation's fixture. Neither saved file is rewritten in place."""
    source = scene.parent.resolve(strict=True)
    install = plugin.resolve(strict=True).parents[3]
    target = (install / "moved").resolve()
    if (source != install / "assets" or target != install / "moved" or target.exists()
            or source.is_symlink() or source.is_junction() or not install.parent.name.startswith("real-")):
        raise ValueError("Invalid relocation fixture directory")
    (source / "roundtrip.fixture").touch(exist_ok=False)
    keep = [*SAMPLE, "anchor.pmd", "block_peer.efk"]
    hashes = {name: sha(source / name) for name in keep}
    template = sha(plugin.with_name("efk.pmd"))
    phases = report["phases"] = {"save": dict(passed=False)}
    launch(phases["save"], "save")
    if not phases["save"]["passed"]:
        raise RuntimeError("Initial multi-model save or drawing failed")

    def references(directory, project):
        data = project.read_bytes()
        if not data.startswith((b"Polygon Movie maker 0002", b"Polygon Movie maker 0003")):
            raise RuntimeError("Missing project header")
        sidecar = project.with_suffix(".emm")
        objects = sidecar.read_bytes().partition(b"[Object]\r\n")[2].split(b"\r\n[", 1)[0] if coexist else b""
        lines = objects.splitlines()
        for index, name in enumerate(("anchor.pmd", "block_simple.efk.pmd.efk", "block_peer.efk.pmd.efk"), 1):
            path = str(directory / name)
            spellings = _path_spellings(path)
            if sum(data.count(raw.ljust(256, b"\0")) for raw in spellings if len(raw) < 256) != 1:
                raise RuntimeError(f"Expected one model reference in the PMM for slot {index}")
            key = b"Pmd%d = " % index
            values = [line[len(key):] for line in lines if line.startswith(key)]
            if coexist and (len(values) != 1 or values[0] not in spellings):
                raise RuntimeError(f"Incorrect EMM association for slot {index}")
        return dict(pmm=sha(project), emm=sha(sidecar) if coexist else None)

    original = report["original"] = references(source, source / "roundtrip.pmm")
    if assigned:
        paths = _assigned_project(source, report["assignment"])
        hashes.update({name: sha(source / name) for name in ("assigned.pmm", "assigned.emm", *paths.values())})
        phases["reference"] = dict(passed=False)
        launch(phases["reference"], "reference")
        if not phases["reference"]["passed"]:
            raise RuntimeError("Assigned effects failed before relocation")
    source.rename(target)
    if source.exists() or not (target / "roundtrip.fixture").is_file():
        raise RuntimeError("The old project directory must be absent")
    phases["reopen"] = dict(passed=False)
    launch(phases["reopen"], "reopen", target / scene.name)
    if not phases["reopen"]["passed"]:
        raise RuntimeError("Moved project recovery or drawing failed")
    relocated = report["relocated"] = references(target, target / "relocated.pmm")
    if assigned:
        report["effects"] = _check_assignments(target, paths, report["assignment"])
        phases["verify"] = dict(passed=False)
        launch(phases["verify"], "verify", target / scene.name)
        if not phases["verify"]["passed"] or references(target, target / "relocated.pmm") != relocated:
            raise RuntimeError("Reopening the relocated project failed or changed the save")
    report["unchanged"] = (not source.exists() and sha(plugin.with_name("efk.pmd")) == template
                           and references(source, target / "roundtrip.pmm") == original
                           and all(sha(target / name) == value for name, value in hashes.items()))
    _compare_project_frames(target, report, survivor=True, assigned=assigned)


def _v1_fixture(data, absolute, relative):
    """Project a real single-model save onto the mandatory V1 layout only."""
    offset = 0

    def take(size):
        nonlocal offset
        end = offset + size
        if end > len(data):
            raise ValueError("Truncated model fixture")
        block = data[offset:end]
        offset = end
        return block

    def count():
        return int.from_bytes(take(4), "little")

    def name():
        return take(take(1)[0])

    def empty_track():
        if count():
            raise ValueError("The V1 fixture requires dense roots without sparse keys")
        return bytes(4)

    header = take(55)
    if header[54] != 1 or take(1) != b"\0":
        raise ValueError("Expected a single model in slot zero")
    # V1 has six option bytes, a model-name prepass and fixed-width names.
    result = bytearray(b"Polygon Movie maker 0001".ljust(30, b"\0") + header[30:52] + header[53:55])
    label = name()
    name()  # second language
    if len(label) >= 20 or take(256) != absolute or len(relative) != 256:
        raise ValueError("Invalid V1 model name or path")
    label = label.ljust(20, b"\0")
    result += label + b"\0" + label + relative

    # The original V1 reader infers these counts from the external model.
    groups = take(1)[0]
    bones = count()
    for _ in range(bones):
        name()
    morphs = count()
    for _ in range(morphs):
        name()
    ik = count()
    take(4 * ik)
    orders = count()
    take(4 * orders)
    controls = take(22 + 1 + groups + 8)
    if controls[22] != groups:
        raise ValueError("Inconsistent V2 display group count")
    result += controls
    for _ in range(bones):
        result += take(58)[:57]  # V1 omits the physics-disabled byte
    result += empty_track() + take(17 * morphs) + empty_track()
    display = take(14 + ik + 8 * orders)
    result += display[:13 + ik] + display[-1:] + empty_track()
    for _ in range(bones):
        pose = take(31)
        # The V1 stream repeats quaternion X before physics and selection.
        result += pose[:28] + pose[12:16] + pose[29:]
    result += take(4 * morphs + ik)
    take(16 * orders + 7)  # linked-bone windows and V2 per-model options

    camera = take(78)
    result += camera[:40] + camera[48:] + empty_track() + take(37)
    result += take(37) + empty_track() + take(29)
    if take(1) != b"\0":
        raise ValueError("Unexpected accessories in V1 fixture")
    result += b"\0" + take(837)  # shared timeline through capture mode, before the optional tail
    return result, dict(bones=bones, morphs=morphs, ik=ik)


def _project_roundtrip(scene, plugin, relative, coexist, launch, report, *, v1=False):
    assets = scene.parent
    protected = [assets / name for name in SAMPLE] + [plugin.with_name("efk.pmd")]
    digests = [sha(p) for p in protected]
    project = assets / "roundtrip.pmm"
    (assets / "roundtrip.fixture").touch(exist_ok=False)
    phases = report["phases"] = {"save": dict(passed=False)}
    launch(phases["save"], "save")
    if not phases["save"]["passed"]:
        failures = [line for line in phases["save"]["checks"] if "FAIL" in line]
        raise RuntimeError("Save-phase probe failed: " + str(failures or phases["save"]["exit"]))
    data = project.read_bytes()
    logical = str(scene) + ".pmd.efk"
    spellings = _path_spellings(logical)
    fields = [path.ljust(256, b"\0") for path in spellings if len(path) < 256]
    matches = [field for field in fields if data.count(field) == 1]
    if (not data.startswith((b"Polygon Movie maker 0002", b"Polygon Movie maker 0003"))
            or len(matches) != 1 or Path(logical).exists()):
        raise RuntimeError("Unexpected saved model reference")
    report["project"] = dict(sha256=sha(project), relative=relative, bytes=len(data))
    if coexist:
        sidecar = project.with_suffix(".emm")
        lines = sidecar.read_bytes().splitlines()
        if not any(b"Pmd1 = " + path in lines for path in spellings):
            raise RuntimeError("The EMM does not reference the saved logical model")
        report["project"]["emm"] = sha(sidecar)
        protected.append(sidecar)
        digests.append(sha(sidecar))
    phases["reopen"] = dict(passed=False)
    candidate = project
    if relative:
        # Retain the real manual save. Only the fixture copy has a marked
        # relative reference, so no long/locale-dependent asset path is needed.
        candidate = assets / "relative.pmm"
        field = (b"\xef\xbb\xbf" + Path(logical).name.encode("ascii")).ljust(256, b"\0")
        if v1:
            fixture, layout = _v1_fixture(data, matches[0], field)
            candidate.write_bytes(fixture)
            saved = candidate.read_bytes()
            if not saved.startswith(b"Polygon Movie maker 0001\0") or saved.count(field) != 1:
                raise RuntimeError("Invalid V1 relative fixture")
            report["v1"] = dict(layout, bytes=len(saved), sha256=sha(candidate))
        else:
            candidate.write_bytes(data.replace(matches[0], field))
        if coexist:
            shutil.copyfile(sidecar, candidate.with_suffix(".emm"))
            protected.append(candidate.with_suffix(".emm"))
            digests.append(sha(sidecar))
    candidate_digest = sha(candidate)
    launch(phases["reopen"], "relative" if relative else "reopen")
    if not phases["reopen"]["passed"]:
        failures = [line for line in phases["reopen"]["checks"] if "FAIL" in line]
        raise RuntimeError("Reopen-phase probe failed: " + str(failures or phases["reopen"]["exit"]))
    report["unchanged"] = (sha(project) == report["project"]["sha256"] and sha(candidate) == candidate_digest
                           and not Path(logical).exists()
                           and digests == [sha(p) for p in protected])
    _compare_project_frames(assets, report)


def _path_spellings(logical):
    spellings = {b"\xef\xbb\xbf" + logical.encode("utf8")}
    for codec in ("cp932", "mbcs", "cp936", "cp950", "cp949"):
        try:
            encoded = logical.encode(codec)
            if encoded.decode(codec) == logical:
                spellings.add(encoded)
        except UnicodeError:
            continue
    return spellings


def _compare_project_frames(assets, report, survivor=False, assigned=False):
    phases = report["phases"]
    for field in ("pid", "desktop"):
        values = [record[field] for record in phases.values()]
        if not all(values) or len(set(values)) != len(values):
            raise RuntimeError("Expected independent hosts on separate desktops")
    frames = ["effekseer-" + state + ".ppm" for state in ("enabled", "reset", "disabled", "restarted")]
    if survivor:
        frames.append("effekseer-survivor.ppm")
    compare = ("reference", "reopen", "verify") if assigned else ("save", "reopen")
    for phase in compare:
        prefix = "" if phase == "save" else phase + "-"
        paths = [assets / (prefix + name) for name in frames]
        if any(path.stat().st_size < 32 for path in paths):
            raise RuntimeError("Empty rendered frame")
        phases[phase]["frames"] = {name: sha(path) for name, path in zip(frames, paths)}
    report["framesEqual"] = {name: len({phases[phase]["frames"][name] for phase in compare}) == 1
                             for name in frames}
    report["passed"] = report["unchanged"] and all(report["framesEqual"].values())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("packages", "facade", "host", "functional", "out"):
        parser.add_argument("--" + arg, required=True, type=Path)
    parser.add_argument("--sample", type=Path)
    parser.add_argument("--utility", type=Path, help="Include the v0.12.1 x64 shared library and two children in product")
    parser.add_argument("--effekseer25", type=Path)
    effects = [version + suffix for version in ("eff", "ef25")
               for suffix in ("", "-drop", "-userfile", "-picker", "-prepare", "-drop-mme", "-project", "-project-mme",
                              "-relative", "-relative-mme", "-v1", "-v1-mme", "-move", "-move-mme", "-move-fx-mme",
                              "-move-first-mme", "-move-whole-mme")]
    parser.add_argument("--cases", nargs="+", choices=["product", "mme", "keyboard", "keyboard-default",
                                                       "camera", "camera-926", "camera-926-default", "eff-stream", *effects],
                        default=["product", "mme", "keyboard", "keyboard-default", "camera",
                                 "camera-926", "camera-926-default", "eff"])
    args = parser.parse_args()
    if len(set(args.cases)) != len(args.cases):
        parser.error("Each case must be unique")
    if any(k.startswith(("eff", "ef25")) for k in args.cases) and not args.sample:
        parser.error("Effekseer requires --sample")
    if any(k.startswith("ef25") for k in args.cases) and not args.effekseer25:
        parser.error("ef25 requires --effekseer25")
    args.out.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="real-", dir=args.out.resolve()))
    print(root, flush=True)
    summary = dict(host=sha(args.host), facade=sha(args.facade), functional=sha(args.functional),
                   passed=False, cases={})
    for key in args.cases:
        d = root / key
        record = dict(passed=False)
        summary["cases"][key] = record
        try:
            d.mkdir()
            if key == "product":
                product(args, d, record)
            else:
                functional(args, d, key, record)
        except Exception as error:
            record["error"] = repr(error)
        summary["passed"] = (len(summary["cases"]) == len(args.cases)
                             and all(x["passed"] for x in summary["cases"].values()))
        print(key, record["passed"], record.get("exit"), record.get("checks", [])[-4:], record.get("error"), flush=True)
        (root / "report.json").write_text(json.dumps(summary, indent=2), "utf8")
    return 0 if summary["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
