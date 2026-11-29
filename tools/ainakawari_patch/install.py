"""Install/restore the AINakawari MMS adapter with exact-file backups."""
import argparse
import hashlib
import json
from pathlib import Path
import tempfile

BEGIN = "# MMS memory compatibility adapter v1\nfrom .mms_compat import install as _install_mms_compat\n_install_mms_compat()\n"
HOST_FILES = ("MikuMikuStudio.exe", "MMDFacade.dll")


def digest(data):
    return hashlib.sha256(data).hexdigest()

def host_changes(payload):
    root = payload / "host"
    return {name: (root / name).read_bytes() for name in HOST_FILES}


def backup_file(backup, name, writing=False):
    original = backup / name
    if backup.name == ".mms-compat-backup" and name.lower().endswith(".dll"):
        archived = original.with_suffix(original.suffix + ".bak")
        if writing or archived.exists():
            return archived
    return original


def replace(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as temporary:
        temporary.write(data)
        staged = Path(temporary.name)
    try:
        staged.replace(path)
    finally:
        staged.unlink(missing_ok=True)


def install(package, payload, restore=False, host=False):
    package = package.resolve(strict=True)
    backup = package / (".mms-host-compat-backup" if host else ".mms-compat-backup")
    manifest = backup / "files.json"
    if restore:
        record = json.loads(manifest.read_text(encoding="utf-8"))
        # Read and verify both versions before touching any installed file.
        installed = {}
        originals = {}
        for name, info in record.items():
            target = package / name
            if not target.is_relative_to(package) or ".." in Path(name).parts:
                raise RuntimeError("Invalid backup path")
            current = target.read_bytes() if target.is_file() else None
            if current is None or digest(current) != info["installed"]:
                raise RuntimeError(f"Patched file changed; preserve it before restoring: {target}")
            original = backup_file(backup, name).read_bytes() if info["original"] else None
            if original is not None and digest(original) != info["original"]:
                raise RuntimeError(f"Backup checksum mismatch: {name}")
            installed[target] = current
            originals[target] = original
        restored = []
        try:
            for target, original in originals.items():
                if original == installed[target]:
                    continue
                if original is None:
                    target.unlink()
                else:
                    replace(target, original)
                restored.append(target)
            manifest.replace(backup / "restored-files.json")
        except BaseException:
            for target in reversed(restored):
                replace(target, installed[target])
            raise
        return
    if manifest.exists():
        record = json.loads(manifest.read_text(encoding="utf-8"))
        if all((package / name).is_file() and digest((package / name).read_bytes()) == info["installed"]
               for name, info in record.items()):
            originals = {}
            for name, info in record.items():
                original = backup_file(backup, name).read_bytes() if info["original"] else None
                if original is not None and digest(original) != info["original"]:
                    raise RuntimeError(f"Backup checksum mismatch: {name}")
                originals[name] = original
            changes = host_changes(payload) if host else plugin_changes(package, payload, originals)
            upgrade(package, backup, manifest, record, changes)
            return
        raise RuntimeError("An existing installation changed. Preserve/restore it before reinstalling.")
    if host:
        if not (package / "MikuMikuStudio.exe").is_file():
            raise RuntimeError("Choose an existing MMS installation directory")
        changes = host_changes(payload)
    else:
        changes = plugin_changes(package, payload)
    commit(package, backup, manifest, changes)


def plugin_changes(package, payload, originals=None):
    app = package / "app/mmd_ainakawari"
    if not (app / "mmd_link.py").is_file() or not (app / "mmd_memory.py").is_file():
        raise RuntimeError("Expected AINakawari 0.6.0 package with app/mmd_ainakawari")
    init = app / "__init__.py"
    def source(path):
        name = str(path.relative_to(package)).replace("\\", "/")
        if originals is not None and name in originals:
            return originals[name] or b""
        return path.read_bytes() if path.exists() else b""
    original = source(init)
    if b"_install_mms_compat" in original:
        raise RuntimeError("An untracked MMS adapter is already present")
    changes = {"app/mmd_ainakawari/__init__.py": original + b"\n" + BEGIN.encode("utf-8")}
    for name in ("mms_memory.py", "mms_compat.py"):
        changes[f"app/mmd_ainakawari/{name}"] = (payload / name).read_bytes()
    # The selection byte is followed by physicsDisabled. Reading four bytes
    # treats unselected physics-disabled keys as selected.
    # Preserve v1's Path.read_text universal-newline behavior when reading
    # original backup bytes during upgrades, avoiding a formatting-only rewrite.
    memory = source(app / "mmd_memory.py").decode("utf-8-sig").replace("\r\n", "\n").replace("\r", "\n")
    before = 'struct.unpack_from("<i", data, off + 56)'
    if memory.count(before) != 1:
        raise RuntimeError("Motion reader differs from the supported 0.6.0 source")
    memory = memory.replace(before, '(data[off + 56],)')
    replacements = {
        'struct.unpack_from("<7f", b, 28))': 'struct.unpack_from("<7f", b, 28), b[57])',
        'for f, _pre, _nxt, ip, v in _chain(bone_entry, i):': 'for f, _pre, _nxt, ip, v, physics_disabled in _chain(bone_entry, i):',
        'interp = interp_bytes(ip[0:4], ip[4:8], ip[8:12], ip[12:16])':
            'interp = interp_bytes(ip[0:4], ip[4:8], ip[8:12], ip[12:16])\n'
            '                if physics_disabled:\n'
            '                    interp = interp[:2] + bytes((0x63, 0x0f)) + interp[4:]',
    }
    for before, after in replacements.items():
        if memory.count(before) != 1:
            raise RuntimeError("Motion reader differs from the supported 0.6.0 source")
        memory = memory.replace(before, after)
    changes["app/mmd_ainakawari/mmd_memory.py"] = memory.encode("utf-8")
    # A rebuilt launcher is optional for source-level tests, required in the
    # distribution payload. Current hosts discover the ABI 3 factory directly.
    dll = payload / "MMD-AINakawari.dll"
    if dll.is_file():
        if not (package / "python/pythonw.exe").is_file():
            raise RuntimeError("The complete plugin package must contain python/pythonw.exe")
        changes[dll.name] = dll.read_bytes()
        if (package / "plugin.json").is_file() or (package / ".mms-compat-backup" / dll.name).is_file():
            changes["plugin.json"] = (json.dumps({"schemaVersion": 1,
                "id": "org.mikumikustudio.legacy.ainakawari", "name": "AI Nakawari (MMS)",
                "version": "0.6.0", "kind": "legacy_mmdplugin", "entry": dll.name,
                "sha256": digest(changes[dll.name]), "profile": "window_observer_v3",
                "architecture": "x64", "minWindows": "6.1.0", "reloadPolicy": "restart"},
                ensure_ascii=False, indent=2) + "\n").encode("utf-8")
        changes["MMD-AINakawari.ini"] = ("[MMD-AINakawari]\npython=.\\python\\pythonw.exe\nhome=.\\app\n").encode("utf-16")
    return changes


def upgrade(package, backup, manifest, record, changes):
    # Keep the first installation's originals. Roll back this upgrade to the
    # previously installed patch if any file/manifest write fails.
    previous = {name: (package / name).read_bytes() if (package / name).exists() else None
                for name in changes}
    updated = {name: dict(info) for name, info in record.items()}
    changed = {name: data for name, data in changes.items() if data != previous[name]}
    if not changed:
        print("MMS adapter already installed")
        return
    for name, data in changed.items():
        if name not in updated:
            original = previous[name]
            if original is not None:
                replace(backup_file(backup, name, writing=True), original)
            updated[name] = {"original": digest(original) if original is not None else None}
        updated[name]["installed"] = digest(data)
    applied = []
    try:
        for name, data in changed.items():
            replace(package / name, data)
            applied.append(name)
        replace(manifest, (json.dumps(updated, ensure_ascii=False, indent=2) + "\n").encode("utf-8"))
    except BaseException:
        for name in reversed(applied):
            if previous[name] is None:
                (package / name).unlink()
            else:
                replace(package / name, previous[name])
        raise
    print(f"MMS adapter upgraded: {package}")


def commit(package, backup, manifest, changes):
    record = {}
    for name, data in changes.items():
        target = package / name
        original = target.read_bytes() if target.exists() else None
        if original is not None:
            replace(backup_file(backup, name, writing=True), original)
        record[name] = {"original": digest(original) if original is not None else None, "installed": digest(data)}
    replace(manifest, (json.dumps(record, ensure_ascii=False, indent=2) + "\n").encode("utf-8"))
    applied = []
    try:
        for name, data in changes.items():
            replace(package / name, data)
            applied.append(name)
    except BaseException:
        for name in reversed(applied):
            if record[name]["original"]:
                replace(package / name, backup_file(backup, name).read_bytes())
            else:
                (package / name).unlink(missing_ok=True)
        manifest.unlink()
        raise
    print(f"MMS adapter installed: {package}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path, help="MMD-AINakawari package directory")
    parser.add_argument("--restore", action="store_true")
    parser.add_argument("--host", action="store_true", help="Update/restore the MMS program directory instead of the plugin package")
    options = parser.parse_args()
    install(options.package, Path(__file__).resolve().parent, options.restore, options.host)
