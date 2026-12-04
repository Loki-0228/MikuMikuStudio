"""Remove the two Japanese-executable fingerprint checks in AINakawari 0.6.0."""
import argparse
import ast
from contextlib import ExitStack, contextmanager
import hashlib
import json
import os
from pathlib import Path
import stat
import tempfile


INSTALLER = "app/tools/install_plugin.py"
READER = "python/Lib/site-packages/mmd_mcp/bone_state.py"
TARGETS = (INSTALLER, READER)
BACKUP = ".ainakawari-language-backup"
COPIES = {INSTALLER: "install_plugin.py.original", READER: "bone_state.py.original"}


def fail(message):
    raise ValueError(message)


def single_definition(body, kind, name):
    definitions = [n for n in body if getattr(n, "name", None) == name]
    if len(definitions) != 1 or not isinstance(definitions[0], kind):
        fail(f"Expected exactly one original {name} definition")
    return definitions[0]


def shape(node, source):
    return ast.dump(node) == ast.dump(ast.parse(source).body[0])


def expression(node, source):
    return ast.dump(node) == ast.dump(ast.parse(source, mode="eval").body)


def raises_message(guard, exception):
    if not isinstance(guard, ast.If) or guard.orelse or len(guard.body) != 1:
        return False
    raised = guard.body[0]
    if not isinstance(raised, ast.Raise) or raised.cause or not isinstance(raised.exc, ast.Call):
        return False
    call = raised.exc
    return (isinstance(call.func, ast.Name) and call.func.id == exception and not call.keywords
            and len(call.args) == 1 and isinstance(call.args[0], ast.Constant) and isinstance(call.args[0].value, str))


def known_reader_setup(body):
    if len(body) != 6:
        return False
    protected = body[5]
    if (not shape(body[0], "process = psutil.Process(target.pid)")
            or not raises_message(body[1], "RuntimeError")
            or not expression(body[1].test, "process.create_time() != target.process_started")
            or not shape(body[2], "executable = Path(process.exe())")
            or not shape(body[4], "self.handle = win32api.OpenProcess(0x0410, False, target.pid)")
            or not isinstance(protected, ast.Try) or protected.finalbody or protected.orelse
            or len(protected.handlers) != 1 or len(protected.body) != 4):
        return False
    modules, image, identity, base = protected.body
    image_check = "not modules or Path(win32process.GetModuleFileNameEx(self.handle, modules[0])).resolve() != executable.resolve()"
    identity_check = "psutil.Process(target.pid).create_time() != target.process_started"
    handler = protected.handlers[0]
    return (shape(modules, "modules = win32process.EnumProcessModules(self.handle)")
            and raises_message(image, "RuntimeError") and expression(image.test, image_check)
            and raises_message(identity, "RuntimeError") and expression(identity.test, identity_check)
            and shape(base, "self.base = modules[0]") and isinstance(handler.type, ast.Name)
            and handler.type.id == "Exception" and handler.name is None and len(handler.body) == 2
            and shape(handler.body[0], "self.close()") and shape(handler.body[1], "raise"))


def patched(name, data):
    text = data.decode("utf-8-sig")
    tree = ast.parse(text, filename=name)
    if name == INSTALLER:
        fn = single_definition(tree.body, ast.FunctionDef, "check_version")
        signature, exception = "def check_version(mmd): pass", "Stop"
        body = fn.body[1:] if ast.get_docstring(fn, clean=False) is not None else fn.body
        if len(body) != 2 or not shape(body[0], "from mmd_mcp.bone_state import VERIFIED_SHA256"):
            fail("Unknown check_version implementation")
        guard, condition = body[1], "sha256(os.path.join(mmd, EXE)) != VERIFIED_SHA256"
    elif name == READER:
        cls = single_definition(tree.body, ast.ClassDef, "BoneMemory")
        fn = single_definition(cls.body, ast.FunctionDef, "__init__")
        signature, exception = "def __init__(self, target): pass", "ValueError"
        body = fn.body[1:] if ast.get_docstring(fn, clean=False) is not None else fn.body
        if not known_reader_setup(body):
            fail("Unknown BoneMemory initializer")
        guard, condition = body[3], "executable_digest(executable) != VERIFIED_SHA256"
    else:
        fail("Unexpected patch target")
    header = ast.parse(signature).body[0]
    if (fn.decorator_list or fn.returns or fn.type_comment or getattr(fn, "type_params", ())
            or ast.dump(fn.args) != ast.dump(header.args)
            or not raises_message(guard, exception)
            or not expression(guard.test, condition)):
        fail(f"Unknown fingerprint guard in {name}")
    # Keep the original import (including its import-time behavior), BOM,
    # per-line endings and every byte outside the rejection statement.
    lines = data.splitlines(keepends=True)
    result = b"".join(lines[:guard.lineno - 1] + lines[guard.end_lineno:])
    fn.body.remove(guard)
    if ast.dump(ast.parse(result.decode("utf-8-sig"), filename=name)) != ast.dump(tree):
        fail(f"Patch would change additional syntax in {name}")
    return result


def digest(data):
    return hashlib.sha256(data).hexdigest()


def inspect_path(path, directory):
    info = path.lstat()
    if stat.S_ISLNK(info.st_mode) or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        fail(f"Refusing redirected path: {path}")
    if not (stat.S_ISDIR(info.st_mode) if directory else stat.S_ISREG(info.st_mode)):
        fail(f"Unexpected file type: {path}")


@contextmanager
def pin(path, directory, *, exclusive=False):
    """Keep a Windows path component from being renamed between validation and use."""
    if os.name != "nt":
        inspect_path(path, directory)
        yield
        return
    import ctypes
    from ctypes import wintypes as w
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    open_handle = kernel.CreateFileW
    open_handle.argtypes = (w.LPCWSTR, w.DWORD, w.DWORD, w.LPVOID, w.DWORD, w.DWORD, w.HANDLE)
    open_handle.restype = w.HANDLE
    kernel.CloseHandle.argtypes = (w.HANDLE,)
    # OPEN_EXISTING, OPEN_REPARSE_POINT. Attribute access plus no delete
    # sharing pins the entry itself; the second check now sees that same entry.
    access = 0x80000000 if exclusive else 0x80
    sharing = 0 if exclusive else (3 if directory else 1)
    handle = open_handle(str(path), access, sharing, None, 3,
                         0x00200000 | (0x02000000 if directory else 0), None)
    if handle == w.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        inspect_path(path, directory)
        yield
    finally:
        kernel.CloseHandle(handle)


class Package:
    def __init__(self, root, stack):
        self.root = Path(os.path.abspath(root))
        self.stack = stack
        self.directories = set()
        self.guard_directory(self.root)
        if not os.path.lexists(self.root / "app") and os.path.lexists(self.root / "MMD-AINakawari"):
            self.root /= "MMD-AINakawari"
            self.guard_directory(self.root)

    def guard_directory(self, path):
        if path in self.directories:
            return
        if path.parent != path:
            self.guard_directory(path.parent)
        self.stack.enter_context(pin(path, directory=True))
        self.directories.add(path)

    def file(self, name):
        # All names come from module constants. Manifest keys never become paths.
        path = self.root / name
        self.guard_directory(path.parent)
        if os.path.lexists(path):
            inspect_path(path, directory=False)
        return path

    def read(self, name):
        path = self.file(name)
        with pin(path, directory=False):
            return path.read_bytes()

    def check_previous_adapter(self):
        for directory, names in (("app/mmd_ainakawari", ("mms_compat.py", "mms_memory.py")),
                                 (".mms-compat-backup", ("files.json",))):
            if not os.path.lexists(self.root / directory):
                continue
            self.guard_directory(self.root / directory)
            for name in names:
                if os.path.lexists(self.root / directory / name):
                    fail("Restore the earlier MMS compatibility patch before applying the language patch")
        init = "app/mmd_ainakawari/__init__.py"
        if os.path.lexists(self.root / init):
            source = self.read(init)
            if any(marker in source for marker in (b"mms_compat", b"mms_memory", b"_install_mms_compat")):
                fail("Active MMS adapter in package initializer")


def replace(path, data):
    fd, filename = tempfile.mkstemp(prefix=".ain-lang-", dir=path.parent)
    try:
        with os.fdopen(fd, "wb") as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(filename, path)
    finally:
        Path(filename).unlink(missing_ok=True)


@contextmanager
def exclusive(path):
    # One modifying process at a time. The OS releases the lock after a crash.
    flags = os.O_RDWR | os.O_CREAT | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_BINARY", 0)
    if not os.path.lexists(path):
        try:
            os.close(os.open(path, flags | os.O_EXCL, 0o600))
        except FileExistsError:
            pass
    if os.name == "nt":
        with pin(path, directory=False, exclusive=True):
            yield
    else:
        import fcntl
        with os.fdopen(os.open(path, flags), "r+b") as stream:
            fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
            yield


def backup_name(name):
    return f"{BACKUP}/{name}"


def roll_back(package, previous, other):
    # A replace can take effect just before an exception interrupts the caller.
    # Inspect actual bytes; preserve the journal if recovery encounters a user edit.
    for name in reversed(TARGETS):
        actual = package.read(name)
        if actual == previous[name]:
            continue
        if actual != other[name]:
            fail(f"Source changed during recovery: {name}")
        replace(package.file(name), previous[name])


def install(package, restore=False, check=False):
    with ExitStack() as stack:
        p = Package(package, stack)
        p.check_previous_adapter()
        # Validate both inputs before creating even a backup directory.
        current = {n: p.read(n) for n in TARGETS}
        backup = p.root / BACKUP
        if not os.path.lexists(backup):
            if restore:
                fail("No language patch backup to restore")
            for n in TARGETS:
                patched(n, current[n])
            if check:
                return "ready"
            backup.mkdir(exist_ok=True)
        p.guard_directory(backup)
        if not check:
            stack.enter_context(exclusive(p.file(backup_name("lock"))))
            current = {n: p.read(n) for n in TARGETS}

        manifest_name = backup_name("files.json")
        manifest = p.file(manifest_name)
        if not manifest.exists() and restore:
            fail("No language patch backup manifest")
        existing = manifest.exists()
        originals = {n: p.read(backup_name(COPIES[n])) for n in TARGETS} if existing else current
        modified = {n: patched(n, originals[n]) for n in TARGETS}
        record = {"version": 1, "files": {
            n: {"original": digest(originals[n]), "installed": digest(modified[n])} for n in TARGETS}}
        if existing:
            if json.loads(p.read(manifest_name)) != record:
                fail("Backup manifest or original file changed")
        else:
            for n in TARGETS:
                copy = p.file(backup_name(COPIES[n]))
                if copy.exists():
                    if p.read(backup_name(COPIES[n])) != originals[n]:
                        fail(f"Unrecognized previous backup: {copy}")
                elif not check:
                    replace(copy, originals[n])
            if not check:
                replace(manifest, (json.dumps(record, indent=2) + "\n").encode("ascii"))

        variants = {"original": originals, "installed": modified}
        if any(current[n] not in (originals[n], modified[n]) for n in TARGETS):
            fail("Package source changed since backup; preserve your edits before continuing")
        journal_name = backup_name("pending")
        journal = p.file(journal_name)
        if journal.exists():
            previous = p.read(journal_name).decode("ascii")
            if previous not in variants:
                fail("Invalid language patch recovery record")
            if check:
                return "recovery pending"
            other = modified if previous == "original" else originals
            roll_back(p, variants[previous], other)
            current = variants[previous]
            journal.unlink()
        state = next((s for s, files in variants.items() if files == current), None)
        if state is None:
            fail("Package contains a mixture of original and patched files")
        goal = "original" if restore else "installed"
        if check:
            return "installed" if state == "installed" else "ready"
        if state != goal:
            replace(journal, state.encode("ascii"))
            try:
                for n in TARGETS:
                    if p.read(n) != current[n]:
                        fail(f"Source changed during installation: {n}")
                    replace(p.file(n), variants[goal][n])
                journal.unlink()
            except BaseException:
                roll_back(p, current, variants[goal])
                journal.unlink(missing_ok=True)
                raise
        return goal


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path, help="AINakawari 0.6.0 release or its MMD-AINakawari directory")
    parser.add_argument("--restore", action="store_true", help="restore the exact original bytes")
    parser.add_argument("--check", action="store_true", help="verify sources and backups without writing")
    args = parser.parse_args()
    try:
        print(install(args.package, restore=args.restore, check=args.check))
    except (ValueError, OSError, SyntaxError) as error:
        parser.exit(1, f"{error}\n")
