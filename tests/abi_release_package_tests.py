# MAINTENANCE: exercise the ABI PowerShell packager with isolated fixture files, not a Windows build.
import pathlib
import subprocess
import sys
import tempfile
import zipfile

from package_abi_release_tests import fake_pe


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def main():
    powershell, script_name = sys.argv[1:]
    script = pathlib.Path(script_name).resolve()
    source = script.parents[1]
    with tempfile.TemporaryDirectory(prefix="mms-abi-package-") as temporary:
        root = pathlib.Path(temporary)
        build = root / "build"
        binaries = build / "Release"
        binaries.mkdir(parents=True)
        (build / "CMakeCache.txt").write_text(
            f"CMAKE_HOME_DIRECTORY:INTERNAL={source.as_posix()}\n"
            "MIKUMIKUSTUDIO_PROFILE:STRING=full\n"
            "CMAKE_GENERATOR_PLATFORM:STRING=x64\n",
            encoding="utf-8",
        )
        for name in ("MikuMikuStudio.exe", "MMDFacade.dll"):
            (binaries / name).write_bytes(fake_pe(name))
        (binaries / "unused.dll").write_bytes(b"should not ship\n")
        template = root / "ui-template.zip"
        with zipfile.ZipFile(template, "w") as archive:
            archive.writestr("README.md", "source-only fixture")
        release = root / "release"
        release.mkdir()
        sentinel = release / "MikuMikuStudio.exe"
        sentinel.write_text("preserve on missing input", encoding="utf-8")
        command = [
            powershell, "-NoProfile", "-NonInteractive", "-File", str(script),
            "-BuildDirectory", str(build), "-ReleaseDirectory", str(release),
            "-UiTemplateArchive", str(template), "-Force",
        ]

        missing = subprocess.run(command, capture_output=True, text=True, errors="replace", check=False)
        check(missing.returncode != 0 and "MMSFirstPersonCamera.dll" in missing.stderr,
              f"missing camera must fail explicitly: {missing.stderr}")
        check(sentinel.is_file(), "missing camera must fail before replacing the release directory")

        camera = binaries / "PLUGINS/first-person-camera/MMSFirstPersonCamera.dll"
        camera.parent.mkdir(parents=True)
        camera.write_bytes(fake_pe(camera.name))
        result = subprocess.run(command, capture_output=True, text=True, errors="replace", check=False)
        check(result.returncode == 0, f"fixture packaging failed: {result.stderr}")
        check({item.name for item in release.iterdir()} == {
            "MikuMikuStudio.exe", "MMDFacade.dll",
            "LICENSE", "PLUGINS", "licenses", "mms-adaptive-ui-template.zip",
        }, "unexpected top-level release contents")
        check({item.name for item in (release / "PLUGINS/first-person-camera").iterdir()} == {
            "MMSFirstPersonCamera.dll", "LICENSE", "README.md",
        }, "the bundled camera must use its built-in discovery marker")
        check(not list(release.rglob("MMDPlugin.dll")), "standalone provider must not ship")
        unrelated = release / "original.txt"
        unrelated.write_text("preserve unrelated user data", encoding="utf-8")
        refused = subprocess.run(command, capture_output=True, text=True, errors="replace", check=False)
        check(refused.returncode != 0 and "original.txt" in refused.stderr,
              "Force must refuse a release directory containing unrelated files")
        check(unrelated.read_text(encoding="utf-8") == "preserve unrelated user data",
              "refused publication preserves unrelated files")
    print("PASS combined facade release layout and missing-input behavior")


if __name__ == "__main__":
    main()
