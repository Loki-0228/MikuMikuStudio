"""Check pure-worker and real UI imports without starting inference or MMS."""
import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--app", type=Path, required=True)
parser.add_argument("--ui-python", type=Path, required=True)
args = parser.parse_args()
with tempfile.TemporaryDirectory(dir=ROOT / "build", prefix="ainakawari-import-") as folder:
    target = Path(folder) / "mmd_ainakawari"
    shutil.copytree(args.app / "mmd_ainakawari", target,
                    ignore=shutil.ignore_patterns("__pycache__", "*.npy", "*.onnx", "*.pt", "*.pth"))
    for name in ("mms_compat.py", "mms_memory.py"):
        shutil.copy2(ROOT / "tools/ainakawari_patch" / name, target / name)
    init = target / "__init__.py"
    if "_install_mms_compat" not in init.read_text(encoding="utf-8"):
        with init.open("a", encoding="utf-8") as stream:
            stream.write("\nfrom .mms_compat import install as _install_mms_compat\n_install_mms_compat()\n")
    prefix = f"import sys; sys.path.insert(0, {folder!r});\n"
    def run(python, flags, code):
        result = subprocess.run([str(python), *flags, "-c", prefix + code],
                                capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise AssertionError(result.stdout + result.stderr)
        print(result.stdout.strip())
    run(sys.executable, ["-S"], """
from mmd_ainakawari import text_keys, mms_compat
assert not mms_compat._installed
assert 'mmd_mcp' not in sys.modules
assert 'mmd_ainakawari.mms_memory' not in sys.modules
assert text_keys.sanitize_text('a person walks')
print('PASS pure worker imports text_keys without mmd-mcp or Win32 bridge')
""")
    run(args.ui_python, [], """
from mmd_ainakawari import mms_compat, mmd_link
from mmd_mcp import bone_state, windows
assert mms_compat._installed
assert bone_state.BoneMemory.__init__.__module__ == mms_compat.__name__
assert mmd_link.list_windows is windows.list_windows
before = bone_state.BoneMemory.__init__
mms_compat.install()
assert bone_state.BoneMemory.__init__ is before
print('PASS real UI bridge is installed once and MMDLink binds patched discovery')
""")
    run(args.ui_python, [], """
import importlib.util
original = importlib.util.find_spec
importlib.util.find_spec = lambda name, *a: None if name == 'mmd_mcp' else original(name, *a)
from mmd_ainakawari import mms_compat
# The Chinese package may import mmd-mcp itself before our bootstrap. Clear
# only the install flag scenario using a clean unmodified package in that case.
if not mms_compat._installed:
    importlib.util.find_spec = original
    mms_compat.install()
assert mms_compat._installed
print('PASS deferred installation remains retryable')
""")
    broken = Path(folder) / "mmd_mcp"
    broken.mkdir()
    (broken / "__init__.py").write_text("import missing_ui_dependency_for_test\n", encoding="utf-8")
    run(sys.executable, ["-S"], """
try:
    from mmd_ainakawari import text_keys
except ModuleNotFoundError as error:
    assert error.name == 'missing_ui_dependency_for_test', error
else:
    raise AssertionError('broken UI dependency was silently ignored')
print('PASS broken installed UI dependencies still report the original error')
""")
