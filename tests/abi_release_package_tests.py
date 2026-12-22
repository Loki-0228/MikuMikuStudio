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
        (binaries / "MikuMikuStudio.exe").write_bytes(fake_pe("MikuMikuStudio.exe"))
        (binaries / "unused.dll").write_bytes(b"should not ship\n")
        release = root / "release"
        release.mkdir()
        sentinel = release / "MikuMikuStudio.exe"
        sentinel.write_text("preserve on missing input", encoding="utf-8")
        command = [
            powershell, "-NoProfile", "-NonInteractive", "-File", str(script),
            "-BuildDirectory", str(build), "-ReleaseDirectory", str(release),
            "-Force",
        ]

        missing = subprocess.run(command, capture_output=True, text=True, errors="replace", check=False)
        check(missing.returncode != 0 and "MMDFacade.dll" in missing.stderr,
              f"missing facade must fail explicitly: {missing.stderr}")
        check(sentinel.read_text(encoding="utf-8") == "preserve on missing input",
              "missing facade must fail before replacing the release directory")

        (binaries / "MMDFacade.dll").write_bytes(fake_pe("MMDFacade.dll"))
        helper = binaries / "plugins/MmsAlembicIO.dll"
        helper.parent.mkdir()
        helper.write_bytes(fake_pe(helper.name))
        (binaries / helper.name).write_bytes(b"stale root copy")
        # An older development tree may still contain the optional camera and bridge.
        camera = binaries / "PLUGINS/first-person-camera/MMSFirstPersonCamera.dll"
        camera.parent.mkdir(parents=True)
        camera.write_bytes(fake_pe(camera.name))
        legacy = binaries / "PLUGINS/LEGACY/MMDPlugin.dll"
        legacy.parent.mkdir()
        legacy.write_bytes(fake_pe(legacy.name))
        result = subprocess.run(command, capture_output=True, text=True, errors="replace", check=False)
        check(result.returncode == 0, f"fixture packaging failed: {result.stderr}")
        check({item.name for item in release.iterdir()} == {
            "MikuMikuStudio.exe", "MMDFacade.dll",
            "LICENSE", "plugins", "licenses",
        }, "unexpected top-level release contents")
        check({item.name for item in (release / "plugins").iterdir()} == {"config.json", "MmsAlembicIO.dll"},
              "the base package must ship the plugin configuration and Alembic helper")
        check((release / "plugins/MmsAlembicIO.dll").read_bytes() == helper.read_bytes(),
              "the package must use the helper built under plugins")
        check((release / "plugins/config.json").read_bytes() == (source / "PLUGINS/config.json").read_bytes(),
              "the package must use the repository plugin configuration")
        check(not list(release.rglob("MMDPlugin.dll")), "standalone provider must not ship")
        template = root / "ui-template.zip"
        with zipfile.ZipFile(template, "w") as archive:
            archive.writestr("README.md", "source-only fixture")
        opted_in = subprocess.run(command + ["-UiTemplateArchive", str(template)],
                                  capture_output=True, text=True, errors="replace", check=False)
        check(opted_in.returncode == 0, f"optional template packaging failed: {opted_in.stderr}")
        packaged_template = release / "mms-adaptive-ui-template.zip"
        check(packaged_template.read_bytes() == template.read_bytes(), "explicit template must be included")
        refreshed = subprocess.run(command, capture_output=True, text=True, errors="replace", check=False)
        check(refreshed.returncode == 0 and not packaged_template.exists(),
              f"default package must omit previous templates: {refreshed.stderr}")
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
