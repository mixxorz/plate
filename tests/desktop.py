"""Exercise native installers and manual ZIPs. Run exclusively in disposable hosted CI."""

import hashlib
import json
import os
import plistlib
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from run import prepare, check, run_obs, write_profile

if (
    os.getenv("RUNNER_ENVIRONMENT") != "github-hosted"
    or os.getenv("GITHUB_ACTIONS") != "true"
):
    raise RuntimeError("Requires an isolated GitHub-hosted runner")
sys.path.insert(0, str(Path("build/test-tools").resolve()))
from imageio_ffmpeg import get_ffmpeg_exe

mac = sys.platform == "darwin"
build = Path("build/Release").resolve()


def run(*args):
    subprocess.run(args, check=True, timeout=330)


version = os.environ["PLATE_VERSION"]
silent = ["/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"]
setup = Path("plate-windows-x64-setup.exe").resolve()


def preserved(root):
    return {p: p.read_bytes() for folder in ("basic", "plugin_config")
            for p in (root / folder).rglob("*") if p.is_file()}


def mac_install(root, package):
    bundle = root / "plugins/plate.plugin"
    system = Path("/Library/Application Support/obs-studio/plugins/plate.plugin")
    assert not system.exists() and not bundle.exists() and os.getuid() != 0
    pkg = Path("plate-macos.pkg").resolve()
    domains = subprocess.check_output(["installer", "-pkg", pkg, "-dominfo"], text=True)
    print(domains, flush=True)
    assert "CurrentUserHomeDirectory" in domains and "LocalSystem" not in domains

    def install():
        run("installer", "-pkg", pkg, "-target", "CurrentUserHomeDirectory")
        assert not system.exists() and bundle.stat().st_uid == os.getuid()
        assert (bundle / "Contents/MacOS/plate").read_bytes() == (
            package / "plate.plugin/Contents/MacOS/plate").read_bytes()
        with (bundle / "Contents/Info.plist").open("rb") as f:
            assert plistlib.load(f)["CFBundleVersion"] == version
        run("codesign", "--verify", "--strict", bundle)

    def remove():
        shutil.rmtree(bundle)

    install()
    remove()
    run("ditto", package / "plate.plugin", bundle)
    stale = bundle / "Contents/old-review"
    stale.touch()
    install()
    assert not stale.exists()
    install()
    return remove


def windows_install(base, tag):
    import winreg

    folder = Path(os.environ["ProgramData"]) / "obs-studio/plugins/plate"
    current, old = folder / "plate.dll", folder / "bin/64bit/plate.dll"
    manual = base / "obs-plugins/64bit/plate.dll"
    if int(tag.split(".")[0]) < 33:
        current, old = old, current
    # Inno can allocate a new uninsNNN.exe while the old one is exiting.
    # Use the entry that Windows actually exposes in Installed apps.
    key = r"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\com.github.mixxorz.plate_is1"

    def registered():
        try:
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, key) as entry:
                path = Path(winreg.QueryValueEx(entry, "UninstallString")[0].strip('"'))
                assert path.parent == Path(os.environ["ProgramW6432"]) / "Plate for OBS Studio"
                assert winreg.QueryValueEx(entry, "DisplayVersion")[0] == version
                return path
        except FileNotFoundError:
            return None

    assert registered() is None and not any(p.exists() for p in (current, old, manual))
    run("powershell", "-NoProfile", "-Command",
        "$v = (Get-Item ./plate-windows-x64-setup.exe).VersionInfo; "
        "$parts = $v.FileMajorPart,$v.FileMinorPart,$v.FileBuildPart,$v.FilePrivatePart; "
        "$actual = $parts -join '.'; Write-Host 'Setup version' $actual; "
        "if ($actual -ne '" + version + ".0') {throw 'Setup version mismatch'}")
    marker = base / "portable_mode.txt"
    marker.touch()
    assert subprocess.run([setup, *silent, f"/DIR={base}"], timeout=60).returncode != 0
    assert not current.exists() and registered() is None
    marker.unlink()

    def install():
        log = base / "setup.log"
        try:
            run(setup, *silent, f"/DIR={base}", f"/LOG={log}")
        except subprocess.CalledProcessError:
            if log.exists():
                print(log.read_text(errors="replace")[-1800:], flush=True)
            raise
        assert current.read_bytes() == Path("dist/obs-plugins/64bit/plate.dll").read_bytes()
        assert not manual.exists() and not old.exists()
        print("Installed", current, flush=True)

    def remove():
        uninstall = registered()
        print("Uninstall via", uninstall, flush=True)
        run(uninstall, *silent)
        assert registered() is None and not any(p.exists() for p in (current, old, manual))

    install()
    remove()
    run("7z", "x", "-y", "plate-windows-x64.zip", "-o" + str(base))
    assert manual.is_file()
    old.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(manual, old)
    install()
    install()
    return remove


def smoke(root, cmd, cwd, env, base, label):
    run_obs(root, cmd, cwd, dict(env, PLATE_REHEARSAL=str(base), PLATE_SWAP="off"),
            base, label)


for tag, files in json.loads(Path("tests/downloads.json").read_text()).items():
    for suffix, digest in files.items():
        if not suffix.startswith("macOS" if mac else "Windows"):
            continue
        name = f"OBS-Studio-{tag}-{suffix}"
        print(name, flush=True)
        with TemporaryDirectory() as work:
            base = Path(work).resolve()
            archive = base / name
            run(
                "curl",
                "-fsSL",
                "--retry",
                "3",
                "-o",
                archive,
                f"https://github.com/obsproject/obs-studio/releases/download/{tag}/{name}",
            )
            with archive.open("rb") as f:
                if hashlib.file_digest(f, "sha256").hexdigest() != digest:
                    raise RuntimeError("Unexpected OBS download digest")
            if mac:
                mount = base / "mount"
                run(
                    "hdiutil",
                    "attach",
                    archive,
                    "-readonly",
                    "-nobrowse",
                    "-mountpoint",
                    mount,
                )
                try:
                    run("ditto", mount / "OBS.app", base / "OBS.app")
                finally:
                    run("hdiutil", "detach", mount)
                root = Path.home() / "Library/Application Support/obs-studio"
                prepare(root)
                package = base / "plugin"
                run("ditto", "-x", "-k", "plate-macos.zip", package)
                run(
                    "codesign",
                    "--verify",
                    "--deep",
                    "--strict",
                    package / "plate.plugin",
                )
                run("ditto", build / "plate-test.plugin", root / "plugins/plate-test.plugin")
                cwd = base / "OBS.app/Contents/MacOS"
                cmd = [
                    "/usr/bin/arch",
                    "-arm64" if "Apple" in name else "-x86_64",
                    cwd / "OBS",
                ]
            else:
                root = Path(os.environ["APPDATA"]) / "obs-studio"
                prepare(root)
                run("7z", "x", "-y", archive, "-o" + str(base))
                # OBS 33 no longer ships the loose plugin folder used by the test driver.
                (base / "obs-plugins/64bit").mkdir(parents=True, exist_ok=True)
                shutil.copy2(build / "plate-test.dll", base / "obs-plugins/64bit")
                cwd = base / "bin/64bit"
                cmd = [cwd / "obs64.exe"]
            env = {
                k: v
                for k, v in os.environ.items()
                if not k.upper().startswith(("QT_", "QML", "DYLD_", "OBS_"))
            }
            env["PATH"] = (
                "/usr/bin:/bin" if mac else os.environ["SystemRoot"] + r"\System32"
            )
            if mac:
                env["PLATE_TEST_BUILD"] = name
                # Sample the unmodified OBS display before installing Plate.
                run_obs(root, cmd, cwd, dict(env, PLATE_REHEARSAL=str(base), PLATE_BASELINE="1"),
                        base, "baseline")
                write_profile(root)
            settings = root / "plugin_config/plate/graphics/keep.png"
            settings.parent.mkdir(parents=True, exist_ok=True)
            settings.write_bytes(b"keep")
            before = preserved(root)
            remove = mac_install(root, package) if mac else windows_install(base, tag)
            assert preserved(root) == before
            print("PASS clean install, ZIP upgrade, reinstall", name, flush=True)
            # Generate the same right-channel reference level as the Linux MOV.
            run(get_ffmpeg_exe(), "-loglevel", "error", "-f", "lavfi", "-i",
                "color=0xc34832:size=320x180:rate=25", "-f", "lavfi", "-i",
                "aevalsrc=0|0.0625*sin(2*PI*500*t):s=48000", "-t", "5",
                "-c:v", "mpeg4", "-c:a", "pcm_s16le", base / "Recording.mov")
            if tag.startswith("32."):
                smoke(root, cmd, cwd, env, base, "installed")
            else:
                check(root, cmd, cwd, env, base)
            before = preserved(root)
            remove()
            assert preserved(root) == before and settings.read_bytes() == b"keep"
            print("PASS removal and data preservation", name, flush=True)
            # prepare() exclusively created the directory on this disposable runner.
            shutil.move(root, base / "profile")
            if not mac:
                run("7z", "x", "-y", "plate-windows-x64.zip", "-o" + str(base))
                root = base / "config/obs-studio"
                prepare(root)
                smoke(root, [*cmd, "--portable"], cwd, env, base, "portable")
